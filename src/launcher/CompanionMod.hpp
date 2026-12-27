/**
 * @file CompanionMod.hpp
 * @brief 游戏内提问（#204）的客户端模组 jar：按实例的加载器与 Minecraft 版本挑出来、释放到本机
 *        Maven 目录，并把这一趟的参数接上命令行。
 *
 * 约定（任务书 `HUD第三期-模组可行性.md` 第 1 节与「模组可行性结论与正式版做法」）：
 * - 编好的 jar 按「加载器 + Minecraft 版本」编进程序资源 `/companion-mod`，文件名
 *   `wtfml-companion-<加载器>-<Minecraft 版本>.jar`；加载器取 `fabric` / `forge` / `neoforge`，
 *   Quilt 用 Fabric 的 jar。
 * - 能不能带只看资源里有没有这个文件名的 jar，版本要**完全相同**，不另写版本表。
 * - 参数：Fabric 加 JVM 参数 `-Dfabric.addMods=<jar>`、Quilt 加 `-Dloader.addMods=<jar>`
 *   （排在主类之前，同名参数并成一条用 `;` 分隔）；Forge 1.20.1、NeoForge 1.21.1 在末尾加
 *   游戏参数 `--fml.mavenRoots <根> --fml.mods wtfml:<名>:<哈希>`（同名参数用逗号并进去）。
 * - 路径按 authlib-injector 那条 `-javaagent:` 的现有做法：native 分隔符、整条一个参数，
 *   走进程参数的 Unicode 通道，带空格或中文都不加引号。
 *
 * 除了 `releaseJar()` 碰盘，其余都是纯函数，验证工程能直接喂参数表。
 */

#pragma once

#include <QString>
#include <QStringList>

namespace CompanionMod {

/// 实例的加载器键（`VersionManager::instanceLoaderInfo()` 给的 `fabric-loader` /
/// `quilt-loader` / `forge` / `neoforge`）对应的 jar 档位：`fabric` / `forge` / `neoforge`
/// （Quilt 用 Fabric 的 jar）；其他（含纯原版、OptiFine）回空串。
QString jarLoader(const QString &loaderKey);

/// 资源里那个 jar 的文件名 `wtfml-companion-<加载器>-<Minecraft 版本>.jar`；不支持的加载器回空串。
QString jarFileName(const QString &loaderKey, const QString &minecraftVersion);

/// 这一趟要不要带模组、带哪一个：开关打开（@p gameAskEnabled）、模型接口可用
/// （@p configurationProblem 为空）、资源里有对应文件名的 jar，三条都满足才回资源路径
/// `:/companion-mod/<文件名>`；缺一条回空串（与没有这个功能一样）。
QString chooseJar(const QString &loaderKey, const QString &minecraftVersion, bool gameAskEnabled,
                  const QString &configurationProblem);

/// 释放模组 jar 的 Maven 根：`<本地数据根>/companion-mod`。
QString mavenRoot();

/// 把 @p sourcePath（资源路径 `:/companion-mod/…`，或者盘上的文件）释放到
/// `<根>/wtfml/<文件名去掉 .jar>/<内容哈希前 8 位>/<文件名去掉 .jar>-<哈希>.jar`。
/// 已存在且大小一致就不重写。
/// @return 释放后的绝对路径（native 分隔符）；失败回空串并把原因写进 @p problem。
QString releaseJar(const QString &sourcePath, QString *problem = nullptr);

/// 把这一趟的模组接到启动参数上（纯函数）：@p arguments 是 `launchArguments()` 的结果，
/// @p jarPath 是 @ref releaseJar 给的落点（名字与版本从 Maven 目录上读）。不认识的加载器原样返回。
QStringList applyArguments(const QStringList &arguments, const QString &loaderKey,
                           const QString &jarPath);

}  // namespace CompanionMod
