/**
 * @file CompanionModFetcher.hpp
 * @brief 游戏内提问模组的联网那一半：取清单、按清单下 jar，落到 `CompanionMod` 定的位置。
 *
 * 走启动器现有的网络管理器（代理设置是进程级的，见 `net/LauncherProxyFactory`）。GitHub 的
 * Release 会跳到别的主机，所以请求用 `NoLessSafeRedirectPolicy`；内容是否可信靠清单里的
 * 大小与 SHA-256 把关 —— 校验不过的字节一个都不落盘。
 *
 * 回调只会被调一次（`cancel()` 之后一次都不调）；超时算失败，`problem` 非空。
 */

#pragma once

#include "CompanionMod.hpp"

#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>

class QNetworkAccessManager;

namespace CompanionMod {

class Fetcher final : public QObject {
public:
    /// @param network 启动器那一份网络管理器（`DownloadManager::networkAccess()`）；空的话每个
    ///        请求当场按失败收场，盘上已有的东西照常可用。
    explicit Fetcher(QNetworkAccessManager *network, QObject *parent = nullptr);
    ~Fetcher() override;

    /// 取清单：通过校验就写到 `CompanionMod::manifestPath()`，然后把那一份交出来。
    /// 上一次还没回来的清单一发作废（清单只认最后一次）。
    using ManifestDone = std::function<void(const Manifest &manifest, const QString &problem)>;
    void fetchManifest(int timeoutMs, ManifestDone done);

    /// 下载清单里的 @p file 并落到 @p artifact 的 Maven 目录：大小与 SHA-256 都对上才写。
    /// @param modVersion 清单的版本号（jar 地址里的 `v<版本>`）。
    using JarDone = std::function<void(const QString &jarPath, const QString &problem)>;
    void downloadJar(const QString &modVersion, const File &file, const QString &artifact, int timeoutMs,
                     JarDone done);

    /// 放弃还在飞的请求：它们之后一次回调都不再调。
    /// NOTE: 不许在回调里调（那时正处在一个请求自己的收尾栈上）。
    void cancel();

private:
    /// 丢掉一个还没回来的请求（它之后不会再回调）。
    void discard(QPointer<QObject> &job);

    QNetworkAccessManager *m_network = nullptr;
    QPointer<QObject> m_manifestJob;
    QPointer<QObject> m_jarJob;
};

}  // namespace CompanionMod
