/**
 * @file ItemIconsTests.cpp
 * @brief 物品图标（#204 合成表要的那一份）：离线从 jar 里读模型与贴图，画出物品栏里的样子。
 *
 * 夹具是测试里现造的四个小 jar（走 fakejar.hpp 那条 .NET 造 zip 的路，解压由产品自己那份
 * 裸 deflate 读回来，所以顺带验了 zip 读得对）：
 * - `old`：老格式（只有 `models/item`，没有 `items/`）的「游戏本体」；
 * - `items`：1.21.4 起的新格式（`items/` 定义 + `tints`）；
 * - `mod`：模组命名空间，父级跨 jar 落回本体；
 * - `notzip`：压根不是 zip 的文件，用来验「jar 打不开不影响别的」。
 *
 * 像素断言都是定值：贴图是纯色或四象限色，明暗与染色都能手算，写死期望值才有意义。
 */

#include "Support.hpp"

#include "manage/ItemIcons.hpp"

#include <QBuffer>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QHash>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>
#include <QTimer>

namespace {

QByteArray pngBytes(const QImage &image) {
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

QImage solidImage(int width, int height, QRgb color) {
    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(color);
    return image;
}

/// 四象限色：左上红、右上绿、左下蓝、右下黄。
QImage quadrantImage() {
    QImage image(16, 16, QImage::Format_ARGB32);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            const bool right = x >= 8;
            const bool bottom = y >= 8;
            const QRgb color = !bottom ? (right ? qRgb(0, 250, 0) : qRgb(250, 0, 0))
                                       : (right ? qRgb(250, 250, 0) : qRgb(0, 0, 250));
            image.setPixel(x, y, color);
        }
    }
    return image;
}

QString colorText(QRgb color) {
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(qRed(color))
        .arg(qGreen(color))
        .arg(qBlue(color))
        .arg(qAlpha(color));
}

bool isColor(QRgb color, int red, int green, int blue) {
    return qRed(color) == red && qGreen(color) == green && qBlue(color) == blue && qAlpha(color) == 255;
}

int countOpaque(const QImage &image) {
    int total = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(image.pixel(x, y)) != 0) {
                ++total;
            }
        }
    }
    return total;
}

int firstOpaqueRow(const QImage &image) {
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(image.pixel(x, y)) != 0) {
                return y;
            }
        }
    }
    return -1;
}

/// 一个「六面同色 / 六面六色」的方块模型：明暗与染色都能手算。
/// @param sharedTexture 非空时六个面都用它（染色那几条要白贴图）；空则每面一张纯色图。
QByteArray cubeModel(const QString &parent, bool tinted, const QString &sharedTexture = QString()) {
    QJsonObject faces;
    const QStringList names{QStringLiteral("down"), QStringLiteral("up"), QStringLiteral("north"),
                            QStringLiteral("south"), QStringLiteral("west"), QStringLiteral("east")};
    const QStringList keys{QStringLiteral("d"), QStringLiteral("u"), QStringLiteral("n"),
                           QStringLiteral("s"), QStringLiteral("w"), QStringLiteral("e")};
    for (int i = 0; i < names.size(); ++i) {
        QJsonObject face{{QStringLiteral("texture"), QLatin1Char('#') + keys.at(i)},
                         {QStringLiteral("uv"), QJsonArray{0, 0, 16, 16}}};
        if (tinted) {
            face.insert(QStringLiteral("tintindex"), 0);
        }
        faces.insert(names.at(i), face);
    }
    QJsonObject textures;
    for (int i = 0; i < names.size(); ++i) {
        textures.insert(keys.at(i), sharedTexture.isEmpty()
                                        ? QStringLiteral("minecraft:block/face_") + names.at(i)
                                        : sharedTexture);
    }
    const QJsonObject element{
        {QStringLiteral("from"), QJsonArray{0, 0, 0}},
        {QStringLiteral("to"), QJsonArray{16, 16, 16}},
        {QStringLiteral("faces"), faces},
    };
    QJsonObject model{{QStringLiteral("textures"), textures},
                      {QStringLiteral("elements"), QJsonArray{element}}};
    if (!parent.isEmpty()) {
        model.insert(QStringLiteral("parent"), parent);
    }
    return QJsonDocument(model).toJson(QJsonDocument::Compact);
}

/// 六张纯色贴图 + 一张白贴图（染色用）。返回「贴图条目名 → PNG 字节」。
void appendCubeTextures(QMap<QString, QByteArray> *entries) {
    const QString prefix = QStringLiteral("assets/minecraft/textures/block/face_");
    entries->insert(prefix + QStringLiteral("up.png"), pngBytes(solidImage(16, 16, qRgb(200, 0, 0))));
    entries->insert(prefix + QStringLiteral("down.png"), pngBytes(solidImage(16, 16, qRgb(200, 0, 200))));
    entries->insert(prefix + QStringLiteral("north.png"), pngBytes(solidImage(16, 16, qRgb(200, 200, 0))));
    entries->insert(prefix + QStringLiteral("south.png"), pngBytes(solidImage(16, 16, qRgb(0, 200, 0))));
    entries->insert(prefix + QStringLiteral("west.png"), pngBytes(solidImage(16, 16, qRgb(0, 0, 200))));
    entries->insert(prefix + QStringLiteral("east.png"), pngBytes(solidImage(16, 16, qRgb(0, 200, 200))));
    entries->insert(QStringLiteral("assets/minecraft/textures/block/white.png"),
                    pngBytes(solidImage(16, 16, qRgb(255, 255, 255))));
    entries->insert(QStringLiteral("assets/minecraft/textures/block/quadrants.png"),
                    pngBytes(quadrantImage()));
}

