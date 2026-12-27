/**
 * @file CompanionModTests.cpp
 * @brief 游戏内提问（#204）启动时自动带上模组：挑资源、拼启动参数、释放到 Maven 目录。
 *
 * 用自己造的假 jar（`tests/meta/companion-mod/`，资源前缀 `/companion-mod`），不等正式 jar。
 */

#include "Support.hpp"

#include "launcher/CompanionMod.hpp"
#include "util/AppPaths.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

// 资源在静态库里，要显式初始化一次（与 UserAgreement.cpp 的 Q_INIT_RESOURCE(legal) 同一个写法）。
static void initCompanionModTestResource() { Q_INIT_RESOURCE(companion_mod_test); }

void runCompanionModTests() {
    section("companion mod: 挑资源、拼参数、释放到 Maven 目录");
    initCompanionModTestResource();
    {
        // ---- 加载器键归一与文件名 ----
        check(CompanionMod::jarLoader(QStringLiteral("fabric-loader")) == QStringLiteral("fabric") &&
                  CompanionMod::jarLoader(QStringLiteral("quilt-loader")) == QStringLiteral("fabric") &&
                  CompanionMod::jarLoader(QStringLiteral("forge")) == QStringLiteral("forge") &&
                  CompanionMod::jarLoader(QStringLiteral("neoforge")) == QStringLiteral("neoforge") &&
                  CompanionMod::jarLoader(QString()).isEmpty() &&
                  CompanionMod::jarLoader(QStringLiteral("optifine")).isEmpty(),
              "companion：加载器键归一（Quilt 用 Fabric 的 jar，纯原版与 OptiFine 不带）");
        check(CompanionMod::jarFileName(QStringLiteral("fabric-loader"), QStringLiteral("26.2")) ==
                      QStringLiteral("wtfml-companion-fabric-26.2.jar") &&
                  CompanionMod::jarFileName(QStringLiteral("quilt-loader"), QStringLiteral("26.2")) ==
                      QStringLiteral("wtfml-companion-fabric-26.2.jar") &&
                  CompanionMod::jarFileName(QStringLiteral("forge"), QStringLiteral("1.20.1")) ==
                      QStringLiteral("wtfml-companion-forge-1.20.1.jar") &&
                  CompanionMod::jarFileName(QStringLiteral("neoforge"), QStringLiteral("1.21.1")) ==
                      QStringLiteral("wtfml-companion-neoforge-1.21.1.jar") &&
                  CompanionMod::jarFileName(QStringLiteral("fabric-loader"), QString()).isEmpty(),
              "companion：文件名按加载器 + Minecraft 版本拼");

        // ---- 三条判据：开关、模型接口、资源里有对应 jar ----
        const QString fabricJarName = QStringLiteral(":/companion-mod/wtfml-companion-fabric-26.2.jar");
        const QString fabric = CompanionMod::chooseJar(QStringLiteral("fabric-loader"),
                                                      QStringLiteral("26.2"), true, QString());
        const QString quilt = CompanionMod::chooseJar(QStringLiteral("quilt-loader"),
                                                     QStringLiteral("26.2"), true, QString());
        const QString neo = CompanionMod::chooseJar(QStringLiteral("neoforge"),
                                                   QStringLiteral("1.21.1"), true, QString());
        check(fabric == fabricJarName && quilt == fabric &&
                  neo == QStringLiteral(":/companion-mod/wtfml-companion-neoforge-1.21.1.jar"),
              "companion：开关开、接口可用、有对应 jar 才带（Quilt 拿 Fabric 的）", fabric);
        check(CompanionMod::chooseJar(QStringLiteral("fabric-loader"), QStringLiteral("26.2"), false,
                                      QString())
                  .isEmpty(),
              "companion：开关关着时不带");
        check(CompanionMod::chooseJar(QStringLiteral("fabric-loader"), QStringLiteral("26.2"), true,
                                      QStringLiteral("无可用的 API Key，请先在设置中配置。"))
                  .isEmpty(),
              "companion：模型接口没配好时不带");
        check(CompanionMod::chooseJar(QStringLiteral("fabric-loader"), QStringLiteral("26.2.1"), true,
                                      QString())
                  .isEmpty() &&
                  CompanionMod::chooseJar(QStringLiteral("fabric-loader"), QStringLiteral("1.21.1"),
                                          true, QString())
                      .isEmpty() &&
                  CompanionMod::chooseJar(QStringLiteral("forge"), QStringLiteral("1.20.1"), true,
                                          QString())
                      .isEmpty() &&
                  CompanionMod::chooseJar(QString(), QStringLiteral("26.2"), true, QString())
                      .isEmpty() &&
                  CompanionMod::chooseJar(QStringLiteral("optifine"), QStringLiteral("26.2"), true,
                                          QString())
                      .isEmpty(),
              "companion：版本不完全相同、没有对应 jar、纯原版、OptiFine 都不带");

        // ---- 启动参数拼接（纯函数）----
        const QStringList base{
            QStringLiteral("-Xmx2G"), QStringLiteral("-cp"),
            QStringLiteral("libs/*;client.jar"), QStringLiteral("net.minecraft.client.main.Main"),
            QStringLiteral("--username"), QStringLiteral("Steve"), QStringLiteral("--gameDir"),
            QStringLiteral("D:/game")};
        const int mainAt = int(base.indexOf(QStringLiteral("net.minecraft.client.main.Main")));
        const QString fabricJar = QDir::toNativeSeparators(
            QStringLiteral("D:/WTFML/companion-mod/wtfml/wtfml-companion-fabric-26.2/abcd1234/"
                           "wtfml-companion-fabric-26.2-abcd1234.jar"));
        const QStringList fabricArgs =
            CompanionMod::applyArguments(base, QStringLiteral("fabric-loader"), fabricJar);
        check(fabricArgs.size() == base.size() + 1 &&
                  fabricArgs.at(mainAt) == QStringLiteral("-Dfabric.addMods=") + fabricJar &&
                  fabricArgs.at(mainAt + 1) == QStringLiteral("net.minecraft.client.main.Main"),
              "companion 参数：fabric 加 -Dfabric.addMods，排在主类之前",
              fabricArgs.join(QLatin1Char('|')));

        QStringList withFabric = base;
        withFabric.insert(1, QStringLiteral("-Dfabric.addMods=D:/mods/other.jar"));
        const QStringList mergedFabric =
            CompanionMod::applyArguments(withFabric, QStringLiteral("fabric-loader"), fabricJar);
        check(mergedFabric.size() == withFabric.size() &&
                  mergedFabric.contains(QStringLiteral("-Dfabric.addMods=D:/mods/other.jar;") +
                                        fabricJar),
              "companion 参数：已有同名 -D 参数时用分号并进那一条",
              mergedFabric.join(QLatin1Char('|')));

        const QStringList quiltArgs =
            CompanionMod::applyArguments(base, QStringLiteral("quilt-loader"), fabricJar);
        check(quiltArgs.contains(QStringLiteral("-Dloader.addMods=") + fabricJar) &&
                  !quiltArgs.join(QLatin1Char('|')).contains(QStringLiteral("-Dfabric.addMods=")),
              "companion 参数：Quilt 用 -Dloader.addMods",
              quiltArgs.join(QLatin1Char('|')));

        // 路径带中文：照 authlib-injector 的 -javaagent: 现有做法，整条一个参数、native 分隔符、不加引号。
        const QString chineseRoot = QDir::toNativeSeparators(
            QStringLiteral("C:/Users/玩家/WTFML/companion-mod"));
        const QString forgeJar = QDir::toNativeSeparators(
            chineseRoot +
            QStringLiteral("/wtfml/wtfml-companion-forge-1.20.1/1a2b3c4d/"
                           "wtfml-companion-forge-1.20.1-1a2b3c4d.jar"));
        const QStringList forgeArgs =
            CompanionMod::applyArguments(base, QStringLiteral("forge"), forgeJar);
        check(forgeArgs.size() == base.size() + 4 &&
                  forgeArgs.at(forgeArgs.size() - 4) == QStringLiteral("--fml.mavenRoots") &&
                  forgeArgs.at(forgeArgs.size() - 3) == chineseRoot &&
                  forgeArgs.at(forgeArgs.size() - 2) == QStringLiteral("--fml.mods") &&
                  forgeArgs.at(forgeArgs.size() - 1) ==
                      QStringLiteral("wtfml:wtfml-companion-forge-1.20.1:1a2b3c4d"),
              "companion 参数：Forge 末尾加 --fml.mavenRoots 与 --fml.mods（中文路径原样一个参数）",
              forgeArgs.join(QLatin1Char('|')));

        const QString neoJar = QDir::toNativeSeparators(
            QStringLiteral("D:/WTFML/companion-mod/wtfml/wtfml-companion-neoforge-1.21.1/9f8e7d6c/"
                           "wtfml-companion-neoforge-1.21.1-9f8e7d6c.jar"));
        QStringList withFml = base;
        withFml << QStringLiteral("--fml.mavenRoots") << QStringLiteral("D:/other-root")
                << QStringLiteral("--fml.mods") << QStringLiteral("other:mod:1.0");
        const QStringList neoArgs =
            CompanionMod::applyArguments(withFml, QStringLiteral("neoforge"), neoJar);
        check(neoArgs.size() == withFml.size() &&
                  neoArgs.contains(QStringLiteral("D:/other-root,") +
                                   QDir::toNativeSeparators(
                                       QStringLiteral("D:/WTFML/companion-mod"))) &&
                  neoArgs.contains(QStringLiteral("other:mod:1.0,wtfml:"
                                                  "wtfml-companion-neoforge-1.21.1:9f8e7d6c")),
              "companion 参数：已有 --fml.mavenRoots / --fml.mods 时用逗号并进去",
              neoArgs.join(QLatin1Char('|')));

        check(CompanionMod::applyArguments(base, QStringLiteral("optifine"), fabricJar) == base &&
                  CompanionMod::applyArguments(base, QString(), fabricJar) == base &&
                  CompanionMod::applyArguments(base, QStringLiteral("fabric-loader"), QString()) ==
                      base,
              "companion 参数：不认识的加载器或没给 jar 时参数表原样不动");

        // ---- 释放到 Maven 目录 ----
        QTemporaryDir temp;
        check(temp.isValid(), "companion 释放：临时数据根");
        const QString previousOverride = AppPaths::localDataRootOverride();
        AppPaths::setLocalDataRootOverride(temp.path());
        check(CompanionMod::mavenRoot() == QDir::cleanPath(temp.path()) + QStringLiteral("/companion-mod"),
              "companion 释放：Maven 根在本地数据根下的 companion-mod", CompanionMod::mavenRoot());

        QFile resource(fabricJarName);
        check(resource.open(QIODevice::ReadOnly), "companion 释放：假 jar 在资源里");
        const QByteArray bytes = resource.readAll();
        resource.close();
        const QString hash = QString::fromLatin1(
                                 QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())
                                 .left(8);
        QString problem;
        const QString released = CompanionMod::releaseJar(fabricJarName, &problem);
        const QString expected = QDir::toNativeSeparators(
            QDir::cleanPath(temp.path()) + QStringLiteral("/companion-mod/wtfml/"
                                                          "wtfml-companion-fabric-26.2/") +
            hash + QStringLiteral("/wtfml-companion-fabric-26.2-") + hash + QStringLiteral(".jar"));
        check(!released.isEmpty() && released == expected,
              "companion 释放：按 Maven 目录摆（<根>/wtfml/<名>/<哈希前 8 位>/<名>-<哈希>.jar）",
              released);
        QFile written(expected);
        check(written.open(QIODevice::ReadOnly) && written.readAll() == bytes,
              "companion 释放：写出来的内容与资源一致");
        written.close();

        // 已存在且大小一致就不重写：把落点换成同样大小的别的字节，再释放一次，内容仍是那串别的字节。
        QFile tamper(expected);
        const QByteArray marker(bytes.size(), 'x');
        check(tamper.open(QIODevice::WriteOnly) && tamper.write(marker) == marker.size(),
              "companion 释放：把落点改成同样大小的别的字节");
        tamper.close();
        QString againProblem;
        const QString releasedAgain = CompanionMod::releaseJar(fabricJarName, &againProblem);
        QFile after(expected);
        check(releasedAgain == expected && after.open(QIODevice::ReadOnly) &&
                  after.readAll() == marker,
              "companion 释放：已存在且大小一致就不重写", againProblem);
        after.close();

        QString missingProblem;
        check(CompanionMod::releaseJar(QStringLiteral(":/companion-mod/not-there.jar"),
                                       &missingProblem)
                      .isEmpty() &&
                  !missingProblem.isEmpty(),
              "companion 释放：读不到 jar 时回空串与原因", missingProblem);
        AppPaths::setLocalDataRootOverride(previousOverride);
    }
}
