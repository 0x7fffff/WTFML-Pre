/**
 * @file CompanionMod.cpp
 * @brief 游戏内提问的模组：清单解析与存取、jar 在盘上的位置、拼启动参数（见 .hpp）。
 */

#include "CompanionMod.hpp"

#include "util/AppPaths.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSaveFile>

namespace {

/// 发版件（GitHub Release）的根。清单在 `latest/download/` 下，jar 在 `download/v<版本>/` 下。
/// 换成别的宿主只动这一处；验证工程用 `setReleaseBaseOverride()` 指到本机假服务器。
constexpr char kReleaseBase[] = "https://github.com/Hyperlands/WTFML-Companion/releases";

QString &releaseBaseOverride() {
    static QString base;
    return base;
}

QString releaseBase() {
    const QString override = releaseBaseOverride();
    return override.isEmpty() ? QString::fromLatin1(kReleaseBase) : override;
}

/// 一个路径段：非空、首字符是字母或数字，其余是字母、数字与 `._+-`。
///
/// 版本号、制品名这几样都要拼进地址和盘上的目录名，带 `/`、`\`、`..` 的一律不要 ——
/// 清单是从网络上下来的，写盘之前必须先过这一道。
bool isPathSegment(const QString &text) {
    static const QRegularExpression pattern(QStringLiteral("^[0-9A-Za-z][0-9A-Za-z._+-]*$"));
    return !text.isEmpty() && pattern.match(text).hasMatch();
}

/// 64 位十六进制。
bool isSha256(const QString &text) {
    if (text.size() != 64) return false;
    for (const QChar c : text) {
        const ushort code = c.unicode();
        const bool hex = (code >= '0' && code <= '9') || (code >= 'a' && code <= 'f') ||
                         (code >= 'A' && code <= 'F');
        if (!hex) return false;
    }
    return true;
}

/// 清单里的键：`<加载器>-<Minecraft 版本>`。加载器那一段只收小写字母与数字。
bool isValidManifestKey(const QString &key) {
    const int dash = key.indexOf(QLatin1Char('-'));
    if (dash <= 0 || dash == key.size() - 1) return false;
    static const QRegularExpression loaderPattern(QStringLiteral("^[a-z][a-z0-9]*$"));
    return loaderPattern.match(key.left(dash)).hasMatch() && isPathSegment(key.mid(dash + 1));
}

/// 清单里的文件名要匹配 `wtfml-companion-<键>-<模组版本>.jar`，模组版本那一段也要像个路径段。
/// 键与版本号不同的那一条（比如把 1.20.1 的 jar 记在 1.21.1 名下）就在这里被挡下。
bool nameMatchesKey(const QString &key, const QString &name) {
    const QString prefix = QStringLiteral("wtfml-companion-") + key + QLatin1Char('-');
    if (!name.startsWith(prefix) || !name.endsWith(QLatin1String(".jar"))) return false;
    const QString modVersion = name.mid(prefix.size(), name.size() - prefix.size() - 4);
    return isPathSegment(modVersion);
}

/// 制品在 Maven 目录里的落点：`<根>/wtfml/<制品>/<哈希前 8 位>/<制品>-<哈希>.jar`。
QString mavenJarPath(const QString &artifact, const QString &hash) {
    return CompanionMod::mavenRoot() + QStringLiteral("/wtfml/") + artifact + QLatin1Char('/') + hash +
           QLatin1Char('/') + artifact + QLatin1Char('-') + hash + QStringLiteral(".jar");
}

/// 主类在参数表里的下标：`-cp <classpath>`（或 `-classpath`）后面那一个。JVM 参数要排在主类
/// 之前才被 JVM 当成选项。找不到 `-cp` 就退回第一个不带 `-` 的参数，再没有就放末尾。
int mainClassIndex(const QStringList &arguments) {
    for (int i = 0; i + 2 < arguments.size(); ++i) {
        if (arguments.at(i) == QLatin1String("-cp") ||
            arguments.at(i) == QLatin1String("-classpath")) {
            return i + 2;
        }
    }
    for (int i = 0; i < arguments.size(); ++i) {
        if (!arguments.at(i).startsWith(QLatin1Char('-'))) return i;
    }
    return int(arguments.size());
}

/// 给 `-Dname=值` 这一类参数接上 @p value：参数表里已有同名参数就并进最后那一条（同名参数
/// 只有最后一条生效），用 `;` 分隔；一条都没有就插在主类之前。
void appendJvmProperty(QStringList *arguments, const QString &prefix, const QString &value) {
    for (int i = arguments->size() - 1; i >= 0; --i) {
        if (!arguments->at(i).startsWith(prefix)) continue;
        QString &current = (*arguments)[i];
        if (current.size() > prefix.size()) current += QLatin1Char(';');
        current += value;
        return;
    }
    arguments->insert(mainClassIndex(*arguments), prefix + value);
}

/// 给 `--flag 值` 这一类参数接上 @p value：已有同名参数就并进最后那一条，用 `,` 分隔；
/// 一条都没有就追加在参数表末尾（游戏参数的位置）。
void appendValueFlag(QStringList *arguments, const QString &flag, const QString &value) {
    for (int i = arguments->size() - 2; i >= 0; --i) {
        if (arguments->at(i) != flag) continue;
        QString &current = (*arguments)[i + 1];
        if (!current.isEmpty()) current += QLatin1Char(',');
        current += value;
        return;
    }
    arguments->append(flag);
    arguments->append(value);
}

}  // namespace

