/**
 * @file HudMascot.hpp
 * @brief 小方：带一双眼睛的主题色圆角小方块。HUD 对话里「模型在忙」的指示器与游戏里的小方（#204）共用这一份画法。
 *
 * 在 32 × 20 的框里按一周 2400 ms 的毫秒数画：原地轻跳一下，抬眼往右上想一想，中途眨一下眼，再回正。
 * 第 0 ms 那一帧睁眼平视、不动。换外形、换动作只改 `HudMascot.cpp`。
 */

#pragma once

#include <QPointF>
#include <QRectF>

class QPainter;

namespace HudMascot {

constexpr int kWidth = 32;
constexpr int kHeight = 20;
constexpr int kCycleMs = 2400;
constexpr qreal kRadius = 3.75;  ///< 身体的圆角
// 那一周里的几个时刻（毫秒），收尾时要用。
constexpr int kLandedMs = 760;    ///< 跳完落地、压扁回弹也做完
constexpr int kGazeUpMs = 900;    ///< 开始抬眼
constexpr int kGazeHeldMs = 1100; ///< 抬到最高
constexpr int kGazeBackMs = 1800; ///< 开始收回；到 `kGazeLevelMs` 平视
constexpr int kGazeLevelMs = 2000;
constexpr int kBlinkMs = 1350;    ///< 开始眨眼；到 `kBlinkEndMs` 睁开
constexpr int kBlinkEndMs = 1490;
constexpr bool blinking(int ms) { return ms > kBlinkMs && ms < kBlinkEndMs; }

enum class Face {
    Plain,  ///< 平视；眼神跟着 2400 ms 那一周走
    Sad,    ///< 出错：两眼外撇、往下看
    Alert,  ///< 等确认：眼睛睁大
};

/// 第 0 ms 时身体在 32 × 20 框里的位置。
QRectF bodyRect();

/// 把 32 × 20 的框以 @p at 为左上角、放大 @p scale 倍画出来（矢量放大）。
/// @p outline 是身体外圈深色细边的宽度（未放大时的像素），0 = 不画；背景不固定的地方（游戏画面）才用。
void paint(QPainter &p, const QPointF &at, qreal scale, qreal ms, Face face = Face::Plain, qreal outline = 0.0);

/// 只画地上那块影子，@p strength 是浓淡（0..1）；@p at、@p scale 同 `paint()`。
void paintShadow(QPainter &p, const QPointF &at, qreal scale, qreal strength);
/// 只画身体，撑满 @p rect：HUD 胶囊变小方的途中用。
void paintBody(QPainter &p, const QRectF &rect, qreal radius, qreal outline = 0.0);
/// 只画平视的眼睛，@p open 是睁开几成（0..1）；@p at、@p scale 同 `paint()`。
void paintEyes(QPainter &p, const QPointF &at, qreal scale, qreal open);

}  // namespace HudMascot
