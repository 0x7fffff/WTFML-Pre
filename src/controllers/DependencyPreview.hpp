/**
 * @file DependencyPreview.hpp
 * @brief 更新差异和前置报告共用的只读明细。名称查询不改安装清单或锁版判据。
 */
#pragma once

#include "download/ModDependencies.hpp"
#include "download/ResourceStore.hpp"
#include <QCoreApplication>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QUuid>
#include <QVBoxLayout>
#include <functional>
#include <utility>

class DependencyPreview final : public QWidget {
    using Source = ResourceCatalog::Source;
    using Version = ResourceCatalog::VersionEntry;
    struct Request {
        Source source;
        QStringList projects;
        QString version;
    };
public:
    explicit DependencyPreview(ResourceStore *store, const QString &objectName)
        : m_store(store) {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        status = new QLabel(this);
        status->setObjectName(QStringLiteral("modDependencyStatus"));
        status->setWordWrap(true);
        status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        status->setTextFormat(Qt::PlainText);
        auto statusFont = status->font();
        statusFont.setBold(true);
        status->setFont(statusFont);
        status->setTextInteractionFlags(Qt::TextSelectableByMouse);
        status->hide();
        layout->addWidget(status);
        text = new QPlainTextEdit(this);
        text->setObjectName(objectName);
        text->setReadOnly(true);
        text->setLineWrapMode(QPlainTextEdit::WidgetWidth);
        text->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        text->setMinimumHeight(120);
        layout->addWidget(text, 1);
        m_lookup = new QPushButton(QCoreApplication::translate("DependencyPreview", "联网查询缺少的名称"), this);
        m_lookup->setObjectName(QStringLiteral("modDependencyLookupNames"));
        m_lookup->setAutoDefault(false);
        m_lookup->hide();
        layout->addWidget(m_lookup, 0, Qt::AlignLeft);
        if (!store) return;
        connect(m_lookup, &QPushButton::clicked, this, [this] {
            m_lookup->setEnabled(false);
            m_lookup->setText(QCoreApplication::translate("DependencyPreview", "正在查询名称…"));
            pump();
        });
        connect(store, &ResourceStore::projectsFinished, this,
                [this](const QString &key, const QList<ResourceCatalog::Hit> &hits, const QString &error) {
            if (!m_active.contains(key) || !m_active.value(key).version.isEmpty()) return;
            const auto request = m_active.take(key);
            if (error.isEmpty()) {
                for (const auto &hit : hits)
                    if (hit.source == request.source && request.projects.contains(hit.projectId))
                        names[hit.source].remember(hit.projectId, {}, hit.title);
            }
            pump();
        });
        const auto receive = [this](const QString &key, const QString &project, const Version &version,
                                    const QString &error) {
            if (!m_active.contains(key) || m_active.value(key).version.isEmpty()) return;
            const auto request = m_active.take(key);
            if (error.isEmpty() && version.id == request.version && request.projects.contains(project))
                names[request.source].remember(project, version);
            pump();
        };
        connect(store, &ResourceStore::modrinthVersionFinished, this, receive);
        connect(store, &ResourceStore::curseForgeVersionFinished, this, receive);
    }

    ~DependencyPreview() override { cancelLookups(); }

    void cancelLookups() {
        m_refresh = {};
        m_queue.clear();
        if (!m_store) return;
        const auto keys = m_active.keys();
        m_active.clear();
        for (const auto &key : keys) m_store->cancelVersions(key);
    }

    void observe(Source source, const ResourceCatalog::Dependency &dep) {
        if (dep.projectId.isEmpty()) return;
        auto &pins = m_needed[source][dep.projectId];
        if (!dep.versionId.isEmpty()) pins.insert(dep.versionId);
    }

    void observe(Source source, const Version &version) {
        for (const auto &dep : version.dependencies) observe(source, dep);
    }

    // 指定的版本和当前计划使用的版本都可能只带编号，两个都要能补名。
    void observeInstalled(Source source, const QString &project, const Version &version) {
        if (!project.isEmpty() && !version.id.isEmpty() && m_needed.value(source).contains(project))
            m_needed[source][project].insert(version.id);
    }

