/**
 * @file AgentGameToolEngine.cpp
 * @brief `game.context` / `game.items` / `game.recipes` 的参数、转发与结果换算（见 .hpp）。
 */

#include "AgentGameToolEngine.hpp"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonValue>

#include <utility>

namespace {

/// 通信约定 v1 里这两个查询的默认与上限（schema 里的 `maximum` 与这里夹的同源）。
constexpr int kDefaultItemLimit = 20;
constexpr int kMaxItemLimit = 50;
constexpr int kDefaultRecipeLimit = 10;
constexpr int kMaxRecipeLimit = 20;

QJsonObject stringField(int maxLength) {
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("maxLength"), maxLength}};
}

QJsonObject limitField(int minimum, int maximum) {
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")},
                       {QStringLiteral("minimum"), minimum},
                       {QStringLiteral("maximum"), maximum}};
}

QJsonObject objectSchema(const QStringList &required, const QJsonObject &properties) {
    QJsonObject schema{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("additionalProperties"), false}};
    if (!required.isEmpty()) {
        schema.insert(QStringLiteral("required"), QJsonArray::fromStringList(required));
    }
    return schema;
}

AgentToolSpec makeSpec(const QString &name, const QString &displayName, const QString &description,
                       const QJsonObject &schema) {
    AgentToolSpec spec;
    spec.name = name;
    spec.displayName = displayName;
    spec.description = description;
    // 三个都只读：三档权限下都自动放行，不弹确认。
    spec.risk = AgentRisk::ReadOnly;
    spec.schema = schema;
    return spec;
}

}  // namespace

AgentGameToolEngine::AgentGameToolEngine(AgentGameHost *host) : m_host(host) {}

QList<AgentToolSpec> AgentGameToolEngine::specs() {
    return {
        makeSpec(QStringLiteral("game.context"),
                 QCoreApplication::translate("AgentGameToolEngine", "查看游戏现场"),
                 QStringLiteral("读正在跑的游戏里的现场：版本、加载器、维度、手持物品、是否多人。"),  // i18n-ignore
                 objectSchema({}, {})),
        makeSpec(QStringLiteral("game.items"),
                 QCoreApplication::translate("AgentGameToolEngine", "在游戏里找物品"),
                 QStringLiteral("按名字在游戏里找物品 ID，如「信标」；回 id 与名称。"),  // i18n-ignore
                 objectSchema({QStringLiteral("text")},
                              {{QStringLiteral("text"), stringField(64)},
                               {QStringLiteral("limit"), limitField(1, kMaxItemLimit)}})),
        makeSpec(QStringLiteral("game.recipes"),
                 QCoreApplication::translate("AgentGameToolEngine", "查游戏里的配方"),
                 QStringLiteral("按物品 ID 查游戏里真实的配方：怎么做（make）或能用来做什么（use）。"),  // i18n-ignore
                 objectSchema({QStringLiteral("item")},
                              {{QStringLiteral("item"), stringField(128)},
                               {QStringLiteral("mode"),
                                QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                                            {QStringLiteral("enum"),
                                             QJsonArray::fromStringList(
                                                 {QStringLiteral("make"),
                                                  QStringLiteral("use")})}}},
                               {QStringLiteral("limit"), limitField(1, kMaxRecipeLimit)}})),
    };
}

AgentToolSpec AgentGameToolEngine::specFor(const QString &internalName) {
    for (const AgentToolSpec &item : specs()) {
        if (item.name == internalName) return item;
    }
    return {};
}

bool AgentGameToolEngine::isGameTool(const QString &internalName) {
    return !specFor(internalName).name.isEmpty();
}

QJsonArray AgentGameToolEngine::schemas() const {
    QJsonArray result;
    for (const AgentToolSpec &item : specs()) {
        result.append(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("function")},
            {QStringLiteral("function"),
             QJsonObject{{QStringLiteral("name"), AgentToolRegistry::wireName(item.name)},
                         {QStringLiteral("description"), item.description},
                         {QStringLiteral("parameters"), item.schema}}}});
    }
    return result;
}

bool AgentGameToolEngine::handles(const QString &internalName) const {
    return isGameTool(internalName);
}

void AgentGameToolEngine::cancelPending() { m_async.clear(); }

AgentToolResult AgentGameToolEngine::errorResult(Agent::ErrorKind kind,
                                                 const QString &message) const {
    AgentToolResult result;
    result.status = AgentToolResult::Status::Error;
    result.summary = message;
    result.error.kind = kind;
    result.error.message = message;
    return result;
}

AgentToolResult AgentGameToolEngine::resolveApproval(const QString &approvalId, bool approved) {
    Q_UNUSED(approvalId);
    Q_UNUSED(approved);
    // 三个只读工具从不弹确认：走到这里说明那张卡早就不是这一层的了。
    return errorResult(Agent::ErrorKind::ToolError,
                       QCoreApplication::translate("AgentGameToolEngine", "审批请求已失效。"));
}

void AgentGameToolEngine::deliver(const Agent::ToolCall &call, AgentToolResult result) {
    m_async.remove(call.id);
    if (m_sink) m_sink(call, result);
}

