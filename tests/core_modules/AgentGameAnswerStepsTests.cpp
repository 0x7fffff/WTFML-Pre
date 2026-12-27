/**
 * @file AgentGameAnswerStepsTests.cpp
 * @brief 游戏内提问（#204）的答案切分：流式半截、无标题、代码块、合成表标记、来源行。
 */

#include "Support.hpp"

#include "agent/AgentAnswerSteps.hpp"

namespace {

/// 一屏里那几步的标题，方便断言失败时看是哪一步。
QString titlesOf(const AgentAnswer &answer) {
    QStringList titles;
    for (const AgentAnswerStep &step : answer.steps) titles.append(step.title);
    return titles.join(QLatin1Char('|'));
}

}  // namespace

void runAgentGameAnswerStepsTests() {
    section("game answer steps: 流式半截、无标题、代码块、合成表、来源行");
    {
        // ---- 流式半截：后面的 `###` 出现了，前一步才算写完 ----
        const QString streaming =
            QStringLiteral("信标放在水下就能给周围加状态。\n\n"
                           "### 先做三个信标玻璃\n"
                           "挖三个玻璃，摆成一行放在水里。\n");
        const AgentAnswer partial = AgentAnswerSteps::split(streaming, /*finished=*/false);
        check(partial.summary == QStringLiteral("信标放在水下就能给周围加状态。"),
              "切分：结论是第一行", partial.summary);
        check(partial.steps.size() == 1 && partial.steps.at(0).title == QStringLiteral("先做三个信标玻璃"),
              "切分：一个 `###` 就是一步", titlesOf(partial));
        check(!partial.steps.at(0).complete, "切分：还在流式写这一步时 complete 是假");
        check(partial.steps.at(0).body == QStringLiteral("挖三个玻璃，摆成一行放在水里。"),
              "切分：一步的正文不含标题行", partial.steps.at(0).body);

        const QString twoSteps = streaming + QStringLiteral(
                                    "\n### 再摆成 T 形\n把玻璃按 T 形摆好。\n");
        const AgentAnswer halfway = AgentAnswerSteps::split(twoSteps, /*finished=*/false);
        check(halfway.steps.size() == 2 && halfway.steps.at(0).complete &&
                  !halfway.steps.at(1).complete,
              "切分：第 2 个标题一出现，第 1 步就算写完（第 1 步能先显示）",
              titlesOf(halfway));

        const AgentAnswer done = AgentAnswerSteps::split(twoSteps, /*finished=*/true);
        check(done.steps.size() == 2 && done.steps.at(1).complete,
              "切分：流结束时最后一步才 complete");

        // ---- 没有 `###`：整段作一步 ----
        const AgentAnswer single =
            AgentAnswerSteps::split(QStringLiteral("信标要放在水里才发光。\n"), /*finished=*/true);
        check(single.steps.size() == 1 && single.steps.at(0).title.isEmpty() &&
                  single.steps.at(0).complete,
              "切分：没有 `###` 时整段作一步", titlesOf(single));
        check(single.summary == QStringLiteral("信标要放在水里才发光。") &&
                  single.steps.at(0).body == QStringLiteral("信标要放在水里才发光。"),
              "切分：一句话答完时结论取第一行、正文就是整段", single.steps.at(0).body);
        const AgentAnswer unfinishedSingle =
            AgentAnswerSteps::split(QStringLiteral("信标要放在水里才发光。\n"), /*finished=*/false);
        check(!unfinishedSingle.steps.at(0).complete, "切分：整段那一步也跟着流结束才 complete");

        // ---- 代码块里的 `###` 不算标题 ----
        const QString fenced = QStringLiteral(
            "做法如下。\n\n"
            "### 一条命令\n"
            "复制这一段：\n"
            "```\n"
            "### 这不是标题\n"
            "say hi\n"
            "```\n"
            "### 第二条\n"
            "再试一次。\n");
        const AgentAnswer fencedAnswer = AgentAnswerSteps::split(fenced, /*finished=*/true);
        check(fencedAnswer.steps.size() == 2 &&
                  fencedAnswer.steps.at(0).title == QStringLiteral("一条命令") &&
                  fencedAnswer.steps.at(1).title == QStringLiteral("第二条"),
              "切分：围栏代码块里的 `###` 不算标题", titlesOf(fencedAnswer));
        check(fencedAnswer.steps.at(0).body.contains(QStringLiteral("### 这不是标题")) &&
                  fencedAnswer.steps.at(0).body.contains(QStringLiteral("say hi")),
              "切分：代码块原样留在这一段的正文里", fencedAnswer.steps.at(0).body);

        // ---- 合成表标记：单独一行，正文里去掉 ----
        const QString withRecipe = QStringLiteral(
            "做法是这样。\n\n"
            "### 摆三格玻璃\n"
            "玻璃横着摆。\n"
            "[[recipe:minecraft:beacon]]\n"
            "中间放星。\n"
            "### 最后\n"
            "看合成表。\n"
            "[[recipe:minecraft:glass]]\n"
            "[[recipe:minecraft:nether_star]]\n");
        const AgentAnswer recipeAnswer = AgentAnswerSteps::split(withRecipe, /*finished=*/true);
        check(recipeAnswer.steps.size() == 2, "切分：带合成表的两步", titlesOf(recipeAnswer));
        if (recipeAnswer.steps.size() == 2) {
            const AgentAnswerStep &first = recipeAnswer.steps.at(0);
            check(first.recipeIds == QStringList{QStringLiteral("minecraft:beacon")},
                  "切分：合成表标记进 recipeIds（ID 里的冒号保留）",
                  first.recipeIds.join(QLatin1Char(',')));
            check(!first.body.contains(QStringLiteral("[[recipe:")) &&
                      first.body.contains(QStringLiteral("中间放星。")),
                  "切分：合成表标记那一行不进正文", first.body);
            check(recipeAnswer.steps.at(1).recipeIds ==
                      QStringList({QStringLiteral("minecraft:glass"),
                                   QStringLiteral("minecraft:nether_star")}),
                  "切分：一步里的多个标记按出现顺序",
                  recipeAnswer.steps.at(1).recipeIds.join(QLatin1Char(',')));
        }
        // 第一个 `###` 之前出现的合成表标记并进第一步，不丢。
        const AgentAnswer introRecipe = AgentAnswerSteps::split(
            QStringLiteral("看合成表：\n[[recipe:minecraft:beacon]]\n\n"
                           "### 第一步\n摆玻璃。\n[[recipe:minecraft:glass]]\n"),
            /*finished=*/true);
        check(introRecipe.steps.size() == 1 &&
                  introRecipe.steps.at(0).recipeIds ==
                      QStringList({QStringLiteral("minecraft:beacon"),
                                   QStringLiteral("minecraft:glass")}),
              "切分：第一个 `###` 之前的合成表标记并进第一步",
              introRecipe.steps.isEmpty() ? QString()
                                          : introRecipe.steps.at(0).recipeIds.join(QLatin1Char(',')));

        // 代码块里的标记也不算。
        const AgentAnswer fencedRecipe = AgentAnswerSteps::split(
            QStringLiteral("看这里：\n```\n[[recipe:minecraft:beacon]]\n```\n"), /*finished=*/true);
        check(fencedRecipe.steps.size() == 1 && fencedRecipe.steps.at(0).recipeIds.isEmpty() &&
                  fencedRecipe.steps.at(0).body.contains(QStringLiteral("[[recipe:")),
              "切分：代码块里的合成表标记不算标记");

        // ---- 来源行：最后一行，正文里去掉 ----
        const QString withSource = QStringLiteral(
            "信标要放在水里。\n\n"
            "### 怎么做\n"
            "三格玻璃加一个下界之星。\n\n"
            "来源：游戏内数据（game.recipes）\n");
        const AgentAnswer sourced = AgentAnswerSteps::split(withSource, /*finished=*/true);
        check(sourced.source == QStringLiteral("游戏内数据（game.recipes）"),
              "切分：最后一行 `来源：…` 进 source", sourced.source);
        check(sourced.steps.size() == 1 &&
                  !sourced.steps.at(0).body.contains(QStringLiteral("来源：")) &&
                  sourced.steps.at(0).body == QStringLiteral("三格玻璃加一个下界之星。"),
              "切分：来源行不进正文", sourced.steps.at(0).body);
        check(sourced.summary == QStringLiteral("信标要放在水里。"), "切分：来源行不动结论",
              sourced.summary);

        const AgentAnswer english = AgentAnswerSteps::split(
            QStringLiteral("Beacons need water.\n\n### Make it\nGlass and a star.\n\nSource: the game\n"),
            /*finished=*/true);
        check(english.source == QStringLiteral("the game") && english.steps.size() == 1 &&
                  !english.steps.at(0).body.contains(QStringLiteral("Source:")),
              "切分：英文答案的 `Source: …` 同样认", english.source);

        // 最后一行不是来源行：没有 source，那一行就当正文。
        const AgentAnswer noSource = AgentAnswerSteps::split(
            QStringLiteral("信标要放在水里。\n\n### 怎么做\n来源要写全。\n"), /*finished=*/true);
        check(noSource.source.isEmpty() &&
                  noSource.steps.at(0).body.contains(QStringLiteral("来源要写全。")),
              "切分：最后一行不是来源行时不认来源", noSource.source);

        // 没有内容的输入与只有空白的输入都不炸。
        const AgentAnswer empty = AgentAnswerSteps::split(QString(), /*finished=*/true);
        const AgentAnswer blank = AgentAnswerSteps::split(QStringLiteral("  \n\n"), /*finished=*/true);
        check(empty.summary.isEmpty() && empty.steps.isEmpty() && empty.source.isEmpty() &&
                  blank.steps.isEmpty(),
              "切分：空输入回一份空答案");

        // ---- 流式里只写了一半的 `###`：还不能算标题 ----
        const AgentAnswer halfHeading =
            AgentAnswerSteps::split(QStringLiteral("信标要放在水里。\n###"), /*finished=*/false);
        check(halfHeading.steps.size() == 1 && halfHeading.steps.at(0).title.isEmpty() &&
                  !halfHeading.steps.at(0).complete,
              "切分：光有 `###` 没有标题文字时不当成一步", titlesOf(halfHeading));
    }
}