bool CompanionMod::File::isValid() const {
    return name.endsWith(QLatin1String(".jar")) && isSha256(sha256) && size >= 1 && size <= kMaxJarBytes;
}

QString CompanionMod::jarLoader(const QString &loaderKey) {
    const QString key = loaderKey.trimmed().toLower();
    if (key == QLatin1String("fabric") || key == QLatin1String("fabric-loader")) {
        return QStringLiteral("fabric");
    }
    // Quilt 用 Fabric 的 jar（`fabric.addMods` 在 Quilt 上无效，参数名在下面分开）。
    if (key == QLatin1String("quilt") || key == QLatin1String("quilt-loader")) {
        return QStringLiteral("fabric");
    }
    if (key == QLatin1String("forge")) return QStringLiteral("forge");
    if (key == QLatin1String("neoforge")) return QStringLiteral("neoforge");
    return {};
}

QString CompanionMod::manifestKey(const QString &loaderKey, const QString &minecraftVersion) {
    const QString loader = jarLoader(loaderKey);
    const QString version = minecraftVersion.trimmed();
    if (loader.isEmpty() || !isPathSegment(version)) return {};
    return loader + QLatin1Char('-') + version;
}

QString CompanionMod::artifactName(const QString &loaderKey, const QString &minecraftVersion) {
    const QString key = manifestKey(loaderKey, minecraftVersion);
    return key.isEmpty() ? QString() : QStringLiteral("wtfml-companion-") + key;
}

CompanionMod::Manifest CompanionMod::parseManifest(const QByteArray &payload, QString *problem) {
    const auto fail = [problem](const QString &message) {
        if (problem != nullptr) *problem = message;
        return Manifest();
    };
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(payload, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return fail(QCoreApplication::translate("CompanionMod", "清单不是 JSON 对象。"));
    }
    const QJsonObject object = document.object();
    const QJsonValue protocol = object.value(QStringLiteral("protocol"));
    if (!protocol.isDouble() || protocol.toDouble() != double(kProtocol)) {
        return fail(QCoreApplication::translate("CompanionMod", "清单的 protocol 不是 %1。").arg(kProtocol));
    }
    Manifest manifest;
    manifest.protocol = kProtocol;
    manifest.version = object.value(QStringLiteral("version")).toString().trimmed();
    if (manifest.version.isEmpty()) {
        return fail(QCoreApplication::translate("CompanionMod", "清单没有版本号。"));
    }
    if (!isPathSegment(manifest.version)) {
        return fail(QCoreApplication::translate("CompanionMod", "清单的版本号不合法：%1")
                        .arg(manifest.version));
    }
    const QJsonValue files = object.value(QStringLiteral("files"));
    if (!files.isObject()) {
        return fail(QCoreApplication::translate("CompanionMod", "清单里没有 files。"));
    }
    const QJsonObject entries = files.toObject();
    if (entries.isEmpty()) {
        return fail(QCoreApplication::translate("CompanionMod", "清单的 files 是空的。"));
    }
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        const QString key = it.key();
        if (!isValidManifestKey(key)) {
            return fail(QCoreApplication::translate("CompanionMod", "清单里的键不合法：%1").arg(key));
        }
        const QJsonObject entry = it.value().toObject();
        File file;
        file.name = entry.value(QStringLiteral("name")).toString().trimmed();
        file.sha256 = entry.value(QStringLiteral("sha256")).toString().trimmed().toLower();
        const QJsonValue size = entry.value(QStringLiteral("size"));
        const double rawSize = size.toDouble(-1);
        if (!nameMatchesKey(key, file.name)) {
            return fail(QCoreApplication::translate("CompanionMod", "清单里 %1 的文件名对不上：%2")
                            .arg(key, file.name));
        }
        if (!isSha256(file.sha256)) {
            return fail(QCoreApplication::translate("CompanionMod", "清单里 %1 的 sha256 不是 64 位十六进制。")
                            .arg(key));
        }
        // JSON 数字都是双精度：带小数、越界都算不合格（一个 jar 只有几十 KB）。
        if (!size.isDouble() || rawSize != double(qint64(rawSize)) || qint64(rawSize) < 1 ||
            qint64(rawSize) > kMaxJarBytes) {
            return fail(QCoreApplication::translate("CompanionMod", "清单里 %1 的大小超出范围。").arg(key));
        }
        file.size = qint64(rawSize);
        manifest.files.insert(key, file);
    }
    return manifest;
}