/// 「游戏本体」那三份公用模型：display、平面物品的父级链、六面方块。
void appendBaseModels(QMap<QString, QByteArray> *entries) {
    entries->insert(QStringLiteral("assets/minecraft/models/block/block.json"),
                    R"({"display":{"gui":{"rotation":[30,225,0],"translation":[0,0,0],"scale":[0.625,0.625,0.625]}}})");
    entries->insert(QStringLiteral("assets/minecraft/models/item/generated.json"),
                    R"({"parent":"builtin/generated"})");
    entries->insert(QStringLiteral("assets/minecraft/models/block/cube_six.json"),
                    cubeModel(QStringLiteral("minecraft:block/block"), false));
    entries->insert(QStringLiteral("assets/minecraft/models/item/cube_item.json"),
                    R"({"parent":"minecraft:block/cube_six"})");
    entries->insert(QStringLiteral("assets/minecraft/models/item/handheld.json"),
                    R"({"parent":"minecraft:item/generated","textures":{"layer0":"minecraft:item/tex_a"}})");
    entries->insert(QStringLiteral("assets/minecraft/models/item/flat_single.json"),
                    R"({"parent":"minecraft:item/generated","textures":{"layer0":"minecraft:item/tex_a"}})");
    // 两层：layer0 从父级 item/handheld 来，layer1 走 `#变量`，且不写命名空间（回 minecraft）。
    entries->insert(QStringLiteral("assets/minecraft/models/item/flat_multi.json"),
                    R"({"parent":"minecraft:item/handheld","textures":{"layer1":"#second","second":"item/tex_b"}})");
    entries->insert(QStringLiteral("assets/minecraft/models/item/anim.json"),
                    R"({"parent":"minecraft:item/generated","textures":{"layer0":"minecraft:item/tex_anim"}})");
    entries->insert(QStringLiteral("assets/minecraft/textures/item/tex_a.png"),
                    pngBytes(solidImage(16, 16, qRgb(255, 0, 0))));
    // layer1：只有左上 4×4 有颜色，其余全透明。
    {
        QImage layer(16, 16, QImage::Format_ARGB32);
        layer.fill(qRgba(0, 0, 0, 0));
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                layer.setPixel(x, y, qRgb(0, 255, 0));
            }
        }
        entries->insert(QStringLiteral("assets/minecraft/textures/item/tex_b.png"), pngBytes(layer));
    }
    // 动画：16 宽 32 高，上半帧蓝、下半帧绿，只该取上半帧。
    {
        QImage animation(16, 32, QImage::Format_ARGB32);
        animation.fill(qRgb(0, 0, 255));
        for (int y = 16; y < 32; ++y) {
            for (int x = 0; x < 16; ++x) {
                animation.setPixel(x, y, qRgb(0, 255, 0));
            }
        }
        entries->insert(QStringLiteral("assets/minecraft/textures/item/tex_anim.png"),
                        pngBytes(animation));
    }
}

