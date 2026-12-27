/**
 * @file AgentGameAsk.hpp
 * @brief 游戏内提问（#204）：把模组报来的现场与「没看懂」那一步写成给模型看的固定英文。
 *
 * 这两段只进用户消息的 `modelContext`（不进气泡、不进系统提示），写法照
 * `AgentController::lockedInstanceSummary()` 与 `AgentRepairState::attachResumeNotice()`：
 * 固定英文、不走翻译 —— 模型看的是同一份文字，界面语言换了它也不变。
 */

#pragma once

#include <QJsonObject>
#include <QString>

class AgentGameAsk {
public:
    /// 游戏里问一句时带上的现场：版本、加载器、维度、手持物品、是否多人。
    /// 只写有的字段（没有的整条不写）；一个字段都没有就回空串。没有这项现场就回空串。
    static QString contextLine(const QJsonObject &context);

    /// 玩家点了「没看懂」的那一步：只把那一步摆给模型，让它把这一步讲细、不要再重复别的步骤。
    static QString explainLine(const QString &stepTitle, const QString &stepBody);
};
