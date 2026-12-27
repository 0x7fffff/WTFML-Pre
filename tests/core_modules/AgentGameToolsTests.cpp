/**
 * @file AgentGameToolsTests.cpp
 * @brief 游戏内提问（#204）的三个只读工具：schema、注册、有连接与无连接、截断与失败。
 *
 * 这一节用假宿主（`AgentGameHost`）逐格验；末尾再用真的 `AgentGameHostImpl` + `GameBridge`
 * 走一遍「没有游戏连着」那条路，确认那句话真是产品代码自己说的。
 */

#include "Support.hpp"

#include "agent/AgentGameHost.hpp"
#include "agent/AgentGameToolEngine.hpp"
#include "agent/AgentTool.hpp"
#include "agent/GameBridge.hpp"
#include "controllers/AgentGameHostImpl.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace {

Agent::ToolCall gameCall(const QString &name, const QJsonObject &arguments = {}) {
    Agent::ToolCall call;
    call.id = QStringLiteral("call-") + name;
    call.name = name;
    call.arguments = arguments;
    return call;
}

class FakeGameHost final : public AgentGameHost {
public:
    bool online = true;
    QString notConnected;
    bool refuse = false;
    QStringList queried;
    QList<QJsonObject> argsSent;
    QJsonObject reply;

    bool connected(QString *problem) override {
        if (online) return true;
        if (problem != nullptr) *problem = notConnected;
        return false;
    }

    bool query(const QString &name, const QJsonObject &args, const QueryCompletion &done,
               QString *problem) override {
        if (refuse) {
            if (problem != nullptr) *problem = QStringLiteral("没问出去：连接刚断。");
            return false;
        }
        queried.append(name);
        argsSent.append(args);
        completion = done;
        return true;
    }

    /// 模拟游戏回话：`ok` 为假时 `error` 就是那句话。
    void answer(bool ok, const QJsonObject &data = {}, const QString &error = QString()) {
        const QueryCompletion callback = completion;
        completion = {};
        if (callback) callback(ok, data, error);
    }

    QueryCompletion completion;
};

QJsonArray itemArray(int count) {
    QJsonArray items;
    for (int i = 0; i < count; ++i) {
        items.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("minecraft:item%1").arg(i)},
                                 {QStringLiteral("name"), QStringLiteral("物品 %1").arg(i)}});
    }
    return items;
}

}  // namespace

