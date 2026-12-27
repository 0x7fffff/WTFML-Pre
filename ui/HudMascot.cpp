/**
 * @file HudMascot.cpp
 * @brief 小方的画法。几何、关键帧与缓动见 .tongxi/209/hud-fix-shots/r3-A/mascot/README.md。
 */

#include "HudMascot.hpp"

#include "Theme.hpp"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace HudMascot {
namespace {

constexpr qreal kPi = 3.14159265358979323846;
constexpr qreal kSide = 15.0;
constexpr qreal kFloor = 17.8;       // 身体底边
constexpr qreal kTopFace = 4.2;      // 亮一点的顶面有多高
constexpr qreal kEyeHeight = 3.2;
constexpr qreal kEyeShut = 0.6;
constexpr qreal kEyeLine = 9.2;      // 眼睛中线离身体顶边

void paintEye(QPainter &p, qreal x, qreal y, qreal w, qreal h, qreal tilt = 0.0) {
    if (tilt == 0.0) {
        p.drawRoundedRect(QRectF(x - w / 2, y - h / 2, w, h), w / 2, w / 2);
        return;
    }
    p.save();
    p.translate(x, y);
    p.rotate(tilt);
    p.drawRoundedRect(QRectF(-w / 2, -h / 2, w, h), w / 2, w / 2);
    p.restore();
}

/// 深色主题黑 α .35，浅色主题用正文色 α .16。
void drawShadow(QPainter &p, qreal strength, qreal size) {
    QColor shadow = Theme::isDark() ? QColor(0, 0, 0) : Theme::tokens().text;
    shadow.setAlphaF((Theme::isDark() ? 0.35 : 0.16) * strength);
    p.setBrush(shadow);
    const qreal rx = 6.5 * size;
    p.drawEllipse(QRectF(16 - rx, 18.9 - 1.1, 2 * rx, 2.2));
}

}  // namespace

QRectF bodyRect() { return {kWidth / 2.0 - kSide / 2, kFloor - kSide, kSide, kSide}; }

void paintBody(QPainter &p, const QRectF &rect, qreal radius, qreal outline) {
    const QColor accent = Theme::accentShade(Theme::AccentShade::Pure);
    QColor accentHi(accent.red() + (255 - accent.red()) * 3 / 10, accent.green() + (255 - accent.green()) * 3 / 10,
                    accent.blue() + (255 - accent.blue()) * 3 / 10);
    accentHi.setAlpha(accent.alpha());
    if (outline > 0) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(14, 16, 26, 200));
        p.drawRoundedRect(rect.adjusted(-outline, -outline, outline, outline), radius + outline, radius + outline);
    }
    // 整块亮色，顶边往下一段起盖主色，形成一条亮一点的顶面
    QPainterPath body;
    body.addRoundedRect(rect, radius, radius);
    QPainterPath lower;
    lower.addRect(QRectF(rect.left() - 8, rect.top() + rect.height() * kTopFace / kSide, rect.width() + 16, rect.height() + 2));
    p.fillPath(body, accentHi);
    p.fillPath(body.intersected(lower), accent);
}

void paintShadow(QPainter &p, const QPointF &at, qreal scale, qreal strength) {
    p.save();
    p.translate(at);
    p.scale(scale, scale);
    p.setPen(Qt::NoPen);
    drawShadow(p, strength, 1.0);
    p.restore();
}

void paintEyes(QPainter &p, const QPointF &at, qreal scale, qreal open) {
    p.save();
    p.translate(at);
    p.scale(scale, scale);
    p.setPen(Qt::NoPen);
    p.setBrush(Theme::tokens().onPrimary);
    for (const qreal x : {16 - 3.0, 16 + 3.0})
        paintEye(p, x, kFloor - kSide + kEyeLine, 2.0, kEyeShut + (kEyeHeight - kEyeShut) * open);
    p.restore();
}

void paint(QPainter &p, const QPointF &at, qreal scale, qreal ms, Face face, qreal outline) {
    const auto seg = [](qreal t, qreal a, qreal b) { return std::clamp((t - a) / (b - a), 0.0, 1.0); };
    const auto sine = [](qreal x) { return 0.5 - 0.5 * std::cos(kPi * x); };  // InOutSine
    const qreal t = ms;
    // 跳：120–620 起跳落下，高 2.5 px；其余时间压扁回弹（保体积）
    const qreal hop = std::sin(kPi * seg(t, 120, 620)) * 2.5;
    qreal sy = 1.0;
    if (t < 120) {
        sy = 1 - 0.10 * std::sin(kPi * seg(t, 0, 120));
    } else if (t >= 620 && t < kLandedMs) {
        sy = 1 - 0.10 * std::sin(kPi * seg(t, 620, kLandedMs));
    } else if (t >= kLandedMs) {
        sy = 1 + 0.02 * std::sin(2 * kPi * seg(t, kLandedMs, kCycleMs));  // 极轻的呼吸
    }
    const qreal sx = 1 + (1 - sy) * 0.8;
    // 眼神：900–1100 往右上看，停到 1800，1800–2000 回正；眨眼：1350–1490
    const qreal gaze = sine(seg(t, kGazeUpMs, kGazeHeldMs)) - sine(seg(t, kGazeBackMs, kGazeLevelMs));
    const qreal eyeH = kEyeHeight + (kEyeShut - kEyeHeight) * std::sin(kPi * seg(t, kBlinkMs, kBlinkEndMs));

    p.save();
    p.translate(at);
    p.scale(scale, scale);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    // 影子：跳高时变小变淡
    const qreal k = hop / 2.5;
    drawShadow(p, 1 - 0.5 * k, 1 - 0.3 * k);
    const qreal w = kSide * sx, h = kSide * sy, y0 = kFloor - hop - h;
    paintBody(p, QRectF(16 - w / 2, y0, w, h), kRadius, outline);
    // 眼睛：两只圆角竖条
    p.setBrush(Theme::tokens().onPrimary);
    for (const int side : {-1, 1}) {
        const qreal x = 16 + side * 3.0 + 1.2 * gaze, y = y0 + kEyeLine * sy - 1.0 * gaze;
        if (face == Face::Sad) paintEye(p, x + side * 0.4, y + 1.0, 1.9, 3.6, side * -32.0);
        else if (face == Face::Alert) paintEye(p, x + side * 0.2, y - 0.4, 3.2, 4.8);
        else paintEye(p, x, y, 2.0, eyeH);
    }
    p.restore();
}

}  // namespace HudMascot