/// 老格式的本体 jar：只有 `models/item`，加一堆「会出问题」的模型。
QMap<QString, QByteArray> oldJarEntries() {
    QMap<QString, QByteArray> entries;
    appendBaseModels(&entries);
    appendCubeTextures(&entries);
    // 半砖：from/to 不是整块，六个面都不写 uv（按坐标推）。
    entries.insert(
        QStringLiteral("assets/minecraft/models/block/slab_half.json"),
        R"({"parent":"minecraft:block/block","textures":{"all":"minecraft:block/face_up"},"elements":[
           {"from":[0,0,0],"to":[16,8,16],"faces":{
             "down":{"texture":"#all"},"up":{"texture":"#all"},
             "north":{"texture":"#all"},"south":{"texture":"#all"},
             "west":{"texture":"#all"},"east":{"texture":"#all"}}}]})");
    entries.insert(QStringLiteral("assets/minecraft/models/item/slab_item.json"),
                   R"({"parent":"minecraft:block/slab_half"})");
    // 俯视的四象限面：display 拨成 [90,0,0]、缩放 1，up 面正好铺满画布。
    const QString topDown =
        QStringLiteral(R"({"display":{"gui":{"rotation":[90,0,0],"translation":[0,0,0],"scale":[1,1,1]}},
                            "textures":{"all":"minecraft:block/quadrants"},"elements":[
                            {"from":[0,0,0],"to":[16,16,16],"faces":{"up":{"texture":"#all"%1}}}]})");
    entries.insert(QStringLiteral("assets/minecraft/models/item/quad_auto.json"),
                   topDown.arg(QString()).toUtf8());
    entries.insert(QStringLiteral("assets/minecraft/models/item/quad_uv.json"),
                   topDown.arg(QStringLiteral(R"(,"uv":[0,0,16,16])")).toUtf8());
    entries.insert(QStringLiteral("assets/minecraft/models/item/quad_flipped.json"),
                   topDown.arg(QStringLiteral(R"(,"uv":[16,16,0,0])")).toUtf8());
    // 平移的单位是十六分之一格：[8,0,0] 只挪半格（右半边还有图，左半边空了）。
    entries.insert(
        QStringLiteral("assets/minecraft/models/item/quad_shifted.json"),
        R"({"display":{"gui":{"rotation":[90,0,0],"translation":[8,0,0],"scale":[1,1,1]}},
            "textures":{"all":"minecraft:block/quadrants"},"elements":[
            {"from":[0,0,0],"to":[16,16,16],"faces":{"up":{"texture":"#all","uv":[0,0,16,16]}}}]})");
    // 草方块的老格式模型：up 面 tintindex 0，其余面不染。
    entries.insert(QStringLiteral("assets/minecraft/models/block/grass_model.json"),
                   R"({"parent":"minecraft:block/block","textures":{"all":"minecraft:block/white"},"elements":[
                      {"from":[0,0,0],"to":[16,16,16],"faces":{
                        "down":{"texture":"#all","uv":[0,0,16,16]},
                        "up":{"texture":"#all","uv":[0,0,16,16],"tintindex":0},
                        "north":{"texture":"#all","uv":[0,0,16,16]},
                        "south":{"texture":"#all","uv":[0,0,16,16]},
                        "west":{"texture":"#all","uv":[0,0,16,16]},
                        "east":{"texture":"#all","uv":[0,0,16,16]}}}]})");
    entries.insert(QStringLiteral("assets/minecraft/models/item/grass_block.json"),
                   R"({"parent":"minecraft:block/grass_model"})");
    // 坏 JSON、循环父级、builtin/entity、贴图缺了：都该只跳过自己。
    entries.insert(QStringLiteral("assets/minecraft/models/item/broken.json"),
                   QByteArrayLiteral("{ this is not json"));
    entries.insert(QStringLiteral("assets/minecraft/items/broken_def.json"),
                   QByteArrayLiteral("{ also not json"));
    entries.insert(QStringLiteral("assets/minecraft/models/item/loop_a.json"),
                   R"({"parent":"minecraft:item/loop_b","textures":{"layer0":"minecraft:item/tex_a"}})");
    entries.insert(QStringLiteral("assets/minecraft/models/item/loop_b.json"),
                   R"({"parent":"minecraft:item/loop_a"})");
    entries.insert(QStringLiteral("assets/minecraft/models/item/entity_model.json"),
                   R"({"parent":"minecraft:builtin/entity"})");
    entries.insert(QStringLiteral("assets/minecraft/models/item/no_texture.json"),
                   R"({"parent":"minecraft:item/generated","textures":{"layer0":"minecraft:item/absent"}})");
    return entries;
}

