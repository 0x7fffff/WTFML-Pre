/**
 * @file AgentAnswerSteps.cpp
 * @brief 答案切分：`###` 分步、`[[recipe:…]]` 合成表标记、`来源：…` 来源行（见 .hpp）。
 */

#include "AgentAnswerSteps.hpp"

namespace {

enum PieceKind { kText = 0, kHeading = 1, kRecipe = 2 };

struct Piece {
    int kind = kText;
    QString text;
    QString recipe;
};

/// 围栏代码块的行：``` 或 ~~~。
bool isFence(const QString &trimmed) {
    return trimmed.startsWith(QStringLiteral("```")) || trimmed.startsWith(QStringLiteral("~~~"));
}

/// 三级标题：`### 标题`（`####` 这种更深的不算一步的标题线）。光有一个 `###`、标题还没写出来的
/// 那种不算 —— 流式输出里会有一帧正好停在这里，那时它不该变成一张没有标题的卡片。
bool isHeading(const QString &trimmed) {
    if (!trimmed.startsWith(QStringLiteral("###"))) return false;
    if (trimmed.size() <= 3 || trimmed.at(3) != QLatin1Char(' ')) return false;
    return !trimmed.mid(3).trimmed().isEmpty();
}

/// 单独一行的 `[[recipe:物品ID]]`：ID 里可以带冒号（`minecraft:beacon`）。
bool parseRecipeMarker(const QString &trimmed, QString *id) {
    const QString prefix = QStringLiteral("[[recipe:");
    const QString suffix = QStringLiteral("]]");
    if (!trimmed.startsWith(prefix) || !trimmed.endsWith(suffix)) return false;
    if (trimmed.size() <= prefix.size() + suffix.size()) return false;
    const QString inner = trimmed.mid(prefix.size(), trimmed.size() - prefix.size() - suffix.size())
                              .trimmed();
    if (inner.isEmpty() || inner.contains(QStringLiteral("[["))) return false;
    *id = inner;
    return true;
}

/// 来源行的标签：中文的 `来源：` / `来源:`，英文的 `Source:` / `Sources:`（不区分大小写）。
/// 这两个中文串是**模型写出来的格式标记**，不是界面文案（不进译文）。  // i18n-ignore
bool stripSourceLabel(const QString &line, QString *rest) {
    const QString trimmed = line.trimmed();
    const QStringList labels{QStringLiteral("来源："),  // i18n-ignore
                             QStringLiteral("来源:"),  // i18n-ignore
                             QStringLiteral("source:"), QStringLiteral("sources:")};
    for (const QString &label : labels) {
        if (!trimmed.startsWith(label, Qt::CaseInsensitive)) continue;
        *rest = trimmed.mid(label.size()).trimmed();
        return true;
    }
    return false;
}

QString firstNonEmptyLine(const QString &text) {
    for (const QString &line : text.split(QLatin1Char('\n'))) {
        const QString trimmed = line.trimmed();
        if (!trimmed.isEmpty()) return trimmed;
    }
    return {};
}

}  // namespace

AgentAnswer AgentAnswerSteps::split(const QString &markdown, bool finished) {
    AgentAnswer answer;
    QList<Piece> pieces;
    bool inCode = false;
    for (QString line : markdown.split(QLatin1Char('\n'))) {
        if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        const QString trimmed = line.trimmed();
        const bool fence = isFence(trimmed);
        if (fence) inCode = !inCode;
        // 代码块里的 `###` 与 `[[recipe:…]]` 都不是标记：围栏行自己也不算。
        if (!inCode && !fence) {
            if (isHeading(trimmed)) {
                pieces.append(Piece{kHeading, trimmed.mid(3).trimmed(), {}});
                continue;
            }
            QString recipeId;
            if (parseRecipeMarker(trimmed, &recipeId)) {
                pieces.append(Piece{kRecipe, {}, recipeId});
                continue;
            }
        }
        pieces.append(Piece{kText, line, {}});
    }

    // 最后一行是 `来源：…` 才算来源：最后一个非空行不是它就没有来源行。
    int sourceIndex = -1;
    for (int i = int(pieces.size()) - 1; i >= 0; --i) {
        const Piece &piece = pieces.at(i);
        if (piece.kind != kText) break;
        if (piece.text.trimmed().isEmpty()) continue;
        QString rest;
        if (stripSourceLabel(piece.text, &rest)) {
            sourceIndex = i;
            answer.source = rest;
        }
        break;
    }

    int firstHeading = -1;
    for (int i = 0; i < pieces.size(); ++i) {
        if (pieces.at(i).kind == kHeading) {
            firstHeading = i;
            break;
        }
    }

    // 结论：第一个 `###` 之前的正文（来源行不算）。
    QStringList introLines;
    for (int i = 0; i < (firstHeading < 0 ? pieces.size() : firstHeading); ++i) {
        if (i == sourceIndex) continue;
        if (pieces.at(i).kind != kText) continue;
        introLines.append(pieces.at(i).text);
    }
    const QString intro = introLines.join(QLatin1Char('\n')).trimmed();

    if (firstHeading < 0) {
        // 没有 `###`：整段作一步；一句话答完的那种答案就落在这里。
        answer.summary = firstNonEmptyLine(intro);
        AgentAnswerStep step;
        QStringList bodyLines;
        for (int i = 0; i < pieces.size(); ++i) {
            if (i == sourceIndex) continue;
            if (pieces.at(i).kind == kRecipe) {
                step.recipeIds.append(pieces.at(i).recipe);
            } else {
                bodyLines.append(pieces.at(i).text);
            }
        }
        step.body = bodyLines.join(QLatin1Char('\n')).trimmed();
        step.complete = finished;
        if (!step.body.isEmpty() || !step.recipeIds.isEmpty()) answer.steps.append(step);
        return answer;
    }

    answer.summary = intro;
    // 第一个 `###` 之前出现的 `[[recipe:…]]` 并进第一步（放在它自己那几个之前）。
    QStringList introRecipes;
    for (int i = 0; i < firstHeading; ++i) {
        if (pieces.at(i).kind == kRecipe) introRecipes.append(pieces.at(i).recipe);
    }
    bool firstStep = true;
    int index = firstHeading;
    while (index < pieces.size()) {
        if (pieces.at(index).kind != kHeading) {
            ++index;
            continue;
        }
        AgentAnswerStep step;
        if (firstStep) {
            step.recipeIds = introRecipes;
            firstStep = false;
        }
        step.title = pieces.at(index).text;
        ++index;
        QStringList bodyLines;
        while (index < pieces.size() && pieces.at(index).kind != kHeading) {
            if (index != sourceIndex) {
                if (pieces.at(index).kind == kRecipe) {
                    step.recipeIds.append(pieces.at(index).recipe);
                } else {
                    bodyLines.append(pieces.at(index).text);
                }
            }
            ++index;
        }
        step.body = bodyLines.join(QLatin1Char('\n')).trimmed();
        answer.steps.append(step);
    }
    // 后面的 `###` 出现了、或者流结束了，前一步才算写完：第 1 步写完就能先显示。
    for (int i = 0; i < answer.steps.size(); ++i) {
        answer.steps[i].complete = finished || i + 1 < answer.steps.size();
    }
    return answer;
}
