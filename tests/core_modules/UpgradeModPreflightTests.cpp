/**
 * @file UpgradeModPreflightTests.cpp
 * @brief 实例更新只读依赖预检的判据（#469）：指纹、哪些模组要改选、下一步怎么写。
 */
#include "Support.hpp"

#include "operations/ModDeclarations.hpp"
#include "operations/UpgradeModPreflight.hpp"
#include "util/ZipUtil.hpp"

namespace {

Presets::ModInstallRow makeRow(const QString &key, const QString &title,
                               Presets::ModInstallStatus status, bool fromDependency = false) {
    Presets::ModInstallRow row;
    row.key = key;
    row.title = title;
    row.required = true;
    row.fromDependency = fromDependency;
    row.status = status;
    return row;
}

QVariantMap makeReplacement(const QString &projectKey, const QString &oldFile, const QString &title) {
    return QVariantMap{{QStringLiteral("projectKey"), projectKey},
                       {QStringLiteral("oldFile"), oldFile},
                       {QStringLiteral("title"), title}};
}

}  // namespace

void runUpgradeModPreflightTests() {
    // ---- 指纹：同一实例 + 同一目标 + 同一模组选择 ----
    {
        const QStringList replace{QStringLiteral("a.jar"), QStringLiteral("b.jar")};
        const QStringList kept{QStringLiteral("c.jar")};
        const QString first = UpgradeModPreflight::fingerprint(
            QStringLiteral("src"), QStringLiteral("1.21.4"), QStringLiteral("fabric"),
            QStringLiteral("0.16.0"), replace, kept);
        const QString second = UpgradeModPreflight::fingerprint(
            QStringLiteral("src"), QStringLiteral("1.21.4"), QStringLiteral("fabric"),
            QStringLiteral("0.16.0"), {QStringLiteral("b.jar"), QStringLiteral("a.jar")}, kept);
        check(first.size() == 40 && first == second, "UPF1 行序不影响指纹", first);
        check(UpgradeModPreflight::fingerprint(QStringLiteral("src"), QStringLiteral("1.21.5"),
                                               QStringLiteral("fabric"), QStringLiteral("0.16.0"),
                                               replace, kept) != first,
              "UPF1 换了目标游戏版本就是另一份方案");
        check(UpgradeModPreflight::fingerprint(QStringLiteral("src"), QStringLiteral("1.21.4"),
                                               QStringLiteral("fabric"), QStringLiteral("0.16.1"),
                                               replace, kept) != first,
              "UPF1 换了加载器版本就是另一份方案");
        check(UpgradeModPreflight::fingerprint(QStringLiteral("src"), QStringLiteral("1.21.4"),
                                               QStringLiteral("fabric"), QStringLiteral("0.16.0"),
                                               {QStringLiteral("a.jar")}, kept) != first,
              "UPF1 改了一行的选择就是另一份方案");
        check(UpgradeModPreflight::fingerprint(QStringLiteral("other"), QStringLiteral("1.21.4"),
                                               QStringLiteral("fabric"), QStringLiteral("0.16.0"),
                                               replace, kept) != first,
              "UPF1 换了实例就是另一份方案");
    }

    // ---- 方案解得开：不拦 ----
    {
        Presets::ModInstallPlan plan;
        plan.ok = true;
        plan.rows.append(makeRow(QStringLiteral("modrinth:sodium"), QStringLiteral("Sodium"),
                                 Presets::ModInstallStatus::Download));
        const QVariantMap replacements{
            {QStringLiteral("sodium.jar"),
             makeReplacement(QStringLiteral("modrinth:sodium"), QStringLiteral("sodium.jar"),
                             QStringLiteral("Sodium"))}};
        const auto verdict = UpgradeModPreflight::judge(plan, {QStringLiteral("sodium.jar")}, replacements);
        check(verdict.ok && verdict.blocked.isEmpty() && verdict.problem.isEmpty(),
              "UPF2 方案解得开时不拦任何模组");
        check(UpgradeModPreflight::nextStepText(verdict.blocked).isEmpty(),
              "UPF2 没有被拦下的模组时不写下一步");
    }

    // ---- 必要前置解不开：点名到模组，下一步可执行 ----
    {
        Presets::ModInstallPlan plan;
        plan.ok = false;
        Presets::ModInstallRow parent = makeRow(QStringLiteral("modrinth:zoomify"),
                                               QStringLiteral("Zoomify"),
                                               Presets::ModInstallStatus::Unknown);
        parent.problem = QStringLiteral("必要前置「Some Library」未解决：版本列表中无匹配「1.21.4 fabric」的发行版。");
        plan.rows.append(parent);
        // 依赖展开出来的那一行不单独拦：用户改的是他选中的那一行。
        Presets::ModInstallRow child = makeRow(QStringLiteral("modrinth:lib"), QStringLiteral("Some Library"),
                                               Presets::ModInstallStatus::Missing, true);
        child.problem = QStringLiteral("版本列表中无匹配「1.21.4 fabric」的发行版。");
        plan.rows.append(child);
        const QVariantMap replacements{
            {QStringLiteral("zoomify.jar"),
             makeReplacement(QStringLiteral("modrinth:zoomify"), QStringLiteral("zoomify.jar"),
                             QStringLiteral("Zoomify"))}};
        const auto verdict = UpgradeModPreflight::judge(plan, {QStringLiteral("zoomify.jar")}, replacements);
        check(!verdict.ok && verdict.blocked.size() == 1 && verdict.problem.isEmpty(),
              "UPF3 只拦用户选中的那一行", QString::number(verdict.blocked.size()));
        const auto &blocked = verdict.blocked.first();
        check(blocked.rowKey == QStringLiteral("zoomify.jar") && !blocked.added
                  && blocked.title == QStringLiteral("Zoomify")
                  && blocked.problem.contains(QStringLiteral("Some Library")),
              "UPF3 被拦下的那一行带着文件名、名字与原因", blocked.problem);
        const QString next = UpgradeModPreflight::nextStepText(verdict.blocked);
        check(next.contains(QStringLiteral("Zoomify")) && next.contains(QStringLiteral("保留启用"))
                  && next.contains(QStringLiteral("禁用，保留文件")),
              "UPF3 下一步点名到模组并给出两种改选", next);
    }

    // ---- 新增的那一行（实例里本来没有）：只能改「不安装」 ----
    {
        Presets::ModInstallPlan plan;
        plan.ok = false;
        Presets::ModInstallRow row = makeRow(QStringLiteral("modrinth:fabric-api"),
                                             QStringLiteral("Fabric API"),
                                             Presets::ModInstallStatus::Missing);
        row.problem = QStringLiteral("平台未提供可用版本。");
        plan.rows.append(row);
        const QVariantMap replacements{
            {QStringLiteral(":fabric-api"),
             makeReplacement(QStringLiteral("modrinth:fabric-api"), QString(),
                             QStringLiteral("Fabric API"))}};
        const auto verdict = UpgradeModPreflight::judge(plan, {QStringLiteral(":fabric-api")}, replacements);
        check(verdict.blocked.size() == 1 && verdict.blocked.first().added,
              "UPF4 新增行按「不安装」那一档拦", verdict.blocked.first().rowKey);
        const QString next = UpgradeModPreflight::nextStepText(verdict.blocked);
        check(next.contains(QStringLiteral("不安装")) && !next.contains(QStringLiteral("保留启用")),
              "UPF4 新增行的下一步只给「不安装」", next);
    }

    // ---- 拦不到具体某一行的失败：仍然不放行，原因写进 problem ----
    {
        Presets::ModInstallPlan plan;
        plan.ok = false;
        plan.conflicts.append(QStringLiteral("「A」与「B」不能同时安装。"));
        plan.rows.append(makeRow(QStringLiteral("modrinth:a"), QStringLiteral("A"),
                                 Presets::ModInstallStatus::Download));
        const QVariantMap replacements{
            {QStringLiteral("a.jar"),
             makeReplacement(QStringLiteral("modrinth:a"), QStringLiteral("a.jar"),
                             QStringLiteral("A"))}};
        const auto verdict = UpgradeModPreflight::judge(plan, {QStringLiteral("a.jar")}, replacements);
        check(!verdict.ok && verdict.blocked.isEmpty() && verdict.problem.contains(QStringLiteral("不能同时安装")),
              "UPF5 计划级冲突不放行，且原因写在 problem 里", verdict.problem);
    }

    {
        ResourceCatalog::VersionEntry release;
        release.id = QStringLiteral("alpha");
        release.gameVersions = {QStringLiteral("1.21.4")};
        release.loaders = {QStringLiteral("fabric")};
        ResourceCatalog::FileEntry file;
        file.url = QStringLiteral("https://example.invalid/a.jar");
        file.filename = QStringLiteral("a.jar");
        file.sha1 = QString(40, QLatin1Char('a'));
        file.size = 100;
        release.files.append(file);
        const QString game = release.gameVersions.first();
        const QString loader = release.loaders.first();
        check(UpgradeModPreflight::matchesRelease(release, game, loader) &&
              !UpgradeModPreflight::matchesRelease(release, game, {}) &&
              !UpgradeModPreflight::matchesRelease(release, game, QStringLiteral("forge")) &&
              !UpgradeModPreflight::matchesRelease(release, QStringLiteral("1.21"), loader),
              "UPF6 批量与逐项查询使用同一个游戏版本与加载器条件");
        release.files.first().filename = QStringLiteral("../a.jar");
        check(!UpgradeModPreflight::matchesRelease(release, game, loader), "UPF6 拒绝越界文件名");
        auto info = makeReplacement(QStringLiteral("modrinth:a"), file.filename, QStringLiteral("A"));
        info.insert(QStringLiteral("versionId"), release.id);
        info.insert(QStringLiteral("fileName"), file.filename);
        info.insert(QStringLiteral("size"), file.size);
        info.insert(QStringLiteral("sha1"), file.sha1);
        const auto fingerprint = [&]() {
            return UpgradeModPreflight::fingerprint(QStringLiteral("src"), game, loader, {}, {file.filename},
                                                    {}, {{file.filename, info}});
        };
        const QString first = fingerprint();
        info.insert(QStringLiteral("versionId"), QStringLiteral("beta"));
        const QString second = fingerprint();
        info.insert(QStringLiteral("sha1"), QString(40, QLatin1Char('b')));
        check(first != second && second != fingerprint(), "UPF6 更换发行版或同名文件内容时不复用旧预检");
        Presets::ModInstallPlan plan;
        plan.ok = true;
        auto row = makeRow(QStringLiteral("modrinth:a"), QStringLiteral("A"), Presets::ModInstallStatus::Download);
        row.file = file;
        row.version.id = release.id;
        plan.rows.append(row);
        const auto verdict = [&]() {
            return UpgradeModPreflight::judge(plan, {file.filename}, {{file.filename, info}});
        };
        check(!verdict().ok, "UPF6 拒绝与预览不符的下载");
        info.insert(QStringLiteral("sha1"), file.sha1);
        info.insert(QStringLiteral("versionId"), release.id);
        check(verdict().ok, "UPF6 放行与预览一致的下载");
        plan.rows.clear();
        check(!verdict().ok, "UPF6 计划漏掉已选项目时不放行");
    }
    {
        ModDeclarations::Declaration declaration;
        const QByteArray quilt = R"({"quilt_loader":{"depends":[{"id":"minecraft","versions":"1.21"},
            {"id":"lib","versions":">=1"},{"id":"optional","optional":true}],
            "breaks":["blocked"],"provides":["alias"],"jars":["nested.jar"]}})";
        check(ModDeclarations::parseEntry(QStringLiteral("quilt.mod.json"), quilt, &declaration) &&
              declaration.game.toString() == QStringLiteral("1.21") &&
              declaration.requiredDependencies.size() == 1 &&
              declaration.breaksById.contains(QStringLiteral("blocked")) &&
              declaration.providedIds.contains(QStringLiteral("alias")) &&
              declaration.nestedJarEntries.contains(QStringLiteral("nested.jar")),
              "UPF7 Quilt 读取 quilt_loader 下的声明并忽略可选前置");
        const QByteArray forge = R"toml([[dependencies.test]]