QString CompanionMod::manifestUrl() {
    return releaseBase() + QStringLiteral("/latest/download/index.json");
}

QString CompanionMod::jarUrl(const QString &modVersion, const QString &fileName) {
    const QString version = modVersion.trimmed();
    if (!isPathSegment(version) || !fileName.endsWith(QLatin1String(".jar")) ||
        !isPathSegment(QString(fileName).remove(QLatin1String(".jar")))) {
        return {};
    }
    return releaseBase() + QStringLiteral("/download/v") + version + QLatin1Char('/') + fileName;
}

void CompanionMod::setReleaseBaseOverride(const QString &base) {
    // 只给验证工程用：清单与 jar 的地址要能指到一台本机假服务器，测试才不连外网。
    releaseBaseOverride() = base.trimmed();
}

QString CompanionMod::mavenRoot() {
    return AppPaths::localDataRoot() + QStringLiteral("/companion-mod");
}

QString CompanionMod::manifestPath() {
    return mavenRoot() + QStringLiteral("/index.json");
}

CompanionMod::Manifest CompanionMod::loadManifest(QString *problem) {
    QFile file(manifestPath());
    if (!file.open(QIODevice::ReadOnly)) {
        if (problem != nullptr) {
            *problem = QCoreApplication::translate("CompanionMod", "盘上没有模组清单。");
        }
        return {};
    }
    const QByteArray payload = file.readAll();
    file.close();
    return parseManifest(payload, problem);
}

bool CompanionMod::saveManifest(const QByteArray &payload, QString *problem) {
    // 先判再写：不合格的清单一个字节都不落到盘上，盘上那份旧的留着用。
    if (!parseManifest(payload, problem).isValid()) return false;
    const QString directory = mavenRoot();
    if (!QDir().mkpath(directory)) {
        if (problem != nullptr) {
            *problem = QCoreApplication::translate("CompanionMod", "无法创建模组目录：%1")
                           .arg(QDir::toNativeSeparators(directory));
        }
        return false;
    }
    QSaveFile file(manifestPath());
    if (!file.open(QIODevice::WriteOnly)) {
        if (problem != nullptr) {
            *problem = QCoreApplication::translate("CompanionMod", "无法写入模组清单：%1")
                           .arg(file.errorString());
        }
        return false;
    }
    if (file.write(payload) != payload.size() || !file.commit()) {
        if (problem != nullptr) {
            *problem = QCoreApplication::translate("CompanionMod", "写入模组清单失败：%1")
                           .arg(file.errorString());
        }
        return false;
    }
    return true;
}

bool CompanionMod::installedInMods(const QString &modsDir) {
    if (modsDir.isEmpty()) return false;
    const QDir dir(modsDir);
    if (!dir.exists()) return false;
    // `*.jar` 匹配不到禁用的那一份（盘上是 `X.jar.disabled`）—— 那正是"没启用"的意思。
    return !dir.entryList({QStringLiteral("wtfml-companion-*.jar")}, QDir::Files).isEmpty();
}

QString CompanionMod::installedJar(const QString &artifact, const File &file) {
    if (!isPathSegment(artifact) || !file.isValid()) return {};
    const QString path = mavenJarPath(artifact, file.sha256.left(8));
    QFile candidate(path);
    if (!candidate.open(QIODevice::ReadOnly)) return {};
    const QByteArray bytes = candidate.readAll();
    candidate.close();
    // 盘上那份要真的对得上：大小一致还不够，哈希也要一样（同一个哈希目录里可能躺着一份写坏的文件）。
    if (qint64(bytes.size()) != file.size) return {};
    if (QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) !=
        file.sha256) {
        return {};
    }
    return QDir::toNativeSeparators(path);
}