/// 1.21.4 起的 `items/` 定义：model / constant / grass / select+fallback / condition / special。
QMap<QString, QByteArray> itemsJarEntries() {
    QMap<QString, QByteArray> entries;
    appendBaseModels(&entries);
    appendCubeTextures(&entries);
    entries.insert(QStringLiteral("assets/minecraft/models/block/cube_white.json"),
                   cubeModel(QStringLiteral("minecraft:block/block"), true,
                             QStringLiteral("minecraft:block/white")));
    entries.insert(QStringLiteral("assets/minecraft/models/block/grass_model.json"),
                   R"({"parent":"minecraft:block/block","textures":{"all":"minecraft:block/white"},"elements":[
                      {"from":[0,0,0],"to":[16,16,16],"faces":{
                        "down":{"texture":"#all","uv":[0,0,16,16]},
                        "up":{"texture":"#all","uv":[0,0,16,16],"tintindex":0},
                        "north":{"texture":"#all","uv":[0,0,16,16]},
                        "south":{"texture":"#all","uv":[0,0,16,16]},
                        "west":{"texture":"#all","uv":[0,0,16,16]},
                        "east":{"texture":"#all","uv":[0,0,16,16]}}}]})");
    entries.insert(QStringLiteral("assets/minecraft/models/item/grass_block.json"),
                   R"({"parent":"minecraft:block/grass_model"})");
    entries.insert(QStringLiteral("assets/minecraft/items/modern_plain.json"),
                   R"({"model":{"type":"minecraft:model","model":"minecraft:block/cube_six"}})");
    // constant 用负数写法（带 alpha 的 32 位值），按 RGB 取低 24 位：-12012264 = 0xFF48B518。
    entries.insert(
        QStringLiteral("assets/minecraft/items/modern_tinted.json"),
        R"({"model":{"type":"minecraft:model","model":"minecraft:block/cube_white",
           "tints":[{"type":"minecraft:constant","value":-12012264}]}})");
    entries.insert(
        QStringLiteral("assets/minecraft/items/modern_grass.json"),
        R"({"model":{"type":"minecraft:model","model":"minecraft:block/cube_white",
           "tints":[{"type":"minecraft:grass"}]}})");
    entries.insert(
        QStringLiteral("assets/minecraft/items/modern_default.json"),
        R"({"model":{"type":"minecraft:model","model":"minecraft:block/cube_white",
           "tints":[{"type":"minecraft:dye","default":-16711681}]}})");
    // select 有 fallback：优先用 fallback（方块的 cube_item），不用 cases 里的平面图。
    entries.insert(
        QStringLiteral("assets/minecraft/items/modern_select.json"),
        R"({"model":{"type":"minecraft:select","property":"minecraft:test","pattern":"x",
           "cases":[{"when":["a"],"model":{"type":"minecraft:model","model":"minecraft:item/flat_single"}}],
           "fallback":{"type":"minecraft:model","model":"minecraft:item/cube_item"}}})");
    // condition 没有 fallback：按字段名顺序取第一个 minecraft:model（on_false 在 on_true 前）。
    entries.insert(
        QStringLiteral("assets/minecraft/items/modern_condition.json"),
        R"({"model":{"type":"minecraft:condition","property":"minecraft:test",
           "on_true":{"type":"minecraft:model","model":"minecraft:item/cube_item"},
           "on_false":{"type":"minecraft:model","model":"minecraft:item/flat_single"}}})");
    // 箱子/床那一类：只有 special，画不出来。
    entries.insert(
        QStringLiteral("assets/minecraft/items/modern_special.json"),
        R"({"model":{"type":"minecraft:select","property":"minecraft:test","pattern":"x",
           "cases":[{"when":["a"],"model":{"type":"minecraft:special","base":"minecraft:item/chest",
             "model":{"type":"minecraft:chest"}}}],
           "fallback":{"type":"minecraft:special","base":"minecraft:item/chest",
             "model":{"type":"minecraft:chest","texture":"minecraft:normal"}}}})");
    // 新格式里 grass_block 没有 tints：就不染（老格式那本表不参与）。
    entries.insert(
        QStringLiteral("assets/minecraft/items/grass_block.json"),
        R"({"model":{"type":"minecraft:model","model":"minecraft:block/grass_model"}})");
    // 贴图值是对象（1.21.6 起的写法：玻璃、冰这一类要 force_translucent）。
    entries.insert(
        QStringLiteral("assets/minecraft/models/block/glass_ish.json"),
        R"({"parent":"minecraft:block/block","textures":{"all":{"sprite":"minecraft:block/white",
           "force_translucent":true}},"elements":[{"from":[0,0,0],"to":[16,16,16],"faces":{
           "up":{"texture":"#all","uv":[0,0,16,16]}}}]})");
    entries.insert(
        QStringLiteral("assets/minecraft/items/modern_object_texture.json"),
        R"({"model":{"type":"minecraft:model","model":"minecraft:block/glass_ish"}})");
    return entries;
}

/// 模组命名空间：父级（block/block）落回本体 jar 里。
QMap<QString, QByteArray> modJarEntries() {
    QMap<QString, QByteArray> entries;
    entries.insert(
        QStringLiteral("assets/mymod/items/widget.json"),
        R"({"model":{"type":"minecraft:model","model":"mymod:block/widget"}})");
    entries.insert(
        QStringLiteral("assets/mymod/models/block/widget.json"),
        R"({"parent":"minecraft:block/block","textures":{"all":"mymod:block/widget_tex"},"elements":[
           {"from":[0,0,0],"to":[16,16,16],"faces":{
             "down":{"texture":"#all","uv":[0,0,16,16]},"up":{"texture":"#all","uv":[0,0,16,16]},
             "north":{"texture":"#all","uv":[0,0,16,16]},"south":{"texture":"#all","uv":[0,0,16,16]},
             "west":{"texture":"#all","uv":[0,0,16,16]},"east":{"texture":"#all","uv":[0,0,16,16]}}}]})");
    entries.insert(QStringLiteral("assets/mymod/textures/block/widget_tex.png"),
                   pngBytes(solidImage(16, 16, qRgb(10, 20, 30))));
    return entries;
}

}  // namespace