modId="server_lib"
mandatory=true
versionRange="[1,)"
side="SERVER"
[[dependencies.test]]
modId="common_lib"
mandatory=true
versionRange="[1,)"
side="BOTH"
)toml";
        ModDeclarations::parseEntry(QStringLiteral("META-INF/mods.toml"), forge, &declaration,
                                    nullptr, nullptr, ModDeclarations::RuntimeSide::Client);
        check(declaration.requiredDependencies.size() == 1 &&
              declaration.requiredDependencies.first().id == QStringLiteral("common_lib"),
              "UPF7 Forge 的服务端专用依赖不拦客户端");
    }
    {
        QTemporaryDir root;
        QString issue;
        const QString loader = QStringLiteral("fabric");
        const QString source = root.filePath(QStringLiteral("fabric.mod.json"));
        const QString main = root.filePath(QStringLiteral("mods/main.jar"));
        const QString lib = root.filePath(QStringLiteral("mods/lib.jar"));
        const auto jar = [&](const QString &path, const QByteArray &json) {
            writeFileAt(source, json);
            return ZipUtil::createZip(path, {{QStringLiteral("fabric.mod.json"), source}}, &issue);
        };
        const auto valid = [&]() { return UpgradeModPreflight::validateCandidate(root.path(), loader, &issue); };
        const QString disabled = lib + QStringLiteral(".disabled");
        const bool made = root.isValid() &&
            jar(main, R"({"id":"main","version":"1","depends":{"alias":">=2"},"breaks":{"bad":"*"}})") &&
            jar(disabled, R"({"id":"lib","version":"2","provides":["alias"]})");
        check(made, "UPF8 在临时副本写入本地声明", issue);
        if (!made) return;
        check(!valid() && issue.contains(QStringLiteral("alias")), "UPF8 禁用文件不满足前置", issue);
        check(QFile::rename(disabled, lib) && valid(), "UPF8 已启用的别名可满足前置", issue);
        check(jar(root.filePath(QStringLiteral("mods/bad.jar")), R"({"id":"bad","version":"3"})") &&
              !valid() && issue.contains(QStringLiteral("bad")), "UPF8 识别明确的 breaks", issue);
        check(QFile::copy(main, root.filePath(QStringLiteral("mods/duplicate.jar"))) &&
              !valid() && issue.contains(QStringLiteral("duplicate.jar")) && issue.contains(QStringLiteral("main.jar")),
              "UPF8 两个已启用顶层文件重复时提供两份文件名", issue);
    }
}