void runAgentGameToolsTests() {
    section("game.* 工具：schema、注册、有连接与无连接、截断与失败");
    {
        const QList<AgentToolSpec> specs = AgentGameToolEngine::specs();
        check(specs.size() == 3, "game 工具：一共 3 个", QString::number(specs.size()));
        QStringList names;
        QStringList notReadOnly;
        QStringList notRegistered;
        for (const AgentToolSpec &spec : specs) {
            names.append(spec.name);
            if (spec.risk != AgentRisk::ReadOnly) notReadOnly.append(spec.name);
            if (AgentToolRegistry::find(spec.name).name != spec.name) notRegistered.append(spec.name);
        }
        check(names == QStringList({QStringLiteral("game.context"), QStringLiteral("game.items"),
                                    QStringLiteral("game.recipes")}),
              "game 工具：名字与顺序", names.join(QLatin1Char(',')));
        check(notReadOnly.isEmpty(), "game 工具：三个都是只读（三档权限下都不弹确认）",
              notReadOnly.join(QLatin1Char(',')));
        check(notRegistered.isEmpty(), "game 工具：都登记进了工具注册表",
              notRegistered.join(QLatin1Char(',')));
        check(AgentToolRegistry::internalName(QStringLiteral("game_items")) ==
                  QStringLiteral("game.items"),
              "game 工具：线上名 game_* 折得回内部名");
        check(AgentToolRegistry::scopeOf(QStringLiteral("game.items")) == AgentToolScope::Session &&
                  AgentToolRegistry::availableInSession(QStringLiteral("game.context"),
                                                        AgentToolAvailability{false, true}),
              "game 工具：不要求实例锁（服务端会话里也留着）");
        check(!AgentGameToolEngine::specFor(QStringLiteral("game.recipes"))
                   .schema.value(QStringLiteral("properties"))
                   .toObject()
                   .isEmpty(),
              "game 工具：game.recipes 有自己的参数表");

        AgentGameToolEngine engine;
        FakeGameHost host;
        engine.setHost(&host);
        QList<AgentToolResult> delivered;
        engine.setCompletionSink([&](const Agent::ToolCall &, const AgentToolResult &result) {
            delivered.append(result);
        });

        // ---- 无连接：一句明确的错误，告诉模型改用已有资料 ----
        host.online = false;
        const AgentToolResult offline = engine.invoke(gameCall(QStringLiteral("game.context")));
        check(offline.status == AgentToolResult::Status::Error &&
                  offline.error.kind == Agent::ErrorKind::ToolError,
              "game 工具：没有游戏连着时按工具错误回");
        check(offline.summary.contains(QStringLiteral("游戏没有连上")) &&
                  offline.summary.contains(QStringLiteral("已有资料")),
              "game 工具：没有游戏连着时告诉模型游戏没连上、改用已有资料", offline.summary);
        host.notConnected = QStringLiteral("模组还没连上来，先按资料回答。");
        const AgentToolResult offlineHost = engine.invoke(gameCall(QStringLiteral("game.items"),
                                                                   QJsonObject{{QStringLiteral("text"),
                                                                                QStringLiteral("信标")}}));
        check(offlineHost.summary == host.notConnected && host.queried.isEmpty(),
              "game 工具：宿主给的原因原样回模型（一个查询都不发）", offlineHost.summary);
        host.notConnected.clear();
        host.online = true;

        // ---- 参数校验：未知字段拒绝，值与上限照 schema ----
        const AgentToolResult badArgs = engine.invoke(
            gameCall(QStringLiteral("game.items"), QJsonObject{{QStringLiteral("text"),
                                                                QStringLiteral("信标")},
                                                               {QStringLiteral("limit"), 999}}));
        check(badArgs.status == AgentToolResult::Status::Error &&
                  badArgs.summary.contains(QStringLiteral("maximum")),
              "game 工具：limit 超上限被本地校验拒绝", badArgs.summary);
        const AgentToolResult badField = engine.invoke(
            gameCall(QStringLiteral("game.context"), QJsonObject{{QStringLiteral("nope"), 1}}));
        check(badField.status == AgentToolResult::Status::Error &&
                  badField.summary.contains(QStringLiteral("unknown field")),
              "game 工具：不认的字段被拒绝", badField.summary);

        // ---- 有连接：game.context ----
        const AgentToolResult contextPending = engine.invoke(gameCall(QStringLiteral("game.context")));
        check(contextPending.status == AgentToolResult::Status::Pending,
              "game 工具：game.context 先回 Pending（等游戏回包）");
        check(host.queried == QStringList{QStringLiteral("context")} &&
                  host.argsSent.constLast().isEmpty(),
              "game 工具：game.context 不带参数问 context", host.queried.join(QLatin1Char(',')));
        host.answer(true, QJsonObject{{QStringLiteral("minecraft"), QStringLiteral("26.2")},
                                      {QStringLiteral("dimension"),
                                       QStringLiteral("minecraft:overworld")}});
        check(delivered.size() == 1 && delivered.constLast().ok() &&
                  delivered.constLast().data.value(QStringLiteral("minecraft")).toString() ==
                      QStringLiteral("26.2"),
              "game 工具：游戏答了就把那份数据交回去",
              QString::fromUtf8(QJsonDocument(delivered.constLast().data).toJson(QJsonDocument::Compact)));
        check(!delivered.constLast().summary.isEmpty(),
              "game 工具：终态带一句摘要", delivered.constLast().summary);

        // ---- 有连接：game.items，按 limit 截断 ----
        const AgentToolResult itemsPending =
            engine.invoke(gameCall(QStringLiteral("game.items"),
                                   QJsonObject{{QStringLiteral("text"), QStringLiteral("信标")},
                                               {QStringLiteral("limit"), 2}}));
        check(itemsPending.status == AgentToolResult::Status::Pending &&
                  host.queried.constLast() == QStringLiteral("items"),
              "game 工具：game.items 问 items");
        check(host.argsSent.constLast().value(QStringLiteral("text")).toString() ==
                      QStringLiteral("信标") &&
                  host.argsSent.constLast().value(QStringLiteral("limit")).toInt() == 2,
              "game 工具：文本与条数原样进 args");
        host.answer(true, QJsonObject{{QStringLiteral("items"), itemArray(4)}});
        check(delivered.size() == 2 && delivered.constLast().ok(),
              "game 工具：物品那一发也有终态");
        const AgentToolResult &items = delivered.constLast();
        check(items.data.value(QStringLiteral("items")).toArray().size() == 2 &&
                  items.data.value(QStringLiteral("total")).toInt() == 4 &&
                  items.data.value(QStringLiteral("truncated")).toBool(),
              "game 工具：按 limit 截断并标出总条数",
              QString::fromUtf8(QJsonDocument(items.data).toJson(QJsonDocument::Compact)));

        // ---- 有连接：game.recipes，默认 mode=make，服务器没给全要说出来 ----
        const AgentToolResult recipesPending =
            engine.invoke(gameCall(QStringLiteral("game.recipes"),
                                   QJsonObject{{QStringLiteral("item"),
                                                QStringLiteral("minecraft:beacon")}}));
        check(recipesPending.status == AgentToolResult::Status::Pending &&
                  host.argsSent.constLast().value(QStringLiteral("mode")).toString() ==
                      QStringLiteral("make") &&
                  host.argsSent.constLast().value(QStringLiteral("limit")).toInt() == 10,
              "game 工具：game.recipes 默认 make 与 10 条");
        host.answer(true, QJsonObject{{QStringLiteral("recipes"), QJsonArray{QJsonObject{}}},
                                      {QStringLiteral("complete"), false}});
        const AgentToolResult &recipes = delivered.constLast();
        check(recipes.ok() && recipes.summary.contains(QStringLiteral("没把配方给全")),
              "game 工具：服务器没把配方给全时在摘要里说出来", recipes.summary);

        // ---- 游戏回了失败 / 没答上来 ----
        engine.invoke(gameCall(QStringLiteral("game.context")));
        host.answer(false, {}, QStringLiteral("这个维度没有配方"));
        const AgentToolResult failed = delivered.constLast();
        check(failed.status == AgentToolResult::Status::Error &&
                  failed.error.message == QStringLiteral("这个维度没有配方"),
              "game 工具：游戏回了失败就把原因交给模型", failed.error.message);
        engine.invoke(gameCall(QStringLiteral("game.context")));
        host.answer(false);
        check(delivered.constLast().status == AgentToolResult::Status::Error &&
                  !delivered.constLast().error.message.isEmpty(),
              "game 工具：没给原因的失败也有一句兜底的话",
              delivered.constLast().error.message);

        // ---- 问不出去 ----
        host.refuse = true;
        const AgentToolResult refused = engine.invoke(gameCall(QStringLiteral("game.context")));
        check(refused.status == AgentToolResult::Status::Error &&
                  refused.error.message == QStringLiteral("没问出去：连接刚断。"),
              "game 工具：宿主拒绝发出去时当场回错误", refused.error.message);
        host.refuse = false;

        // ---- 没有宿主、未知工具、过期审批、取消 ----
        AgentGameToolEngine bare;
        check(bare.invoke(gameCall(QStringLiteral("game.context"))).summary.contains(
                  QStringLiteral("宿主未接入")),
              "game 工具：没接宿主时报「宿主未接入」");
        check(engine.invoke(gameCall(QStringLiteral("game.bogus"))).status ==
                  AgentToolResult::Status::Error,
              "game 工具：不认的工具名回错误");
        check(engine.resolveApproval(QStringLiteral("nope"), true).status ==
                  AgentToolResult::Status::Error,
              "game 工具：这三个工具从不弹确认，过期的审批直接报失效");
        check(engine.handles(QStringLiteral("game.items")) &&
                  !engine.handles(QStringLiteral("play.launch")),
              "game 工具：分派只认自己的三个名字");
        check(engine.schemas().size() == 3, "game 工具：schemas() 发三条");
        engine.cancelPending();
    }

    // ---- 没有游戏连着：产品那条路（AgentGameHostImpl + GameBridge）说的话 ----
    {
        GameBridge bridge;
        AgentGameHostImpl host(&bridge);
        AgentGameToolEngine engine(&host);
        const AgentToolResult result = engine.invoke(gameCall(QStringLiteral("game.recipes"),
                                                               QJsonObject{{QStringLiteral("item"),
                                                                            QStringLiteral("minecraft:beacon")}}));
        check(result.status == AgentToolResult::Status::Error &&
                  result.summary.contains(QStringLiteral("没有游戏连着")) &&
                  result.summary.contains(QStringLiteral("已有资料")),
              "game 工具：产品这一侧的没有连接的话也告诉模型改用已有资料", result.summary);
        check(!host.connected(nullptr), "game 工具：桥没连上时会话说没有游戏连着");
    }
}