AgentToolResult AgentGameToolEngine::invoke(const Agent::ToolCall &call) {
    const QString internal = AgentToolRegistry::internalName(call.name);
    const AgentToolSpec spec = specFor(internal);
    if (spec.name.isEmpty()) {
        return errorResult(Agent::ErrorKind::ToolError,
                           QCoreApplication::translate("AgentGameToolEngine", "未知工具。"));
    }
    QString problem;
    if (!AgentToolRegistry::validateArguments(spec.schema, call.arguments, &problem)) {
        return errorResult(Agent::ErrorKind::ToolError, problem);
    }
    if (m_host == nullptr) {
        return errorResult(Agent::ErrorKind::ToolError,
                           QCoreApplication::translate("AgentGameToolEngine",
                                                       "游戏内提问的宿主未接入。"));
    }
    QString notConnected;
    if (!m_host->connected(&notConnected)) {
        // 没有游戏连着：明说，并告诉模型改用已有资料 —— 别在这里等一个不会来的回包。
        return errorResult(
            Agent::ErrorKind::ToolError,
            notConnected.isEmpty()
                ? QCoreApplication::translate(
                      "AgentGameToolEngine",
                      "游戏没有连上（游戏内提问只在游戏运行时可用）。改用已有资料回答，别等游戏。")
                : notConnected);
    }
    Agent::ToolCall routed = call;
    routed.name = internal;

    QString name;
    QJsonObject args;
    int limit = 0;
    if (internal == QLatin1String("game.context")) {
        name = QStringLiteral("context");
    } else if (internal == QLatin1String("game.items")) {
        name = QStringLiteral("items");
        const QString text = routed.arguments.value(QStringLiteral("text")).toString().trimmed();
        limit = routed.arguments.value(QStringLiteral("limit")).toInt(kDefaultItemLimit);
        limit = qBound(1, limit, kMaxItemLimit);
        args.insert(QStringLiteral("text"), text);
        args.insert(QStringLiteral("limit"), limit);
    } else {
        name = QStringLiteral("recipes");
        const QString item = routed.arguments.value(QStringLiteral("item")).toString().trimmed();
        const QString mode = routed.arguments.value(QStringLiteral("mode")).toString();
        limit = routed.arguments.value(QStringLiteral("limit")).toInt(kDefaultRecipeLimit);
        limit = qBound(1, limit, kMaxRecipeLimit);
        args.insert(QStringLiteral("item"), item);
        args.insert(QStringLiteral("mode"),
                    mode.isEmpty() ? QStringLiteral("make") : mode);
        args.insert(QStringLiteral("limit"), limit);
    }

    m_async.insert(routed.id, routed);
    QString startProblem;
    const bool started = m_host->query(
        name, args,
        [this, routed, internal, limit](bool ok, const QJsonObject &data, const QString &error) {
            if (!ok) {
                deliver(routed,
                        errorResult(Agent::ErrorKind::ToolError,
                                    error.isEmpty()
                                        ? QCoreApplication::translate(
                                              "AgentGameToolEngine",
                                              "游戏没有答上来。改用已有资料回答。")
                                        : error));
                return;
            }
            AgentToolResult out;
            out.status = AgentToolResult::Status::Ok;
            out.data = data;
            if (internal == QLatin1String("game.items")) {
                const QJsonArray items = data.value(QStringLiteral("items")).toArray();
                QJsonArray kept;
                for (int i = 0; i < items.size() && i < limit; ++i) kept.append(items.at(i));
                out.data.insert(QStringLiteral("items"), kept);
                out.data.insert(QStringLiteral("total"), int(items.size()));
                out.data.insert(QStringLiteral("truncated"), items.size() > kept.size());
                out.summary = QCoreApplication::translate("AgentGameToolEngine",
                                                          "游戏里找到 %1 个物品。")
                                  .arg(items.size());
            } else if (internal == QLatin1String("game.recipes")) {
                const QJsonArray recipes = data.value(QStringLiteral("recipes")).toArray();
                QJsonArray kept;
                for (int i = 0; i < recipes.size() && i < limit; ++i) kept.append(recipes.at(i));
                out.data.insert(QStringLiteral("recipes"), kept);
                out.data.insert(QStringLiteral("total"), int(recipes.size()));
                out.data.insert(QStringLiteral("truncated"), recipes.size() > kept.size());
                const bool complete = data.value(QStringLiteral("complete")).toBool(true);
                out.summary =
                    QCoreApplication::translate("AgentGameToolEngine", "游戏里找到 %1 份配方。")
                        .arg(recipes.size());
                if (!complete) {
                    out.summary += QCoreApplication::translate(
                        "AgentGameToolEngine", "服务器没把配方给全（整理包可能改了配方）。");
                }
            } else {
                out.summary =
                    QCoreApplication::translate("AgentGameToolEngine", "已读取游戏现场。");
            }
            deliver(routed, out);
        },
        &startProblem);
    if (!started) {
        m_async.remove(routed.id);
        return errorResult(Agent::ErrorKind::ToolError,
                           startProblem.isEmpty()
                               ? QCoreApplication::translate("AgentGameToolEngine",
                                                             "没问出去：游戏没有连上。")
                               : startProblem);
    }
    AgentToolResult pending;
    pending.status = AgentToolResult::Status::Pending;
    pending.summary =
        QCoreApplication::translate("AgentGameToolEngine", "正在向游戏查询…");
    return pending;
}
