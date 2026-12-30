/**
 * @file CompanionModFetcher.cpp
 * @brief 游戏内提问模组的联网那一半（见 .hpp）。
 */

#include "CompanionModFetcher.hpp"

#include "net/ControlGet.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

namespace {

/// 清单的正文上限：一份清单只有几 KB，给到 256 KiB 是防着一份畸形响应把内存吃掉。
constexpr int kManifestBodyLimit = 256 * 1024;

/// 请求的样子：GitHub 的 Release 下载会跳到别的主机（`objects.githubusercontent.com`），
/// 所以要让 Qt 跟随重定向；内容可不可信不靠地址，靠清单里的大小与 SHA-256。
QNetworkRequest makeRequest(const QString &url) {
    const QUrl address(url);
    QNetworkRequest request(address);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    return request;
}

/// 网络这一层失败时给用户看的原因（中文，`problem` 会拼进「无法下载游戏内提问模组（%1）」）。
QString networkProblem(const QNetworkReply *reply) {
    if (reply->error() == QNetworkReply::NoError) return {};
    return QCoreApplication::translate("CompanionMod", "下载失败：%1").arg(reply->errorString());
}

}  // namespace

namespace CompanionMod {

Fetcher::Fetcher(QNetworkAccessManager *network, QObject *parent)
    : QObject(parent), m_network(network) {}

Fetcher::~Fetcher() {
    cancel();
}

void Fetcher::cancel() {
    discard(m_manifestJob);
    discard(m_jarJob);
}

void Fetcher::discard(QPointer<QObject> &job) {
    if (job.isNull()) return;
    delete job.data();  // `ControlGet` 的析构会把还在飞的请求 abort 掉，回调不再发生
    job = nullptr;
}

void Fetcher::fetchManifest(int timeoutMs, ManifestDone done) {
    // 清单只认最后一次：上一次还没回来的那一发作废，免得旧的一份盖掉新的。
    discard(m_manifestJob);
    m_manifestJob = RequestBudget::ControlGet::start(
        this, m_network, makeRequest(manifestUrl()), qMax(1, timeoutMs),
        [done](QNetworkReply *reply, const QString &jobError) {
            if (reply == nullptr) {
                done({}, jobError);
                return;
            }
            const QByteArray payload = reply->readAll();
            const QString problem = networkProblem(reply);
            reply->deleteLater();
            if (!problem.isEmpty()) {
                done({}, problem);
                return;
            }
            QString parseProblem;
            const Manifest manifest = parseManifest(payload, &parseProblem);
            if (!manifest.isValid()) {
                done({}, parseProblem);
                return;
            }
            QString saveProblem;
            if (!saveManifest(payload, &saveProblem)) {
                // 落盘失败不作废这一份：这一次用它，下一次再取（盘上那份旧的还在）。
                qWarning() << "companion mod: manifest not saved:" << saveProblem;
            }
            done(manifest, {});
        },
        kManifestBodyLimit);
}

void Fetcher::downloadJar(const QString &modVersion, const File &file, const QString &artifact,
                          int timeoutMs, JarDone done) {
    const auto fail = [&done](const QString &problem) { done(QString(), problem); };
    if (!file.isValid()) {
        fail(QCoreApplication::translate("CompanionMod", "清单里这一份不能用。"));
        return;
    }
    const QString url = jarUrl(modVersion, file.name);
    if (url.isEmpty()) {
        fail(QCoreApplication::translate("CompanionMod", "模组 jar 的地址不合法：%1").arg(file.name));
        return;
    }
    discard(m_jarJob);
    m_jarJob = RequestBudget::ControlGet::start(
        this, m_network, makeRequest(url), qMax(1, timeoutMs),
        [done, file, artifact](QNetworkReply *reply, const QString &jobError) {
            if (reply == nullptr) {
                done(QString(), jobError);
                return;
            }
            const QByteArray payload = reply->readAll();
            const QString problem = networkProblem(reply);
            reply->deleteLater();
            if (!problem.isEmpty()) {
                done(QString(), problem);
                return;
            }
            // 大小与哈希都要对上才落盘：地址跳到了哪台主机、发回来的是谁，都不作数。
            if (qint64(payload.size()) != file.size) {
                done(QString(), QCoreApplication::translate("CompanionMod",
                                                           "模组 jar 的大小对不上：应为 %1 字节，实际 %2 字节。")
                                    .arg(file.size)
                                    .arg(payload.size()));
                return;
            }
            const QString digest =
                QString::fromLatin1(QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex());
            if (digest != file.sha256) {
                done(QString(), QCoreApplication::translate("CompanionMod", "模组 jar 的 SHA-256 对不上。"));
                return;
            }
            QString placeProblem;
            const QString path = placeJar(artifact, payload, file.sha256, &placeProblem);
            if (path.isEmpty()) {
                done(QString(), placeProblem);
                return;
            }
            done(path, {});
        },
        int(kMaxJarBytes) + 64 * 1024);
}

}  // namespace CompanionMod