    // 优先取本次会话已看过的项目和版本。不同平台的同号项目、同一项目的不同发行版不能混用。
    void prepare(const QHash<QString, ResourceCatalog::Hit> &hits,
                 const QHash<QString, QList<Version>> &versions, std::function<void()> refresh) {
        for (auto it = versions.cbegin(); it != versions.cend(); ++it) {
            const auto parts = it.key().split(QLatin1Char('|'));
            Source source;
            if (parts.size() != 5 || parts.first() != QStringLiteral("versions") ||
                !ResourceCatalog::sourceFromKey(parts.at(1), &source)) continue;
            const auto &id = parts.at(2);
            const auto pins = m_needed.value(source).value(id);
            if (pins.isEmpty()) continue;
            for (const auto &entry : it.value())
                if (pins.contains(entry.id)) names[source].remember(id, entry);
        }
        int releases = 0;
        for (const auto source : ResourceCatalog::allSources()) {
            const auto projects = m_needed.value(source);
            auto &labels = names[source];
            QStringList ids;
            for (auto it = projects.cbegin(); it != projects.cend(); ++it) {
                const auto id = it.key();
                const auto hit = hits.constFind(ResourceCatalog::sourceKey(source) + QLatin1Char('-') + id);
                if (hit != hits.cend() && hit->source == source && hit->projectId == id)
                    labels.remember(id, {}, hit->title);
                if (!valid(source, id)) continue;
                if (!labels.projects.contains(id) && ids.size() < 50) ids.append(id);
                for (const auto &pin : it.value()) {
                    if (releases >= 12 || labels.releases.value(id).contains(pin) || !valid(source, pin)) continue;
                    m_queue.append(Request{source, {id}, pin});
                    ++releases;
                }
            }
            if (!ids.isEmpty()) m_queue.prepend(Request{source, ids, {}});
        }
        if (m_store && !m_queue.isEmpty()) {
            m_refresh = std::move(refresh);
            m_lookup->show();
        }
    }

    void showStatus(const QString &message) {
        status->setVisible(!message.isEmpty());
        // 公共平台的标题可能很长，常驻栏为明细保留空间。原文仍在滚动区和悬停提示里。
        const auto lines = message.split(QLatin1Char('\n'));
        QStringList compact;
        for (const auto &line : lines)
            compact.append(status->fontMetrics().elidedText(line, Qt::ElideRight, 880));
        status->setText(compact.join(QLatin1Char('\n')));
        status->setToolTip(message.toHtmlEscaped());
    }

    void showReport(const QString &details) {
        const int offset = text->verticalScrollBar()->value();
        text->setPlainText(details);
        text->verticalScrollBar()->setValue(offset);
    }

    ModDependencies::NamesBySource names;

private:
    static bool valid(Source source, const QString &id) {
        static const QRegularExpression mr(QStringLiteral("\\A[A-Za-z0-9]{1,64}\\z"));
        static const QRegularExpression cf(QStringLiteral("\\A[1-9][0-9]{0,14}\\z"));
        return (source == Source::Modrinth ? mr : cf).match(id).hasMatch();
    }

    void pump() {
        while (m_store && m_active.size() < 3 && !m_queue.isEmpty()) {
            const auto request = m_queue.takeFirst();
            const auto key = QUuid::createUuid().toString(QUuid::WithoutBraces);
            m_active.insert(key, request);
            if (request.version.isEmpty()) m_store->fetchProjects(key, request.projects, request.source);
            else if (request.source == Source::Modrinth) m_store->fetchModrinthVersion(key, request.version);
            else m_store->fetchCurseForgeVersion(key, request.version);
        }
        if (m_active.isEmpty() && m_queue.isEmpty() && m_refresh) {
            m_lookup->setText(QCoreApplication::translate("DependencyPreview", "已查询名称，未识别的条目保留编号"));
            auto refresh = std::move(m_refresh);
            refresh();
        }
    }

    QLabel *status;
    QPlainTextEdit *text;
    QPointer<ResourceStore> m_store;
    QPushButton *m_lookup;
    QHash<Source, QHash<QString, QSet<QString>>> m_needed;
    QList<Request> m_queue;
    QHash<QString, Request> m_active;
    std::function<void()> m_refresh;
};