void runItemIconsTests(const QString &sandbox) {
    section("item icons: 从 jar 里离线画物品栏图标");
    QTemporaryDir work;
    check(work.isValid(), "item icons 前提：临时目录");
    if (!work.isValid()) {
        return;
    }
    const QString oldJar = work.filePath("old.jar");
    const QString itemsJar = work.filePath("items.jar");
    const QString modJar = work.filePath("mod.jar");
    const QString notZip = work.filePath("notzip.jar");
    check(makeFakeJar(oldJar, oldJarEntries()) && makeFakeJar(itemsJar, itemsJarEntries()) &&
              makeFakeJar(modJar, modJarEntries()),
          "item icons 前提：三个夹具 jar 造得出来");
    {
        QFile broken(notZip);
        check(broken.open(QIODevice::WriteOnly) && broken.write("not a zip at all") > 0,
              "item icons 前提：写一份不是 zip 的文件");
        broken.close();
    }

    // ---- 平面：单层、双层叠加、动画取首帧 ----
    {
        const auto icons = ItemIcons::render({oldJar}, {QStringLiteral("minecraft:flat_single"),
                                                        QStringLiteral("minecraft:flat_multi"),
                                                        QStringLiteral("minecraft:anim")}, 16);
        check(icons.size() == 3, "平面：三个都画出来了", QString::number(icons.size()));
        const QImage single = icons.value(QStringLiteral("minecraft:flat_single"));
        check(!single.isNull() && single.size() == QSize(16, 16) &&
                  isColor(single.pixel(0, 0), 255, 0, 0) && isColor(single.pixel(15, 15), 255, 0, 0),
              "平面单层：layer0 铺满整格", colorText(single.isNull() ? 0 : single.pixel(15, 15)));
        // layer1 只有左上 4×4 有颜色，压在 layer0 上面。
        const QImage multi = icons.value(QStringLiteral("minecraft:flat_multi"));
        check(!multi.isNull() && isColor(multi.pixel(1, 1), 0, 255, 0) &&
                  isColor(multi.pixel(12, 12), 255, 0, 0) &&
                  isColor(multi.pixel(1, 12), 255, 0, 0),
              "平面多层：父级给的 layer0 + 自己那份 #变量的 layer1 叠上去",
              colorText(multi.isNull() ? 0 : multi.pixel(1, 1)));
        const QImage anim = icons.value(QStringLiteral("minecraft:anim"));
        check(!anim.isNull() && isColor(anim.pixel(8, 8), 0, 0, 255) &&
                  isColor(anim.pixel(3, 3), 0, 0, 255),
              "动画贴图：高大于宽，只取最上面一帧（看见蓝、看不见绿）",
              colorText(anim.isNull() ? 0 : anim.pixel(8, 8)));
    }

    // ---- 方块：六面方向、明暗、透明背景 ----
    {
        const auto icons = ItemIcons::render({oldJar}, {QStringLiteral("minecraft:cube_item")}, 64);
        const QImage cube = icons.value(QStringLiteral("minecraft:cube_item"));
        check(!cube.isNull() && cube.size() == QSize(64, 64), "方块：64×64 画出来了");
        if (!cube.isNull()) {
            // 上面 1.0、南面 0.8、西面 0.6：三块区域各是各的颜色，位置按 display.gui 那个
            // 经典视角（[30,225,0] + 0.625）算好了写死。
            const QRgb top = cube.pixel(25, 15);
            const QRgb south = cube.pixel(19, 42);
            const QRgb west = cube.pixel(45, 32);
            check(isColor(top, 200, 0, 0),
                  "方块六面：上那块是 up 面（原色，明暗 1.0）", colorText(top));
            check(isColor(south, 0, 160, 0),
                  "方块六面：左下那块是 south 面（绿 × 0.8）", colorText(south));
            check(isColor(west, 0, 0, 120),
                  "方块六面：右侧那块是 west 面（蓝 × 0.6）", colorText(west));
            check(qAlpha(cube.pixel(1, 1)) == 0 && qAlpha(cube.pixel(62, 62)) == 0,
                  "方块六面：角落是透明背景（不画占位底）",
                  colorText(cube.pixel(1, 1)) + QLatin1Char(' ') + colorText(cube.pixel(62, 62)));
        }
    }

    // ---- 半砖：from/to 不是整块 ----
    {
        const auto icons = ItemIcons::render({oldJar},
                                            {QStringLiteral("minecraft:slab_item"),
                                             QStringLiteral("minecraft:cube_item")}, 64);
        const QImage slab = icons.value(QStringLiteral("minecraft:slab_item"));
        const QImage cube = icons.value(QStringLiteral("minecraft:cube_item"));
        check(!slab.isNull() && !cube.isNull() && firstOpaqueRow(slab) >= 18 &&
                  firstOpaqueRow(slab) > firstOpaqueRow(cube) + 10,
              "半砖：顶面从 y=22 起（整块是 y=4 起），几何听 from/to",
              QStringLiteral("slab=%1 cube=%2").arg(firstOpaqueRow(slab)).arg(firstOpaqueRow(cube)));
        check(countOpaque(slab) > 0 && countOpaque(slab) < countOpaque(cube) * 85 / 100,
              "半砖：不透明像素明显比整块少",
              QStringLiteral("slab=%1 cube=%2").arg(countOpaque(slab)).arg(countOpaque(cube)));
    }

    // ---- 面的 uv：自动推 vs 写明 vs 写反 ----
    {
        const auto icons = ItemIcons::render({oldJar},
                                            {QStringLiteral("minecraft:quad_auto"),
                                             QStringLiteral("minecraft:quad_uv"),
                                             QStringLiteral("minecraft:quad_flipped"),
                                             QStringLiteral("minecraft:quad_shifted")}, 64);
        const QImage automatic = icons.value(QStringLiteral("minecraft:quad_auto"));
        const QImage declared = icons.value(QStringLiteral("minecraft:quad_uv"));
        const QImage flipped = icons.value(QStringLiteral("minecraft:quad_flipped"));
        check(!automatic.isNull() && isColor(automatic.pixel(8, 8), 250, 0, 0) &&
                  isColor(automatic.pixel(56, 8), 0, 250, 0) &&
                  isColor(automatic.pixel(8, 56), 0, 0, 250) &&
                  isColor(automatic.pixel(56, 56), 250, 250, 0),
              "uv：没写 uv 时按坐标推，四象限对得上", colorText(automatic.pixel(56, 56)));
        check(!declared.isNull() && isColor(declared.pixel(8, 8), 250, 0, 0) &&
                  isColor(declared.pixel(56, 56), 250, 250, 0),
              "uv：写 [0,0,16,16] 与自动推出来的一致", colorText(declared.pixel(8, 8)));
        check(!flipped.isNull() && isColor(flipped.pixel(8, 8), 250, 250, 0) &&
                  isColor(flipped.pixel(56, 56), 250, 0, 0),
              "uv：写反（[16,16,0,0]）贴图跟着镜像", colorText(flipped.pixel(8, 8)));
        // display.gui 的 translation 单位是十六分之一格：[8,0,0] = 挪半格 = 32 像素。
        const QImage shifted = icons.value(QStringLiteral("minecraft:quad_shifted"));
        check(!shifted.isNull() && qAlpha(shifted.pixel(8, 8)) == 0 &&
                  isColor(shifted.pixel(40, 8), 250, 0, 0) &&
                  isColor(shifted.pixel(40, 56), 0, 0, 250),
              "display 平移：按十六分之一格算，[8,0,0] 正好挪半格",
              colorText(shifted.pixel(8, 8)) + QLatin1Char(' ') + colorText(shifted.pixel(40, 8)));
    }

    // ---- 新版 items 定义：constant / grass / default 三种 tints ----
    {
        const auto icons = ItemIcons::render(
            {oldJar, itemsJar},
            {QStringLiteral("minecraft:modern_plain"), QStringLiteral("minecraft:modern_tinted"),
             QStringLiteral("minecraft:modern_grass"), QStringLiteral("minecraft:modern_default")},
            64);
        check(icons.size() == 4, "items 定义：四个都画出来了", QString::number(icons.size()));
        const QImage plain = icons.value(QStringLiteral("minecraft:modern_plain"));
        check(!plain.isNull() && isColor(plain.pixel(25, 15), 200, 0, 0),
              "items 定义：minecraft:model 直接用，不染", colorText(plain.pixel(25, 15)));
        const QImage constant = icons.value(QStringLiteral("minecraft:modern_tinted"));
        // 白贴图 × 0x48B518（-12012264 的低 24 位），上面明暗 1.0 → 原色。
        check(!constant.isNull() && isColor(constant.pixel(25, 15), 0x48, 0xB5, 0x18),
              "tints：constant 用 value（负数按低 24 位取），白贴图被染成 0x48B518",
              colorText(constant.pixel(25, 15)));
        const QImage grass = icons.value(QStringLiteral("minecraft:modern_grass"));
        check(!grass.isNull() && isColor(grass.pixel(25, 15), 0x7C, 0xBD, 0x6B),
              "tints：grass 用 0x7CBD6B", colorText(grass.pixel(25, 15)));
        const QImage fallbackColor = icons.value(QStringLiteral("minecraft:modern_default"));
        // -16711681 = 0xFF00FFFF → RGB 0x00FFFF。
        check(!fallbackColor.isNull() && isColor(fallbackColor.pixel(25, 15), 0, 255, 255),
              "tints：其余类型有 default 就用 default", colorText(fallbackColor.pixel(25, 15)));
        // 贴图值是对象（`{"sprite":…}`）的写法：1.21.6 起的玻璃、冰这一类。
        const auto objectTexture =
            ItemIcons::render({oldJar, itemsJar},
                              {QStringLiteral("minecraft:modern_object_texture")}, 64);
        const QImage sprite = objectTexture.value(QStringLiteral("minecraft:modern_object_texture"));
        check(!sprite.isNull() && isColor(sprite.pixel(25, 15), 255, 255, 255),
              "贴图写成对象（{\"sprite\":…}）照样认",
              colorText(sprite.isNull() ? 0 : sprite.pixel(25, 15)));
    }

    // ---- 新版 items 定义里的 select / condition 挑模型 ----
    {
        const auto icons = ItemIcons::render(
            {oldJar, itemsJar},
            {QStringLiteral("minecraft:modern_select"), QStringLiteral("minecraft:modern_condition"),
             QStringLiteral("minecraft:cube_item"), QStringLiteral("minecraft:flat_single")}, 64);
        const QImage selected = icons.value(QStringLiteral("minecraft:modern_select"));
        const QImage condition = icons.value(QStringLiteral("minecraft:modern_condition"));
        const QImage cube = icons.value(QStringLiteral("minecraft:cube_item"));
        const QImage flat = icons.value(QStringLiteral("minecraft:flat_single"));
        check(!selected.isNull() && selected == cube,
              "select：有 fallback 就优先用 fallback（拿到方块那张）");
        check(!condition.isNull() && condition == flat,
              "condition：没有 fallback 时取第一个 minecraft:model（on_false 在 on_true 前）");
    }

    // ---- 老格式与新格式的染色分界：草方块 ----
    {
        const auto legacy = ItemIcons::render({oldJar}, {QStringLiteral("minecraft:grass_block")}, 64);
        const QImage legacyImage = legacy.value(QStringLiteral("minecraft:grass_block"));
        check(!legacyImage.isNull() && isColor(legacyImage.pixel(25, 15), 0x7C, 0xBD, 0x6B),
              "老版本：草方块 up 面按默认草色 0x7CBD6B 染", colorText(legacyImage.pixel(25, 15)));
        check(!legacyImage.isNull() && isColor(legacyImage.pixel(45, 32), 153, 153, 153),
              "老版本：没有 tintindex 的面不染（白贴图 × 西面 0.6 = 153）",
              colorText(legacyImage.pixel(45, 32)));
        const auto modern =
            ItemIcons::render({oldJar, itemsJar}, {QStringLiteral("minecraft:grass_block")}, 64);
        const QImage modernImage = modern.value(QStringLiteral("minecraft:grass_block"));
        check(!modernImage.isNull() && isColor(modernImage.pixel(25, 15), 255, 255, 255),
              "1.21.4 起：items 定义里没有 tints 就不染（老表不参与）",
              colorText(modernImage.pixel(25, 15)));
    }

    // ---- 模组命名空间：父级跨 jar 落回本体 ----
    {
        const auto icons = ItemIcons::render(
            {oldJar, modJar}, {QStringLiteral("mymod:widget"), QStringLiteral("mymod:absent")}, 64);
        const QImage widget = icons.value(QStringLiteral("mymod:widget"));
        check(!widget.isNull() && isColor(widget.pixel(25, 15), 10, 20, 30),
              "模组命名空间：mymod:widget 画出来了（贴图也在 mymod 里）",
              colorText(widget.pixel(25, 15)));
        check(!icons.contains(QStringLiteral("mymod:absent")),
              "模组命名空间：没有这个物品就不进结果");
    }

    // ---- 坏 JSON、循环父级、builtin/entity、贴图缺了、jar 打不开：各跳过自己 ----
    {
        const auto icons = ItemIcons::render(
            {notZip, oldJar, itemsJar},
            {QStringLiteral("minecraft:broken"), QStringLiteral("minecraft:broken_def"),
             QStringLiteral("minecraft:loop_a"), QStringLiteral("minecraft:entity_model"),
             QStringLiteral("minecraft:no_texture"), QStringLiteral("minecraft:modern_special"),
             QStringLiteral("minecraft:not_an_item"), QStringLiteral("minecraft:flat_single")},
            16);
        check(!icons.contains(QStringLiteral("minecraft:broken")),
              "坏 JSON 的模型：跳过这一个");
        check(!icons.contains(QStringLiteral("minecraft:broken_def")),
              "坏 JSON 的 items 定义：跳过这一个");
        check(!icons.contains(QStringLiteral("minecraft:loop_a")),
              "父级成环：不挂死，也不进结果");
        check(!icons.contains(QStringLiteral("minecraft:entity_model")),
              "builtin/entity：画不出来，不进结果");
        check(!icons.contains(QStringLiteral("minecraft:no_texture")),
              "贴图缺了：不进结果");
        check(!icons.contains(QStringLiteral("minecraft:modern_special")),
              "minecraft:special（箱子、床那一类）：不进结果");
        check(!icons.contains(QStringLiteral("minecraft:not_an_item")),
              "没有这个物品：不进结果");
        check(icons.contains(QStringLiteral("minecraft:flat_single")) &&
                  isColor(icons.value(QStringLiteral("minecraft:flat_single")).pixel(8, 8), 255, 0, 0),
              "同一批里的坏东西不影响别的物品（也说明非 zip 的 jar 只是被跳过）");
        // 坏的 jar 放在第一个时，后面的 jar 照样能用。
        const auto late = ItemIcons::render({notZip, oldJar}, {QStringLiteral("minecraft:flat_single")}, 16);
        check(late.contains(QStringLiteral("minecraft:flat_single")),
              "jar 打不开：只跳过这一份，后面的 jar 照找");
    }

    // ---- 同名物品只画一次、别名（不写命名空间）与重复传入 ----
    {
        const auto icons = ItemIcons::render({oldJar},
                                            {QStringLiteral("stone_not_there"),
                                             QStringLiteral("minecraft:flat_single"),
                                             QStringLiteral("minecraft:flat_single")}, 16);
        check(icons.size() == 1 && icons.contains(QStringLiteral("minecraft:flat_single")),
              "同一个 ID 传两遍只算一个，没画出来的不占位", QString::number(icons.size()));
        const auto shortName = ItemIcons::render({oldJar}, {QStringLiteral("flat_single")}, 16);
        check(shortName.contains(QStringLiteral("flat_single")) &&
                  shortName.value(QStringLiteral("flat_single")) ==
                      icons.value(QStringLiteral("minecraft:flat_single")),
              "不写命名空间时找的是 minecraft 命名空间（`flat_single` = `minecraft:flat_single`）");
        check(ItemIcons::render({oldJar}, {QStringLiteral("minecraft:flat_single")}, 0).isEmpty() &&
                  ItemIcons::render({}, {QStringLiteral("minecraft:flat_single")}, 16).isEmpty(),
              "size<=0 或没有 jar 时返回空表");
    }

    // ---- jarsFor：本体 jar（含继承）+ mods 里启用的 jar ----
    {
        const QString previousRoot = AppPaths::minecraftDir();
        QTemporaryDir gameDir;
        AppPaths::setMinecraftDir(gameDir.path());
        const QString parentId = QStringLiteral("mc-parent");
        const QString childId = QStringLiteral("mc-child");
        QDir().mkpath(gameDir.filePath("versions/" + parentId));
        QDir().mkpath(gameDir.filePath("versions/" + childId + "/mods"));
        writeFileAt(gameDir.filePath("versions/" + parentId + "/" + parentId + ".jar"),
                    QByteArrayLiteral("jar"));
        writeFileAt(gameDir.filePath("versions/" + childId + "/" + childId + ".json"),
                    QJsonDocument(QJsonObject{{QStringLiteral("id"), childId},
                                              {QStringLiteral("inheritsFrom"), parentId}})
                        .toJson(QJsonDocument::Compact));
        const QStringList modNames{QStringLiteral("b-mod.jar"), QStringLiteral("a-mod.jar"),
                                   QStringLiteral("disabled-mod.jar.disabled"),
                                   QStringLiteral("readme.txt")};
        for (const QString &name : modNames) {
            writeFileAt(gameDir.filePath("versions/" + childId + "/mods/" + name),
                        QByteArrayLiteral("jar"));
        }
        const QStringList childJars = ItemIcons::jarsFor(childId);
        const QStringList expected{
            QDir::cleanPath(gameDir.filePath("versions/" + parentId + "/" + parentId + ".jar")),
            QDir::cleanPath(gameDir.filePath("versions/" + childId + "/mods/a-mod.jar")),
            QDir::cleanPath(gameDir.filePath("versions/" + childId + "/mods/b-mod.jar")),
        };
        check(childJars.size() == 3, "jarsFor：本体（继承来的那份）+ 两个启用的模组 jar",
              childJars.join(QLatin1Char('|')));
        bool sameOrder = childJars.size() == expected.size();
        for (int i = 0; sameOrder && i < expected.size(); ++i) {
            sameOrder = QDir::cleanPath(childJars.at(i)) == expected.at(i);
        }
        check(sameOrder, "jarsFor：本体 jar 在前，模组按文件名排，禁用的那份不算", expected.join(QLatin1Char('|')));
        check(ItemIcons::jarsFor(QStringLiteral("no-such-instance")).isEmpty(),
              "jarsFor：没有这个实例时一条路径都不编");
        AppPaths::setMinecraftDir(previousRoot);
    }

    // ---- 后台加载：回调一次、在 context 所在线程；context 先没了不回调 ----
    {
        const QImage expected =
            ItemIcons::render({oldJar}, {QStringLiteral("minecraft:flat_single")}, 16)
                .value(QStringLiteral("minecraft:flat_single"));
        QObject context;
        bool called = false;
        bool sameThread = false;
        QHash<QString, QImage> got;
        QEventLoop loop;
        ItemIcons::load({oldJar}, {QStringLiteral("minecraft:flat_single")}, 16, &context,
                        [&](const QHash<QString, QImage> &icons) {
                            called = true;
                            got = icons;
                            sameThread = QThread::currentThread() == QCoreApplication::instance()->thread();
                            loop.quit();
                        });
        QTimer::singleShot(10'000, &loop, [&loop]() { loop.quit(); });
        if (!called) {
            loop.exec();
        }
        check(!expected.isNull(), "load：同步版先画出一张来当参照");
        check(called && sameThread && !got.value(QStringLiteral("minecraft:flat_single")).isNull() &&
                  got.value(QStringLiteral("minecraft:flat_single")) == expected,
              "load：后台线程画完，在 context 所在线程回调一次，结果与同步版一致");
        check(called, "load：回调确实发了");

        // context 先没了：不回调、也不崩。
        bool leaked = false;
        {
            QObject doomed;
            ItemIcons::load({oldJar}, {QStringLiteral("minecraft:flat_single")}, 16, &doomed,
                            [&leaked](const QHash<QString, QImage> &) { leaked = true; });
        }
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
        check(!leaked, "load：context 先没了就不回调");
    }
    Q_UNUSED(sandbox);
}
