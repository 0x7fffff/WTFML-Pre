#pragma once

#include <QDir>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QSet>
#include <QTimer>

#include <functional>
#include <utility>

class DirectoryChangeWatch final : public QObject {
public:
    DirectoryChangeWatch(QObject *parent, std::function<void()> changed)
        : QObject(parent), m_changed(std::move(changed)) {
        m_debounce.setSingleShot(true);
        m_debounce.setInterval(350);
        const auto schedule = [this] { m_debounce.start(); };
        connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, schedule);
        connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, schedule);
        connect(&m_debounce, &QTimer::timeout, this, [this] {
            syncPaths();
            m_changed();
        });
    }

    void setPaths(const QStringList &paths) {
        if (paths != m_paths) m_debounce.stop();
        m_paths = paths;
        syncPaths();
    }

private:
    void syncPaths() {
        QSet<QString> wanted;
        for (const QString &path : m_paths) {
            if (path.isEmpty()) continue;
            QFileInfo entry(QDir::cleanPath(path));
            while (!entry.exists()) {
                const QString parent = entry.absolutePath();
                if (parent.isEmpty() || parent == entry.absoluteFilePath()) break;
                entry.setFile(parent);
            }
            if (entry.exists() && !entry.isSymLink() && !entry.isJunction()) {
                wanted.insert(entry.absoluteFilePath());
            }
        }
        const QStringList watched = m_watcher.directories() + m_watcher.files();
        const QSet<QString> current(watched.cbegin(), watched.cend());
        const auto obsolete = (current - wanted).values();
        const auto missing = (wanted - current).values();
        if (!obsolete.isEmpty()) m_watcher.removePaths(obsolete);
        if (!missing.isEmpty()) m_watcher.addPaths(missing);
    }

    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    std::function<void()> m_changed;
    QStringList m_paths;
};