QString CompanionMod::latestJar(const QString &artifact) {
    if (!isPathSegment(artifact)) return {};
    const QDir root(mavenRoot() + QStringLiteral("/wtfml/") + artifact);
    if (!root.exists()) return {};
    QString best;
    qint64 bestStamped = -1;
    for (const QFileInfo &version : root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString hash = version.fileName();
        const QFileInfo jar(version.absoluteFilePath() + QLatin1Char('/') + artifact +
                            QLatin1Char('-') + hash + QStringLiteral(".jar"));
        if (!jar.isFile() || jar.size() <= 0) continue;
        const qint64 stamped = jar.lastModified().toMSecsSinceEpoch();
        if (stamped > bestStamped) {
            bestStamped = stamped;
            best = jar.absoluteFilePath();
        }
    }
    return best.isEmpty() ? QString() : QDir::toNativeSeparators(best);
}

QString CompanionMod::placeJar(const QString &artifact, const QByteArray &bytes, const QString &sha256,
                               QString *problem) {
    const auto fail = [problem](const QString &message) {
        if (problem != nullptr) *problem = message;
        return QString();
    };
    if (!isPathSegment(artifact)) {
        return fail(QCoreApplication::translate("CompanionMod", "模组的制品名不合法：%1").arg(artifact));
    }
    const QString normalized = sha256.trimmed().toLower();
    if (!isSha256(normalized)) {
        return fail(QCoreApplication::translate("CompanionMod", "模组的哈希不合法。"));
    }
    if (bytes.isEmpty()) {
        return fail(QCoreApplication::translate("CompanionMod", "模组 jar 是空的。"));
    }
    const QString hash = normalized.left(8);
    const QString targetPath = mavenJarPath(artifact, hash);
    // 已存在且大小一致就当是同一份，不重写（每次都整份重写没有意义，加载器还可能正读着它）。
    if (QFileInfo(targetPath).exists() && QFileInfo(targetPath).size() == bytes.size()) {
        return QDir::toNativeSeparators(targetPath);
    }
    const QString directory = mavenRoot() + QStringLiteral("/wtfml/") + artifact + QLatin1Char('/') + hash;
    if (!QDir().mkpath(directory)) {
        return fail(QCoreApplication::translate("CompanionMod", "无法创建模组目录：%1")
                        .arg(QDir::toNativeSeparators(directory)));
    }
    // 先写临时文件再改名：写一半失败不会留半份 jar 给加载器。
    QSaveFile file(targetPath);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(QCoreApplication::translate("CompanionMod", "无法写入模组 jar：%1").arg(file.errorString()));
    }
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        return fail(QCoreApplication::translate("CompanionMod", "写入模组 jar 失败：%1").arg(file.errorString()));
    }
    return QDir::toNativeSeparators(targetPath);
}

QStringList CompanionMod::applyArguments(const QStringList &arguments, const QString &loaderKey,
                                         const QString &jarPath) {
    if (jarPath.isEmpty()) return arguments;
    const QString key = loaderKey.trimmed().toLower();
    const QString path = QDir::toNativeSeparators(jarPath);
    QStringList out = arguments;
    if (key == QLatin1String("fabric") || key == QLatin1String("fabric-loader")) {
        appendJvmProperty(&out, QStringLiteral("-Dfabric.addMods="), path);
        return out;
    }
    if (key == QLatin1String("quilt") || key == QLatin1String("quilt-loader")) {
        appendJvmProperty(&out, QStringLiteral("-Dloader.addMods="), path);
        return out;
    }
    if (key != QLatin1String("forge") && key != QLatin1String("neoforge")) return arguments;
    // Forge 1.20.1 / NeoForge 1.21.1：`--fml.mavenRoots <根> --fml.mods wtfml:<名>:<哈希>`，后者
    // 里的版本号就是 Maven 目录里那一层（= 内容哈希前 8 位）。
    const QFileInfo jarInfo(path);
    const QString versionDir = jarInfo.absolutePath();            // <根>/wtfml/<名>/<版本>
    const QString version = QFileInfo(versionDir).fileName();
    const QString artifactDir = QFileInfo(versionDir).absolutePath();  // <根>/wtfml/<名>
    const QString artifact = QFileInfo(artifactDir).fileName();
    const QString root = QFileInfo(QFileInfo(artifactDir).absolutePath()).absolutePath();  // <根>
    appendValueFlag(&out, QStringLiteral("--fml.mavenRoots"), QDir::toNativeSeparators(root));
    appendValueFlag(&out, QStringLiteral("--fml.mods"),
                    QStringLiteral("wtfml:%1:%2").arg(artifact, version));
    return out;
}
