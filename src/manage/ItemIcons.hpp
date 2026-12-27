/**
 * @file ItemIcons.hpp
 * @brief 离线画物品图标：从游戏 jar 与模组 jar 里读模型与贴图，画出物品在物品栏里的样子。
 *
 * 给 #204「游戏内提问」的合成表用，界面那一侧只按 ID 取图。这一层不碰界面、不联网、
 * 不缓存盘上的结果：一次调用把该读的都读完，画不出来的 ID 不进结果（不画占位图）。
 *
 * 两条路各画一种模型：
 * - 父级到 `item/generated` / `builtin/generated` 的平面物品：`layer0`、`layer1`… 依次叠上去。
 * - 带 `elements` 的方块模型：按 `from` / `to` 与六个面的贴图正交投影画出来，明暗固定
 *   （上 1.0、南北 0.8、东西 0.6、下 0.5，`shade:false` 不变暗）。
 *
 * 贴图高大于宽的是动画，只取最上面一帧；`builtin/entity` 与 `minecraft:special`（箱子、床、
 * 旗帜、盾、头颅）画不出来，直接跳过。
 *
 * 已知的画法取舍（对着真素材看得出来，不影响合成表）：`display.gui` 缺省时按
 * `[30,225,0]` 与 `0.625` 变换（方块模型的常规值），面的 `rotation` 按顺时针转贴图。
 */
#pragma once

#include <QHash>
#include <QImage>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

namespace ItemIcons {

/// 同步、线程安全、不碰界面：按顺序在这些 jar 里找，画出 size×size 的图标。
///
/// @param jarPaths 优先顺序（靠前的先命中）：游戏本体 jar 在前，模组 jar 在后。
/// @param itemIds 物品 ID，`mymod:thing` 或 `stone`（不写命名空间时是 `minecraft`）。
/// @param size 目标边长（像素），超过 512 直接返回空表。
/// @return ID → 图标。画不出来的 ID（模型缺失、贴图缺失、`builtin/entity`、JSON 坏了、
///         jar 打不开）不在结果里；一个 jar 在一次调用里只打开一次。
QHash<QString, QImage> render(const QStringList &jarPaths, const QStringList &itemIds, int size);

/// 这个实例该找哪些 jar：游戏本体 jar，加上实例 mods 目录里启用的 jar。
///
/// 游戏本体 jar 的位置走 InstanceFiles::jarPath()（含继承自别的版本的情况）；
/// 禁用的模组在盘上是 `X.jar.disabled`，不算启用。顺序：本体 jar 在最前，模组按文件名排。
QStringList jarsFor(const QString &versionId);

/// 后台线程跑 render()，在 @p context 所在线程回调一次；context 先没了就不回调。
///
/// 回调只发一次。线程取全局线程池，和 StartupAcceptance 那条验收截图同一个做法。
void load(const QStringList &jarPaths, const QStringList &itemIds, int size, QObject *context,
          std::function<void(const QHash<QString, QImage> &)> done);

}  // namespace ItemIcons
