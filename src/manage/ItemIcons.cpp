/**
 * @file ItemIcons.cpp
 * @brief ItemIcons 的实现：自带的 zip 读取 + 模型合并 + 一个软光栅化的小渲染器。
 *
 * 三件事分得清楚：
 * 1. `Archive` / `JarSet`：**进程内**读 zip（中央目录 + raw deflate 解压），一个 jar 在一次
 *    render() 里只打开一次。仓库别处读 jar 走 ZipUtil（每次另起一个 PowerShell 进程），
 *    那条路一趟几十到几百毫秒，画二十来个图标就是几秒，所以这里自己读。
 *    解压用的是这份文件里的 `inflateRaw()`（RFC 1951 的裸 deflate），不引 zlib：
 *    ZipUtil.hpp 文件头那条"项目没有解压库"的约定不动。
 * 2. 模型：找 `assets/<ns>/items/<path>.json`（1.21.4 起）或 `assets/<ns>/models/item/<path>.json`，
 *    沿 `parent` 往上合并 `textures` / `elements` / `display`，`#变量` 解到底。
 * 3. 画：平面物品按 `layer0`、`layer1`… 叠；带 `elements` 的按六个面正交投影，远的先画。
 */
#include "ItemIcons.hpp"

#include "download/ResourceCatalog.hpp"
#include "manage/InstanceFiles.hpp"
#include "util/AppPaths.hpp"
#include "util/ImageDecode.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QMetaObject>
#include <QPointer>
#include <QSet>
#include <QThreadPool>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace ItemIcons {
namespace {

/// 单个 zip 条目解压后的上限（任务给的数是 4 MiB）：模型 JSON 与贴图都到不了这么大，
/// 超了按"读不了"处理，等于跳过这一个物品。
constexpr qint64 kMaxEntryBytes = 4 * 1024 * 1024;
/// 父级链的深度上限：手写错的模型可以首尾相接成环。
constexpr int kMaxParentDepth = 32;
/// 图标边长上限：再大就不是"物品栏里的样子"了，也免得一次调用把内存吃光。
constexpr int kMaxIconSize = 512;

// ---------------------------------------------------------------------------
// 裸 deflate（RFC 1951）。puff 那一套：按位读、建规范 Huffman 表、逐符号解。
// ---------------------------------------------------------------------------

struct BitReader {
    const uchar *data = nullptr;
    qint64 size = 0;
    qint64 pos = 0;
    quint32 buffer = 0;
    int count = 0;
    bool error = false;
};

int nextBit(BitReader &b) {
    if (b.count == 0) {
        if (b.pos >= b.size) {
            b.error = true;
            return 0;
        }
        b.buffer = b.data[b.pos++];
        b.count = 8;
    }
    const int bit = int(b.buffer & 1u);
    b.buffer >>= 1;
    --b.count;
    return bit;
}

int readBits(BitReader &b, int n) {
    int value = 0;
    for (int i = 0; i < n; ++i) {
        value |= nextBit(b) << i;
    }
    return value;
}

struct HuffTable {
    short count[16] = {};
    int symbol[288] = {};
};

bool buildHuffman(HuffTable &table, const short *lengths, int count) {
    for (int i = 0; i < 16; ++i) {
        table.count[i] = 0;
    }
    for (int i = 0; i < count; ++i) {
        if (lengths[i] < 0 || lengths[i] > 15) {
            return false;
        }
        ++table.count[lengths[i]];
    }
    if (table.count[0] == count) {
        return true;  // 一张空表：没有码，正常（不用距离码的块就这样）
    }
    int left = 1;
    for (int len = 1; len <= 15; ++len) {
        left <<= 1;
        left -= table.count[len];
        if (left < 0) {
            return false;  // 码过满了，这串字节不是 deflate
        }
    }
    short offsets[16] = {};
    for (int len = 1; len < 15; ++len) {
        offsets[len + 1] = short(offsets[len] + table.count[len]);
    }
    for (int symbol = 0; symbol < count; ++symbol) {
        if (lengths[symbol] != 0) {
            table.symbol[offsets[lengths[symbol]]++] = symbol;
        }
    }
    return true;
}

int decodeSymbol(BitReader &b, const HuffTable &table) {
    int code = 0;
    int first = 0;
    int index = 0;
    for (int len = 1; len <= 15; ++len) {
        code |= nextBit(b);
        const int count = table.count[len];
        if (code - count < first) {
            return table.symbol[index + (code - first)];
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    b.error = true;
    return -1;
}

bool inflateRaw(const QByteArray &input, QByteArray *output, qint64 expected, qint64 limit) {
    output->clear();
    if (expected > limit) {
        return false;
    }
    output->reserve(int(expected));
    BitReader bits;
    bits.data = reinterpret_cast<const uchar *>(input.constData());
    bits.size = input.size();
    bool last = false;
    while (!last && !bits.error) {
        last = nextBit(bits) != 0;
        const int type = readBits(bits, 2);
        if (type == 0) {
            // 存储块：先补齐到字节边界
            bits.count = 0;
            bits.buffer = 0;
            if (bits.pos + 4 > bits.size) {
                return false;
            }
            const int length = bits.data[bits.pos] | (bits.data[bits.pos + 1] << 8);
            const int complement = bits.data[bits.pos + 2] | (bits.data[bits.pos + 3] << 8);
            bits.pos += 4;
            if ((length ^ 0xffff) != complement || bits.pos + length > bits.size) {
                return false;
            }
            if (output->size() + length > limit) {
                return false;
            }
            output->append(reinterpret_cast<const char *>(bits.data + bits.pos), length);
            bits.pos += length;
            continue;
        }
        HuffTable literals;
        HuffTable distances;
        if (type == 1) {
            short lengths[288];
            for (int i = 0; i < 144; ++i) lengths[i] = 8;
            for (int i = 144; i < 256; ++i) lengths[i] = 9;
            for (int i = 256; i < 280; ++i) lengths[i] = 7;
            for (int i = 280; i < 288; ++i) lengths[i] = 8;
            short distanceLengths[30];
            for (int i = 0; i < 30; ++i) distanceLengths[i] = 5;
            if (!buildHuffman(literals, lengths, 288) ||
                !buildHuffman(distances, distanceLengths, 30)) {
                return false;
            }
        } else if (type == 2) {
            static const int order[19] = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                          11, 4,  12, 3, 13, 2, 14, 1, 15};
            const int literalCount = readBits(bits, 5) + 257;
            const int distanceCount = readBits(bits, 5) + 1;
            const int codeCount = readBits(bits, 4) + 4;
            if (literalCount > 286 || distanceCount > 30) {
                return false;
            }
            short codeLengths[19] = {};
            for (int i = 0; i < codeCount; ++i) {
                codeLengths[order[i]] = short(readBits(bits, 3));
            }
            HuffTable codes;
            if (!buildHuffman(codes, codeLengths, 19)) {
                return false;
            }
            short lengths[286 + 30] = {};
            const int total = literalCount + distanceCount;
            int index = 0;
            while (index < total) {
                const int symbol = decodeSymbol(bits, codes);
                if (symbol < 0) {
                    return false;
                }
                if (symbol < 16) {
                    lengths[index++] = short(symbol);
                    continue;
                }
                int value = 0;
                int repeat = 0;
                if (symbol == 16) {
                    if (index == 0) {
                        return false;
                    }
                    value = lengths[index - 1];
                    repeat = 3 + readBits(bits, 2);
                } else if (symbol == 17) {
                    repeat = 3 + readBits(bits, 3);
                } else {
                    repeat = 11 + readBits(bits, 7);
                }
                if (index + repeat > total) {
                    return false;
                }
                while (repeat-- > 0) {
                    lengths[index++] = short(value);
                }
            }
            if (lengths[256] == 0) {
                return false;  // 没有结束码
            }
            if (!buildHuffman(literals, lengths, literalCount) ||
                !buildHuffman(distances, lengths + literalCount, distanceCount)) {
                return false;
            }
        } else {
            return false;  // BTYPE=3 是保留值
        }
        for (;;) {
            const int symbol = decodeSymbol(bits, literals);
            if (symbol < 0) {
                return false;
            }
            if (symbol < 256) {
                if (output->size() >= limit) {
                    return false;
                }
                output->append(char(symbol));
                continue;
            }
            if (symbol == 256) {
                break;
            }
            static const int kLengthBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,
                                                15, 17, 19, 23, 27, 31, 35, 43, 51,  59,
                                                67, 83, 99, 115, 131, 163, 195, 227, 258};
            static const int kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
            const int lengthIndex = symbol - 257;
            if (lengthIndex >= 29) {
                return false;
            }
            const int length = kLengthBase[lengthIndex] + readBits(bits, kLengthExtra[lengthIndex]);
            const int distanceSymbol = decodeSymbol(bits, distances);
            if (distanceSymbol < 0 || distanceSymbol >= 30) {
                return false;
            }
            static const int kDistanceBase[30] = {1,    2,    3,    4,    5,    7,     9,     13,
                                                  17,   25,   33,   49,   65,   97,    129,   193,
                                                  257,  385,  513,  769,  1025, 1537,  2049,  3073,
                                                  4097, 6145, 8193, 12289, 16385, 24577};
            static const int kDistanceExtra[30] = {0, 0, 0,  0,  1,  1,  2,  2,  3,  3,
                                                   4, 4, 5,  5,  6,  6,  7,  7,  8,  8,
                                                   9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
            const int distance =
                kDistanceBase[distanceSymbol] + readBits(bits, kDistanceExtra[distanceSymbol]);
            if (distance > output->size()) {
                return false;
            }
            if (output->size() + length > limit) {
                return false;
            }
            const int from = int(output->size()) - distance;
            for (int i = 0; i < length; ++i) {
                output->append(output->at(from + i));
            }
        }
    }
    return !bits.error;
}

// ---------------------------------------------------------------------------
// 读 zip：只认中央目录 + 单条解压，够画图标用。
// ---------------------------------------------------------------------------

quint16 readLe16(const QByteArray &bytes, int at) {
    return quint16(uchar(bytes.at(at)) | (uchar(bytes.at(at + 1)) << 8));
}

quint32 readLe32(const QByteArray &bytes, int at) {
    return quint32(uchar(bytes.at(at))) | (quint32(uchar(bytes.at(at + 1))) << 8) |
           (quint32(uchar(bytes.at(at + 2))) << 16) | (quint32(uchar(bytes.at(at + 3))) << 24);
}

struct ZipEntry {
    quint16 method = 0;
    quint32 compressed = 0;
    quint32 uncompressed = 0;
    quint32 localOffset = 0;
};

/// 一份 jar。第一次要用时才打开（打开 = 读中央目录），之后同一份不再碰盘的开头。
class Archive {
public:
    explicit Archive(QString path) : m_path(std::move(path)), m_file(m_path) {}

    /// 这个归档里有没有这一条；有就把它解出来（超过 4 MiB、坏了、加密都不算有）。
    bool read(const QString &name, QByteArray *out) {
        ensureOpen();
        if (!m_ok) {
            return false;
        }
        const ZipEntry *entry = lookup(name);
        if (entry == nullptr || entry->uncompressed > quint32(kMaxEntryBytes)) {
            return false;
        }
        if (!m_file.seek(qint64(entry->localOffset))) {
            return false;
        }
        const QByteArray header = m_file.read(30);
        if (header.size() != 30 || readLe32(header, 0) != 0x04034b50u) {
            return false;
        }
        const qint64 dataAt = qint64(entry->localOffset) + 30 + readLe16(header, 26) +
                              readLe16(header, 28);
        if (!m_file.seek(dataAt)) {
            return false;
        }
        const QByteArray compressed = m_file.read(qint64(entry->compressed));
        if (compressed.size() != qint64(entry->compressed)) {
            return false;
        }
        if (entry->method == 0) {
            *out = compressed;
            return true;
        }
        if (entry->method == 8) {
            return inflateRaw(compressed, out, qint64(entry->uncompressed), kMaxEntryBytes);
        }
        return false;  // 别的压缩方式（加密、LZMA…）不认
    }

private:
    void ensureOpen() {
        if (m_open) {
            return;
        }
        m_open = true;
        m_ok = open();
    }

    bool open() {
        if (!m_file.open(QIODevice::ReadOnly)) {
            return false;
        }
        const qint64 size = m_file.size();
        if (size < 22) {
            return false;
        }
        const qint64 tailLength = std::min<qint64>(size, 66000);
        if (!m_file.seek(size - tailLength)) {
            return false;
        }
        const QByteArray tail = m_file.read(tailLength);
        int eocd = -1;
        for (int i = tail.size() - 22; i >= 0; --i) {
            if (readLe32(tail, i) == 0x06054b50u) {
                eocd = i;
                break;
            }
        }
        if (eocd < 0) {
            return false;
        }
        const int entries = readLe16(tail, eocd + 10);
        const quint32 directorySize = readLe32(tail, eocd + 12);
        const quint32 directoryOffset = readLe32(tail, eocd + 16);
        // ZIP64（条目数是 0xFFFF / 偏移是 0xFFFFFFFF）不认：那种包一定是几十万个条目的大包，
        // 里面不会有我们要的东西。
        if (entries == 0xffff || directorySize == 0xffffffffu || directoryOffset == 0xffffffffu) {
            return false;
        }
        if (qint64(directoryOffset) + qint64(directorySize) > size) {
            return false;
        }
        if (!m_file.seek(qint64(directoryOffset))) {
            return false;
        }
        const QByteArray directory = m_file.read(qint64(directorySize));
        if (directory.size() != qint64(directorySize)) {
            return false;
        }
        int at = 0;
        for (int i = 0; i < entries; ++i) {
            if (at + 46 > directory.size() || readLe32(directory, at) != 0x02014b50u) {
                break;
            }
            const int nameLength = readLe16(directory, at + 28);
            const int extraLength = readLe16(directory, at + 30);
            const int commentLength = readLe16(directory, at + 32);
            if (at + 46 + nameLength > directory.size()) {
                break;
            }
            const QString name = QString::fromUtf8(directory.constData() + at + 46, nameLength);
            ZipEntry entry;
            entry.method = readLe16(directory, at + 10);
            entry.compressed = readLe32(directory, at + 20);
            entry.uncompressed = readLe32(directory, at + 24);
            entry.localOffset = readLe32(directory, at + 42);
            if (!name.endsWith(QLatin1Char('/')) && !name.isEmpty()) {
                if (!m_entries.contains(name)) {
                    m_entries.insert(name, entry);
                    m_byLower.insert(name.toLower(), name);
                }
            }
            at += 46 + nameLength + extraLength + commentLength;
        }
        return !m_entries.isEmpty();
    }

    const ZipEntry *lookup(const QString &name) const {
        const auto exact = m_entries.constFind(name);
        if (exact != m_entries.cend()) {
            return &exact.value();
        }
        // zip 的条目名区分大小写，而资源路径在所有版本里都是小写；模组自己改过大小写的那几份
        // 照样认（和 ZipUtil 里"找不到再不区分大小写找一遍"同一个做法）。
        const auto lower = m_byLower.constFind(name.toLower());
        if (lower == m_byLower.cend()) {
            return nullptr;
        }
        const auto again = m_entries.constFind(lower.value());
        return again == m_entries.cend() ? nullptr : &again.value();
    }

    QString m_path;
    QFile m_file;
    bool m_open = false;
    bool m_ok = false;
    QHash<QString, ZipEntry> m_entries;
    QHash<QString, QString> m_byLower;
};

/// 一次 render() 的 jar 集合：按给定顺序找，每份只打开一次。
class JarSet {
public:
    explicit JarSet(const QStringList &paths) {
        m_archives.reserve(size_t(paths.size()));
        for (const QString &path : paths) {
            if (!path.trimmed().isEmpty()) {
                m_archives.push_back(std::make_unique<Archive>(path));
            }
        }
    }

    bool read(const QString &name, QByteArray *out) {
        for (const std::unique_ptr<Archive> &archive : m_archives) {
            if (archive->read(name, out)) {
                return true;
            }
        }
        return false;
    }

private:
    std::vector<std::unique_ptr<Archive>> m_archives;
};

// ---------------------------------------------------------------------------
// 标识符与 JSON 小工具
// ---------------------------------------------------------------------------

/// `mymod:thing/x` → (mymod, thing/x)；不写命名空间时是 minecraft。
bool splitId(const QString &raw, QString *nameSpace, QString *path) {
    const QString id = raw.trimmed();
    if (id.isEmpty()) {
        return false;
    }
    const int colon = id.indexOf(QLatin1Char(':'));
    const QString left = colon < 0 ? QStringLiteral("minecraft") : id.left(colon);
    const QString right = colon < 0 ? id : id.mid(colon + 1);
    if (left.isEmpty() || right.isEmpty() || right.contains(QLatin1String("..")) ||
        right.contains(QLatin1Char('\\'))) {
        return false;
    }
    *nameSpace = left;
    *path = right;
    return true;
}

QString joinId(const QString &nameSpace, const QString &path) {
    return nameSpace + QLatin1Char(':') + path;
}

void readVec3(const QJsonValue &value, double *out) {
    const QJsonArray array = value.toArray();
    if (array.size() != 3) {
        return;
    }
    for (int i = 0; i < 3; ++i) {
        out[i] = array.at(i).toDouble(out[i]);
    }
}

// ---------------------------------------------------------------------------
// 模型：items 定义、父级链、textures / elements / display 合并
// ---------------------------------------------------------------------------

/// 老版本（没有 `items/` 定义的那几档）认得的染色表。
///
/// 只放草方块、草、蕨、藤蔓、睡莲和各种树叶这几样，取原版默认颜色；表外的物品一律不染。
/// 1.21.4 起颜色写在 `items` 定义的 `tints` 里，不走这张表。
int legacyTint(const QString &nameSpace, const QString &path) {
    if (nameSpace != QLatin1String("minecraft")) {
        return -1;
    }
    static const QHash<QString, int> table = {
        {QStringLiteral("grass_block"), 0x7CBD6B},
        {QStringLiteral("grass"), 0x7CBD6B},
        {QStringLiteral("fern"), 0x7CBD6B},
        {QStringLiteral("tall_grass"), 0x7CBD6B},
        {QStringLiteral("vine"), 0x48B518},
        {QStringLiteral("lily_pad"), 0x208030},
        {QStringLiteral("oak_leaves"), 0x48B518},
        {QStringLiteral("jungle_leaves"), 0x48B518},
        {QStringLiteral("acacia_leaves"), 0x48B518},
        {QStringLiteral("dark_oak_leaves"), 0x48B518},
        {QStringLiteral("mangrove_leaves"), 0x48B518},
        {QStringLiteral("azalea_leaves"), 0x48B518},
        {QStringLiteral("flowering_azalea_leaves"), 0x48B518},
        {QStringLiteral("birch_leaves"), 0x80A755},
        {QStringLiteral("spruce_leaves"), 0x619961},
    };
    return table.value(path, -1);
}

/// `tints` 那一串数组 → 颜色（-1 = 这一层不染）。
///
/// 认三种：`constant` 用 `value`；`grass` 用 0x7CBD6B；其余有 `default` 就用它。
/// 颜色在原版 JSON 里是带 alpha 的 32 位写法，**可以是负数**（0xFF48B518 就写成 -12012264），
/// 所以"这一层不染"只能另拿一个布尔记，不能拿负号当哨兵。
QVector<int> parseTints(const QJsonArray &array) {
    QVector<int> tints;
    for (const QJsonValue &value : array) {
        const QJsonObject source = value.toObject();
        const QString type = source.value(QStringLiteral("type")).toString();
        qint64 color = 0;
        bool haveColor = false;
        if (type == QLatin1String("minecraft:constant") &&
            source.value(QStringLiteral("value")).isDouble()) {
            color = source.value(QStringLiteral("value")).toInteger();
            haveColor = true;
        } else if (type == QLatin1String("minecraft:grass")) {
            color = 0x7CBD6B;
            haveColor = true;
        } else if (source.value(QStringLiteral("default")).isDouble()) {
            color = source.value(QStringLiteral("default")).toInteger();
            haveColor = true;
        }
        tints.append(haveColor ? int(quint32(color) & 0xFFFFFFu) : -1);
    }
    return tints;
}

/// 在一份 `items` 定义里找能画的 `minecraft:model`：有 `fallback` 先走 `fallback`，
/// 其余按字段名顺序找第一个。`special` / 找不到返回空对象。
QJsonObject findModelNode(const QJsonObject &node, int depth) {
    if (node.isEmpty() || depth > 16) {
        return {};
    }
    if (node.value(QStringLiteral("type")).toString() == QLatin1String("minecraft:model")) {
        return node;
    }
    if (node.value(QStringLiteral("fallback")).isObject()) {
        const QJsonObject fallback = findModelNode(node.value(QStringLiteral("fallback")).toObject(),
                                                   depth + 1);
        if (!fallback.isEmpty()) {
            return fallback;
        }
    }
    for (auto it = node.begin(); it != node.end(); ++it) {
        if (it.key() == QLatin1String("fallback")) {
            continue;
        }
        if (it.value().isObject()) {
            const QJsonObject found = findModelNode(it.value().toObject(), depth + 1);
            if (!found.isEmpty()) {
                return found;
            }
        } else if (it.value().isArray()) {
            const QJsonArray array = it.value().toArray();
            for (const QJsonValue &value : array) {
                if (!value.isObject()) {
                    continue;
                }
                const QJsonObject found = findModelNode(value.toObject(), depth + 1);
                if (!found.isEmpty()) {
                    return found;
                }
            }
        }
    }
    return {};
}

/// `display.gui` 的变换。缺省值是方块模型的常规值（`block/block` 里那一份）。
struct Display {
    double rotation[3] = {30.0, 225.0, 0.0};
    double translation[3] = {0.0, 0.0, 0.0};
    double scale[3] = {0.625, 0.625, 0.625};
};

/// 只覆盖这份 JSON 里写了的字段：子模型的 `gui` 常常只改 `rotation`。
void applyGuiDisplay(const QJsonObject &gui, Display *display) {
    if (gui.value(QStringLiteral("rotation")).isArray()) {
        readVec3(gui.value(QStringLiteral("rotation")), display->rotation);
    }
    if (gui.value(QStringLiteral("translation")).isArray()) {
        readVec3(gui.value(QStringLiteral("translation")), display->translation);
    }
    if (gui.value(QStringLiteral("scale")).isArray()) {
        readVec3(gui.value(QStringLiteral("scale")), display->scale);
    }
}

struct ResolvedModel {
    QHash<QString, QString> textures;  ///< 合并后的原始值（`#变量` 还没解）
    QJsonArray elements;
    bool hasElements = false;
    Display display;
    bool flat = false;                 ///< 父级链走到了 item/generated / builtin/generated
    QVector<int> tints;                ///< -1 = 这一层不染
};

/// 按父级链把模型收齐。返回 false = 这个物品画不出来（没有模型、JSON 坏了、`builtin/entity`）。
bool resolveModel(JarSet &jars, const QString &itemId, ResolvedModel *model) {
    QString nameSpace;
    QString path;
    if (!splitId(itemId, &nameSpace, &path)) {
        return false;
    }

    QString modelId;
    bool haveItemsDefinition = false;
    QByteArray bytes;
    if (jars.read(QStringLiteral("assets/%1/items/%2.json").arg(nameSpace, path), &bytes)) {
        QJsonParseError error;
        const QJsonDocument document = QJsonDocument::fromJson(bytes, &error);
        if (error.error != QJsonParseError::NoError || !document.isObject()) {
            return false;
        }
        const QJsonObject node = findModelNode(
            document.object().value(QStringLiteral("model")).toObject(), 0);
        if (node.isEmpty()) {
            return false;  // 这个物品只有 special / 没有可画的模型
        }
        modelId = node.value(QStringLiteral("model")).toString();
        if (modelId.isEmpty()) {
            return false;
        }
        model->tints = parseTints(node.value(QStringLiteral("tints")).toArray());
        haveItemsDefinition = true;
    } else {
        modelId = joinId(nameSpace, QStringLiteral("item/") + path);
    }
    if (!haveItemsDefinition) {
        const int legacy = legacyTint(nameSpace, path);
        if (legacy >= 0) {
            model->tints.append(legacy);
        }
    }

    // 沿 parent 往上收：leaf → root
    QList<QJsonObject> chain;
    QSet<QString> seen;
    QString current = modelId;
    for (int depth = 0; depth < kMaxParentDepth; ++depth) {
        QString modelSpace;
        QString modelPath;
        if (!splitId(current, &modelSpace, &modelPath)) {
            break;
        }
        const QString id = joinId(modelSpace, modelPath);
        if (seen.contains(id)) {
            break;  // 父级成环
        }
        seen.insert(id);
        if (id == QLatin1String("minecraft:builtin/generated") ||
            id == QLatin1String("minecraft:item/generated")) {
            model->flat = true;
            break;
        }
        if (id == QLatin1String("minecraft:builtin/entity")) {
            return false;  // 箱子、床、旗帜、盾、头颅那一类：画不出来
        }
        QByteArray json;
        if (!jars.read(QStringLiteral("assets/%1/models/%2.json").arg(modelSpace, modelPath), &json)) {
            break;  // 父级缺了：拿手上这些画，画不出来再说
        }
        QJsonParseError error;
        const QJsonDocument document = QJsonDocument::fromJson(json, &error);
        if (error.error != QJsonParseError::NoError || !document.isObject()) {
            return false;
        }
        const QJsonObject object = document.object();
        chain.append(object);
        const QString parent = object.value(QStringLiteral("parent")).toString();
        if (parent.isEmpty()) {
            break;
        }
        current = parent;
    }

    // 合并：root → leaf（子覆盖父）
    for (int i = chain.size() - 1; i >= 0; --i) {
        const QJsonObject &object = chain.at(i);
        const QJsonObject textures = object.value(QStringLiteral("textures")).toObject();
        for (auto it = textures.begin(); it != textures.end(); ++it) {
            // 值有两种写法：`"minecraft:block/stone"`，或者 1.21.6 起那种对象
            // `{"sprite":"minecraft:block/glass","force_translucent":true}`（玻璃、冰这一类）。
            if (it.value().isString()) {
                model->textures.insert(it.key(), it.value().toString());
            } else if (it.value().isObject()) {
                const QJsonValue sprite = it.value().toObject().value(QStringLiteral("sprite"));
                if (sprite.isString()) {
                    model->textures.insert(it.key(), sprite.toString());
                }
            }
        }
        if (object.value(QStringLiteral("elements")).isArray()) {
            model->elements = object.value(QStringLiteral("elements")).toArray();
            model->hasElements = true;
        }
        const QJsonObject display = object.value(QStringLiteral("display")).toObject();
        if (display.value(QStringLiteral("gui")).isObject()) {
            applyGuiDisplay(display.value(QStringLiteral("gui")).toObject(), &model->display);
        }
    }
    return model->hasElements || model->flat;
}

/// `#变量` 一路解到底。解不出来（环、缺键）返回空串。
QString resolveTextureRef(const QHash<QString, QString> &textures, const QString &reference) {
    QString value = reference;
    for (int hop = 0; hop < 16; ++hop) {
        if (!value.startsWith(QLatin1Char('#'))) {
            return value;
        }
        const QString key = value.mid(1);
        if (!textures.contains(key)) {
            return {};
        }
        value = textures.value(key);
    }
    return {};
}

/// 贴图 ID → 图。动画（高大于宽）只取最上面一帧。
QImage loadTexture(JarSet &jars, const QString &textureId) {
    QString nameSpace;
    QString path;
    if (!splitId(textureId, &nameSpace, &path)) {
        return {};
    }
    QByteArray bytes;
    if (!jars.read(QStringLiteral("assets/%1/textures/%2.png").arg(nameSpace, path), &bytes)) {
        return {};
    }
    QImage image = ImageDecode::decode(bytes);
    if (image.isNull()) {
        return {};
    }
    if (image.format() != QImage::Format_ARGB32) {
        image = image.convertToFormat(QImage::Format_ARGB32);
    }
    if (image.height() > image.width()) {
        image = image.copy(0, 0, image.width(), image.width());
    }
    return image;
}

QImage textureImage(JarSet &jars, const QString &textureId, QHash<QString, QImage> &cache) {
    const auto found = cache.constFind(textureId);
    if (found != cache.cend()) {
        return found.value();  // 空图也缓存：同一个缺贴图不再重读一次
    }
    const QImage image = loadTexture(jars, textureId);
    cache.insert(textureId, image);
    return image;
}

// ---------------------------------------------------------------------------
// 画：公共的像素混合
// ---------------------------------------------------------------------------

/// 一个像素的 source-over（画布是 ARGB32 直存 alpha）。
inline void blendPixel(QRgb &destination, int red, int green, int blue, int alpha) {
    if (alpha <= 0) {
        return;
    }
    if (alpha >= 255) {
        destination = qRgba(red, green, blue, 255);
        return;
    }
    const int backAlpha = qAlpha(destination);
    const int scaledBack = backAlpha * (255 - alpha) / 255;
    const int outAlpha = alpha + scaledBack;
    if (outAlpha <= 0) {
        destination = 0;
        return;
    }
    const int r = (red * alpha + qRed(destination) * scaledBack) / outAlpha;
    const int g = (green * alpha + qGreen(destination) * scaledBack) / outAlpha;
    const int b = (blue * alpha + qBlue(destination) * scaledBack) / outAlpha;
    destination = qRgba(r, g, b, outAlpha);
}

inline int tintChannel(int value, int tint, int channel) {
    if (tint < 0) {
        return value;
    }
    const int factor = (tint >> channel) & 0xFF;
    return (value * factor + 127) / 255;
}

// ---------------------------------------------------------------------------
// 画：平面物品（layer0、layer1… 依次叠）
// ---------------------------------------------------------------------------

void drawLayer(QImage &canvas, const QImage &texture, int tint) {
    const int size = canvas.width();
    const int width = texture.width();
    const int height = texture.height();
    for (int y = 0; y < size; ++y) {
        const int sourceY = int(qint64(y) * height / size);
        QRgb *line = reinterpret_cast<QRgb *>(canvas.scanLine(y));
        const QRgb *source =
            reinterpret_cast<const QRgb *>(texture.constScanLine(qBound(0, sourceY, height - 1)));
        for (int x = 0; x < size; ++x) {
            const int sourceX = int(qint64(x) * width / size);
            const QRgb pixel = source[qBound(0, sourceX, width - 1)];
            blendPixel(line[x], tintChannel(qRed(pixel), tint, 16), tintChannel(qGreen(pixel), tint, 8),
                       tintChannel(qBlue(pixel), tint, 0), qAlpha(pixel));
        }
    }
}

QImage renderLayers(JarSet &jars, const ResolvedModel &model, int size,
                    QHash<QString, QImage> &textureCache) {
    QList<QPair<int, QString>> layers;
    for (auto it = model.textures.begin(); it != model.textures.end(); ++it) {
        if (!it.key().startsWith(QLatin1String("layer"))) {
            continue;
        }
        bool ok = false;
        const int index = it.key().mid(5).toInt(&ok);
        if (!ok || index < 0) {
            continue;
        }
        layers.append({index, it.value()});
    }
    if (layers.isEmpty()) {
        return {};
    }
    std::sort(layers.begin(), layers.end(),
              [](const QPair<int, QString> &left, const QPair<int, QString> &right) {
                  return left.first < right.first;
              });

    QImage canvas(size, size, QImage::Format_ARGB32);
    canvas.fill(0);
    bool painted = false;
    for (const QPair<int, QString> &layer : layers) {
        const int index = layer.first;
        if (index >= 16) {
            continue;  // layer16 之后不是原版写法
        }
        const QString textureId = resolveTextureRef(model.textures, layer.second);
        if (textureId.isEmpty()) {
            return {};  // 贴图引用解不开
        }
        const QImage texture = textureImage(jars, textureId, textureCache);
        if (texture.isNull()) {
            return {};  // 贴图缺了：这个物品画不出来
        }
        drawLayer(canvas, texture, index < model.tints.size() ? model.tints.at(index) : -1);
        painted = true;
    }
    return painted ? canvas : QImage();
}

// ---------------------------------------------------------------------------
// 画：带 elements 的方块模型
// ---------------------------------------------------------------------------

struct ElementRotation {
    bool enabled = false;
    double origin[3] = {0.0, 0.0, 0.0};
    QChar axis = QLatin1Char('y');
    double angle = 0.0;
    bool rescale = false;
};

/// 元素自己的 `rotation`：绕 origin 按右手方向转，`rescale` 把垂直于转轴的两轴放大 1/cos。
void rotateElement(const ElementRotation &rotation, double *point) {
    if (!rotation.enabled || rotation.angle == 0.0) {
        return;
    }
    double x = point[0] - rotation.origin[0];
    double y = point[1] - rotation.origin[1];
    double z = point[2] - rotation.origin[2];
    const double radians = rotation.angle * 3.14159265358979323846 / 180.0;
    const double cosine = std::cos(radians);
    const double sine = std::sin(radians);
    if (rotation.axis == QLatin1Char('x')) {
        const double ny = y * cosine - z * sine;
        const double nz = y * sine + z * cosine;
        y = ny;
        z = nz;
    } else if (rotation.axis == QLatin1Char('z')) {
        const double nx = x * cosine - y * sine;
        const double ny = x * sine + y * cosine;
        x = nx;
        y = ny;
    } else {
        const double nx = x * cosine + z * sine;
        const double nz = -x * sine + z * cosine;
        x = nx;
        z = nz;
    }
    if (rotation.rescale) {
        const double factor = 1.0 / std::max(0.05, std::abs(cosine));
        if (rotation.axis == QLatin1Char('x')) {
            y *= factor;
            z *= factor;
        } else if (rotation.axis == QLatin1Char('z')) {
            x *= factor;
            y *= factor;
        } else {
            x *= factor;
            z *= factor;
        }
    }
    point[0] = x + rotation.origin[0];
    point[1] = y + rotation.origin[1];
    point[2] = z + rotation.origin[2];
}

/// 模型坐标（0..16）→ 显示坐标：居中 → 缩放 → 绕 X、Y、Z 转 → 平移。
///
/// 平移的单位是**十六分之一格**（原版 display 里 `[0,3,0]` 是往上 3 个单位，不是 3 格），
/// 这里先除 16 再和居中后的坐标相加。
void toDisplay(const Display &display, const double *model, double *out) {
    double x = (model[0] / 16.0 - 0.5) * display.scale[0];
    double y = (model[1] / 16.0 - 0.5) * display.scale[1];
    double z = (model[2] / 16.0 - 0.5) * display.scale[2];

    const double radiansX = display.rotation[0] * 3.14159265358979323846 / 180.0;
    const double radiansY = display.rotation[1] * 3.14159265358979323846 / 180.0;
    const double radiansZ = display.rotation[2] * 3.14159265358979323846 / 180.0;
    const double cosX = std::cos(radiansX);
    const double sinX = std::sin(radiansX);
    const double cosY = std::cos(radiansY);
    const double sinY = std::sin(radiansY);
    const double cosZ = std::cos(radiansZ);
    const double sinZ = std::sin(radiansZ);

    // 绕 X
    double ny = y * cosX - z * sinX;
    double nz = y * sinX + z * cosX;
    y = ny;
    z = nz;
    // 绕 Y
    double nx = x * cosY + z * sinY;
    nz = -x * sinY + z * cosY;
    x = nx;
    z = nz;
    // 绕 Z
    nx = x * cosZ - y * sinZ;
    ny = x * sinZ + y * cosZ;
    x = nx;
    y = ny;

    out[0] = x + display.translation[0] / 16.0;
    out[1] = y + display.translation[1] / 16.0;
    out[2] = z + display.translation[2] / 16.0;
}

/// 一个面：四个角 + 一组 UV。
struct Quad {
    double corner[4][3] = {};  ///< (s,t) = (0,0) (1,0) (0,1) (1,1)
    double u1 = 0.0;
    double v1 = 0.0;
    double u2 = 16.0;
    double v2 = 16.0;
    int uvRotation = 0;
    int tintIndex = -1;
    double shade = 1.0;
    int textureIndex = 0;
    double screenX[4] = {};
    double screenY[4] = {};
    double depth = 0.0;
};

/// 六个面的名字；顺序不影响结果（画的时候按深度排）。
const QStringList &faceNames() {
    static const QStringList names = {
        QStringLiteral("down"), QStringLiteral("up"),   QStringLiteral("north"),
        QStringLiteral("south"), QStringLiteral("west"), QStringLiteral("east"),
    };
    return names;
}

/// 面的明暗：上 1.0、下 0.5、南北 0.8、东西 0.6（原版那套常数）。
double faceShade(const QString &face) {
    if (face == QLatin1String("up")) {
        return 1.0;
    }
    if (face == QLatin1String("down")) {
        return 0.5;
    }
    if (face == QLatin1String("north") || face == QLatin1String("south")) {
        return 0.8;
    }
    return 0.6;
}

/// 没写 `uv` 时按坐标推（原版那张表）。
void autoUv(const QString &face, const double *from, const double *to, Quad *quad) {
    const double x1 = from[0];
    const double y1 = from[1];
    const double z1 = from[2];
    const double x2 = to[0];
    const double y2 = to[1];
    const double z2 = to[2];
    if (face == QLatin1String("down")) {
        quad->u1 = x1;
        quad->v1 = 16.0 - z2;
        quad->u2 = x2;
        quad->v2 = 16.0 - z1;
    } else if (face == QLatin1String("up")) {
        quad->u1 = x1;
        quad->v1 = z1;
        quad->u2 = x2;
        quad->v2 = z2;
    } else if (face == QLatin1String("north")) {
        quad->u1 = 16.0 - x2;
        quad->v1 = 16.0 - y2;
        quad->u2 = 16.0 - x1;
        quad->v2 = 16.0 - y1;
    } else if (face == QLatin1String("south")) {
        quad->u1 = x1;
        quad->v1 = 16.0 - y2;
        quad->u2 = x2;
        quad->v2 = 16.0 - y1;
    } else if (face == QLatin1String("west")) {
        quad->u1 = z1;
        quad->v1 = 16.0 - y2;
        quad->u2 = z2;
        quad->v2 = 16.0 - y1;
    } else {
        quad->u1 = 16.0 - z2;
        quad->v1 = 16.0 - y2;
        quad->u2 = 16.0 - z1;
        quad->v2 = 16.0 - y1;
    }
}

/// 四个角的模型坐标。u 轴与 v 轴朝哪边由面决定：见下面那组 `(s,t)` 表达式。
void faceCorners(const QString &face, const double *from, const double *to, double (*corners)[3]) {
    const double x1 = from[0];
    const double y1 = from[1];
    const double z1 = from[2];
    const double x2 = to[0];
    const double y2 = to[1];
    const double z2 = to[2];
    // (s,t) 的顺序：0=(0,0) 1=(1,0) 2=(0,1) 3=(1,1)
    for (int i = 0; i < 4; ++i) {
        const double s = (i == 1 || i == 3) ? 1.0 : 0.0;
        const double t = (i >= 2) ? 1.0 : 0.0;
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;
        if (face == QLatin1String("north")) {
            x = x2 - s * (x2 - x1);
            y = y2 - t * (y2 - y1);
            z = z1;
        } else if (face == QLatin1String("south")) {
            x = x1 + s * (x2 - x1);
            y = y2 - t * (y2 - y1);
            z = z2;
        } else if (face == QLatin1String("west")) {
            x = x1;
            y = y2 - t * (y2 - y1);
            z = z1 + s * (z2 - z1);
        } else if (face == QLatin1String("east")) {
            x = x2;
            y = y2 - t * (y2 - y1);
            z = z2 - s * (z2 - z1);
        } else if (face == QLatin1String("up")) {
            x = x1 + s * (x2 - x1);
            y = y2;
            z = z1 + t * (z2 - z1);
        } else {
            x = x1 + s * (x2 - x1);
            y = y1;
            z = z2 - t * (z2 - z1);
        }
        corners[i][0] = x;
        corners[i][1] = y;
        corners[i][2] = z;
    }
}

void drawQuad(QImage &canvas, const Quad &quad, const QImage &texture, int tint) {
    const double dx1x = quad.screenX[1] - quad.screenX[0];
    const double dx1y = quad.screenY[1] - quad.screenY[0];
    const double dx2x = quad.screenX[2] - quad.screenX[0];
    const double dx2y = quad.screenY[2] - quad.screenY[0];
    const double determinant = dx1x * dx2y - dx1y * dx2x;
    if (std::abs(determinant) < 1e-9) {
        return;  // 侧着看的面：投影成一条线
    }
    const int size = canvas.width();
    double minX = quad.screenX[0];
    double maxX = quad.screenX[0];
    double minY = quad.screenY[0];
    double maxY = quad.screenY[0];
    for (int i = 1; i < 4; ++i) {
        minX = std::min(minX, quad.screenX[i]);
        maxX = std::max(maxX, quad.screenX[i]);
        minY = std::min(minY, quad.screenY[i]);
        maxY = std::max(maxY, quad.screenY[i]);
    }
    const int firstX = qBound(0, int(std::floor(minX)), size);
    const int lastX = qBound(0, int(std::ceil(maxX)), size);
    const int firstY = qBound(0, int(std::floor(minY)), size);
    const int lastY = qBound(0, int(std::ceil(maxY)), size);
    const int textureWidth = texture.width();
    const int textureHeight = texture.height();
    for (int y = firstY; y < lastY; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(canvas.scanLine(y));
        const double py = y + 0.5 - quad.screenY[0];
        for (int x = firstX; x < lastX; ++x) {
            const double px = x + 0.5 - quad.screenX[0];
            const double s = (px * dx2y - py * dx2x) / determinant;
            if (s < 0.0 || s > 1.0) {
                continue;
            }
            const double t = (dx1x * py - dx1y * px) / determinant;
            if (t < 0.0 || t > 1.0) {
                continue;
            }
            double sourceS = s;
            double sourceT = t;
            switch (quad.uvRotation) {
                case 90:
                    sourceS = t;
                    sourceT = 1.0 - s;
                    break;
                case 180:
                    sourceS = 1.0 - s;
                    sourceT = 1.0 - t;
                    break;
                case 270:
                    sourceS = 1.0 - t;
                    sourceT = s;
                    break;
                default:
                    break;
            }
            const double u = quad.u1 + sourceS * (quad.u2 - quad.u1);
            const double v = quad.v1 + sourceT * (quad.v2 - quad.v1);
            const int texelX = qBound(0, int(std::floor(u / 16.0 * textureWidth)), textureWidth - 1);
            const int texelY = qBound(0, int(std::floor(v / 16.0 * textureHeight)), textureHeight - 1);
            const QRgb pixel = reinterpret_cast<const QRgb *>(texture.constScanLine(texelY))[texelX];
            const int alpha = qAlpha(pixel);
            if (alpha == 0) {
                continue;
            }
            int red = qRed(pixel);
            int green = qGreen(pixel);
            int blue = qBlue(pixel);
            if (tint >= 0) {
                red = (red * qRed(tint) + 127) / 255;
                green = (green * qGreen(tint) + 127) / 255;
                blue = (blue * qBlue(tint) + 127) / 255;
            }
            if (quad.shade != 1.0) {
                red = int(std::lround(red * quad.shade));
                green = int(std::lround(green * quad.shade));
                blue = int(std::lround(blue * quad.shade));
            }
            blendPixel(line[x], qBound(0, red, 255), qBound(0, green, 255), qBound(0, blue, 255),
                       alpha);
        }
    }
}

QImage renderElements(JarSet &jars, const ResolvedModel &model, int size,
                      QHash<QString, QImage> &textureCache) {
    QVector<Quad> quads;
    QVector<QImage> images;
    QHash<QString, int> imageIndex;
    for (const QJsonValue &elementValue : model.elements) {
        const QJsonObject element = elementValue.toObject();
        if (element.isEmpty()) {
            continue;
        }
        double from[3] = {0.0, 0.0, 0.0};
        double to[3] = {16.0, 16.0, 16.0};
        readVec3(element.value(QStringLiteral("from")), from);
        readVec3(element.value(QStringLiteral("to")), to);

        ElementRotation rotation;
        const QJsonObject rotationObject = element.value(QStringLiteral("rotation")).toObject();
        if (!rotationObject.isEmpty()) {
            rotation.enabled = true;
            readVec3(rotationObject.value(QStringLiteral("origin")), rotation.origin);
            const QString axis = rotationObject.value(QStringLiteral("axis")).toString();
            rotation.axis = axis.isEmpty() ? QLatin1Char('y') : axis.at(0);
            rotation.angle = rotationObject.value(QStringLiteral("angle")).toDouble(0.0);
            rotation.rescale = rotationObject.value(QStringLiteral("rescale")).toBool(false);
        }

        const QJsonObject faces = element.value(QStringLiteral("faces")).toObject();
        for (const QString &face : faceNames()) {
            const QJsonObject faceObject = faces.value(face).toObject();
            if (faceObject.isEmpty()) {
                continue;
            }
            const QString textureId =
                resolveTextureRef(model.textures, faceObject.value(QStringLiteral("texture")).toString());
            if (textureId.isEmpty()) {
                return {};
            }
            const QImage image = textureImage(jars, textureId, textureCache);
            if (image.isNull()) {
                return {};  // 贴图缺了：这个物品画不出来
            }
            int imageSlot = imageIndex.value(textureId, -1);
            if (imageSlot < 0) {
                imageSlot = images.size();
                images.append(image);
                imageIndex.insert(textureId, imageSlot);
            }

            Quad quad;
            quad.textureIndex = imageSlot;
            faceCorners(face, from, to, quad.corner);
            const QJsonArray uv = faceObject.value(QStringLiteral("uv")).toArray();
            if (uv.size() == 4) {
                quad.u1 = uv.at(0).toDouble(0.0);
                quad.v1 = uv.at(1).toDouble(0.0);
                quad.u2 = uv.at(2).toDouble(16.0);
                quad.v2 = uv.at(3).toDouble(16.0);
            } else {
                autoUv(face, from, to, &quad);
            }
            const int turn =
                ((faceObject.value(QStringLiteral("rotation")).toInt(0) % 360) + 360) % 360;
            quad.uvRotation = (turn % 90 == 0) ? turn : 0;
            quad.tintIndex = faceObject.value(QStringLiteral("tintindex")).toInt(-1);
            const bool shaded = !faceObject.contains(QStringLiteral("shade")) ||
                                faceObject.value(QStringLiteral("shade")).toBool(true);
            quad.shade = shaded ? faceShade(face) : 1.0;
            double depthSum = 0.0;
            for (int i = 0; i < 4; ++i) {
                double point[3] = {quad.corner[i][0], quad.corner[i][1], quad.corner[i][2]};
                rotateElement(rotation, point);
                double displayed[3] = {0.0, 0.0, 0.0};
                toDisplay(model.display, point, displayed);
                // 正交投影：显示坐标的 -0.5..0.5 铺满 size 个像素，屏幕 y 朝下
                quad.screenX[i] = size * (0.5 + displayed[0]);
                quad.screenY[i] = size * (0.5 - displayed[1]);
                depthSum += displayed[2];
            }
            quad.depth = depthSum / 4.0;
            quads.append(quad);
        }
    }
    if (quads.isEmpty()) {
        return {};
    }
    std::stable_sort(quads.begin(), quads.end(), [](const Quad &left, const Quad &right) {
        return left.depth > right.depth;  // 远的先画
    });

    QImage canvas(size, size, QImage::Format_ARGB32);
    canvas.fill(0);
    for (const Quad &quad : quads) {
        const int tint = quad.tintIndex >= 0 && quad.tintIndex < model.tints.size()
                             ? model.tints.at(quad.tintIndex)
                             : -1;
        drawQuad(canvas, quad, images.at(quad.textureIndex), tint);
    }
    return canvas;
}

QImage renderModel(JarSet &jars, const ResolvedModel &model, int size,
                   QHash<QString, QImage> &textureCache) {
    if (model.hasElements) {
        return renderElements(jars, model, size, textureCache);
    }
    if (model.flat) {
        return renderLayers(jars, model, size, textureCache);
    }
    return {};
}

}  // namespace

QHash<QString, QImage> render(const QStringList &jarPaths, const QStringList &itemIds,
                                         int size) {
    QHash<QString, QImage> result;
    if (size <= 0 || size > kMaxIconSize || jarPaths.isEmpty() || itemIds.isEmpty()) {
        return result;
    }
    JarSet jars(jarPaths);
    QHash<QString, QImage> textureCache;
    QSet<QString> tried;
    for (const QString &raw : itemIds) {
        const QString id = raw.trimmed();
        if (id.isEmpty() || tried.contains(id)) {
            continue;
        }
        tried.insert(id);
        ResolvedModel model;
        if (!resolveModel(jars, id, &model)) {
            continue;
        }
        const QImage image = renderModel(jars, model, size, textureCache);
        if (!image.isNull()) {
            result.insert(id, image);
        }
    }
    return result;
}

QStringList jarsFor(const QString &versionId) {
    QStringList jars;
    if (versionId.trimmed().isEmpty()) {
        return jars;
    }
    const QString gameJar = InstanceFiles::jarPath(versionId);
    if (!gameJar.isEmpty() && QFileInfo(gameJar).isFile()) {
        jars << gameJar;
    }
    const QString modsDir = AppPaths::versionDir(versionId) + QLatin1Char('/') +
                            ResourceCatalog::folderForKind(ResourceCatalog::Kind::Mod);
    const QFileInfoList mods =
        QDir(modsDir).entryInfoList({QStringLiteral("*.jar")}, QDir::Files, QDir::Name);
    for (const QFileInfo &mod : mods) {
        jars << mod.absoluteFilePath();
    }
    return jars;
}

void load(const QStringList &jarPaths, const QStringList &itemIds, int size,
                     QObject *context,
                     std::function<void(const QHash<QString, QImage> &)> done) {
    if (context == nullptr) {
        return;
    }
    const QPointer<QObject> guard(context);
    QThreadPool::globalInstance()->start([jarPaths, itemIds, size, guard, done]() {
        const QHash<QString, QImage> icons = render(jarPaths, itemIds, size);
        QObject *target = guard.data();
        if (target == nullptr) {
            return;  // context 先没了：不回调
        }
        // 投到 context 所在线程；context 在事件送达之前被销毁时 Qt 也会丢掉这一发。
        QMetaObject::invokeMethod(target, [done, icons]() {
            if (done) {
                done(icons);
            }
        });
    });
}

}  // namespace ItemIcons

