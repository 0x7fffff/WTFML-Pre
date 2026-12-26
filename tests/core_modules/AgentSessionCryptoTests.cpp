/**
 * @file AgentSessionCryptoTests.cpp
 * @brief 整会话加密/解密、明文正文删除、失败不回退、元数据仍可列。
 */

#include "Support.hpp"

#include "agent/AgentSessionCrypto.hpp"
#include "agent/AgentSessionStore.hpp"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

void runAgentSessionCryptoTests() {
    QTemporaryDir fixture;
    AgentSessionStore store(fixture.path());
    AgentSession session;
    QString problem;
    check(store.create(&session, &problem), "会话加密：新建", problem);
    Agent::Message message;
    message.id = QStringLiteral("m1");
    message.role = Agent::Role::User;
    message.content = QStringLiteral("password=super-secret-value");
    message.createdAt = QDateTime::currentDateTimeUtc();
    session.messages.append(message);
    check(store.save(session, false, &problem), "会话加密：先写明文", problem);

    session.meta.encrypted = true;
    check(store.save(session, false, &problem), "会话加密：开启整会话加密", problem);
    const QString plain = fixture.path() + "/sessions/" + session.meta.id + ".json";
    const QString encrypted = fixture.path() + "/sessions/" + session.meta.id + ".enc";
    check(!QFileInfo::exists(plain) && QFileInfo::exists(encrypted),
          "会话加密：明文正文被删除，只剩 .enc");
    {
        QFile body(encrypted);
        check(body.open(QIODevice::ReadOnly), "会话加密：读回密文", body.fileName());
        const QByteArray bytes = body.readAll();
        check(bytes.startsWith(AgentSessionCrypto::magic()),
              "会话加密：.enc 以 WTFML-AGENT-SESSION-1 开头");
        check(!bytes.contains("super-secret-value"),
              "会话加密：密文里不含明文正文");
    }
    AgentSession loaded;
    check(store.load(session.meta.id, &loaded, &problem), "会话加密：当前用户可解密", problem);
    check(loaded.messages.size() == 1 && loaded.messages.at(0).content.contains("super-secret-value"),
          "会话加密：解密后正文一致");
    QList<AgentSessionMeta> metas;
    store.list(&metas, nullptr);
    check(!metas.isEmpty() && metas.constFirst().encrypted,
          "会话加密：元数据仍可列且标记 encrypted");

    // 改坏密文：只能报错，不能回退明文。
    {
        QFile body(encrypted);
        check(body.open(QIODevice::WriteOnly | QIODevice::Truncate), "会话加密：改坏密文",
              body.fileName());
        body.write(AgentSessionCrypto::magic() + QByteArray("broken"));
    }
    AgentSession broken;
    check(!store.load(session.meta.id, &broken, &problem), "会话加密：坏密文拒绝载入");
    check(problem.contains(QStringLiteral("无法解密")), "会话加密：错误说明无法解密", problem);

    // 改回明文：重新加密前先把会话恢复成一个可载入的临时副本（测试直接造一份新的）。
    AgentSession second;
    store.create(&second, &problem);
    second.messages.append(message);
    store.save(second, false);
    second.meta.encrypted = true;
    check(store.save(second, false, &problem), "会话加密：第二份开启加密", problem);
    second.meta.encrypted = false;
    check(store.save(second, false, &problem), "会话加密：关闭加密", problem);
    check(QFileInfo::exists(fixture.path() + "/sessions/" + second.meta.id + ".json") &&
              !QFileInfo::exists(fixture.path() + "/sessions/" + second.meta.id + ".enc"),
          "会话加密：关闭后恢复明文并删掉 .enc");

    // #500：8 MB 上限按**明文**判（save 与 load 同一口径）。加密正文在盘上多出 magic 前缀与
    // DPAPI 头，明文贴着上限的会话存得进去就得读得回来。
    {
        AgentSessionStore bigStore(fixture.path() + QStringLiteral("/big"));
        AgentSession big;
        check(bigStore.create(&big, &problem), "#500 会话加密：新建贴上限的会话", problem);
        Agent::Message filler;
        filler.id = QStringLiteral("m-big");
        filler.role = Agent::Role::User;
        filler.content = QStringLiteral("x");
        filler.createdAt = QDateTime::currentDateTimeUtc();
        big.messages = {filler};
        check(bigStore.save(big, false, &problem), "#500 会话加密：量开销的会话可保存", problem);
        // 先量出「单条消息的正文序列化开销」与 DPAPI 头开销，再把明文顶到上限以内半个开销处：
        // 明文不超过上限（存得进去），盘上密文超过上限（旧口径会拒绝载入）。
        const qint64 baseSize =
            QFileInfo(fixture.path() + QStringLiteral("/big/sessions/") + big.meta.id +
                      QStringLiteral(".json"))
                .size();
        const QByteArray probe = AgentSessionCrypto::encrypt(QByteArray(4096, 'x'));
        const int overhead = qMax(1, int(probe.size()) - 4096);
        const int limit = AgentSessionStore::maxBodyBytes();
        const int contentLength = limit - int(baseSize) + 1 - overhead / 2;
        filler.content = QString(contentLength, QLatin1Char('x'));
        big.messages = {filler};
        big.meta.encrypted = true;
        check(bigStore.save(big, false, &problem), "#500 会话加密：明文贴着上限的会话可保存", problem);
        const qint64 storedSize =
            QFileInfo(fixture.path() + QStringLiteral("/big/sessions/") + big.meta.id +
                      QStringLiteral(".enc"))
                .size();
        check(storedSize > limit, "#500 会话加密：盘上密文超过上限（旧口径会拒绝载入）",
              QString::number(storedSize));
        AgentSession back;
        check(bigStore.load(big.meta.id, &back, &problem), "#500 会话加密：贴上限的会话可载入", problem);
        check(back.messages.size() == 1 &&
                  back.messages.constFirst().content.size() == contentLength,
              "#500 会话加密：正文往返一致");
    }
}
