#pragma once
#include <QHash>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include "download/ResourceCatalog.hpp"

class MainWindow;
class QTreeWidget;
class QTreeWidgetItem;

// Owns this workflow and its transient state; shared session caches stay with MainWindow.
class ResourceSearchController final : public QObject {
public:
    explicit ResourceSearchController(MainWindow *owner);
    void startResourceSearch(ResourceCatalog::Kind kind);
    void clearResourceSearch(ResourceCatalog::Kind kind);
    void loadNextPage(ResourceCatalog::Kind kind);
    void loadPreviousPage(ResourceCatalog::Kind kind);
    /// 当前显示的是第几页（1 起）；没搜过回 0。
    int currentPage(ResourceCatalog::Kind kind) const;
    /// 这一页之后还有没有下一页。
    bool hasNextPage(ResourceCatalog::Kind kind) const;
    void fillResourceHitRows(QTreeWidget *tree, ResourceCatalog::Kind kind,
                                      const ResourceCatalog::SearchResult &result,
                                      bool combined = false, int pageStart = 0);
    void onResourceSearchFinished(const QString &requestKey,
                                         const ResourceCatalog::SearchResult &result);
    void onResourceIconReady(const QString &iconId, const QPixmap &icon);
    void onResourceItemActivated(QTreeWidgetItem *item);
    /// 展开游戏版本时按当前下载来路刷新列表，返回是否已发起请求。
    bool requestResourceVersions(QTreeWidgetItem *gameItem);
    void fillResourceVersionRows(QTreeWidgetItem *gameItem,
                                        const QList<ResourceCatalog::VersionEntry> &versions,
                                        const QString &problem);
    void onResourceVersionsFinished(const QString &requestKey,
                                           const QList<ResourceCatalog::VersionEntry> &versions,
                                           const QString &problem);
    void downloadResourceVersion(QTreeWidgetItem *item);
private:
    MainWindow &m_owner;
    struct SearchBatch {
        QString query;
        QString gameVersion;
        QString category;
        QHash<ResourceCatalog::Source, QString> loaders;
        /// 取第 N 页要带上的游标；`pageCursors[1]` 是空表（第一页不需要游标）。
        QHash<int, QHash<ResourceCatalog::Source, QList<ResourceCatalog::SearchCursor>>> pageCursors;
        /// 第 N 页每个来源的结果（翻回上一页时直接重画，不再发请求）。
        QHash<int, QHash<ResourceCatalog::Source, ResourceCatalog::SearchResult>> pageResults;
        QSet<ResourceCatalog::Source> pending;
        QStringList problems;
        /// 翻页失败那一句（翻页条上显示「重试下一页」时用它；成功翻页后清掉）。
        QString pageProblem;
        /// 这一页是否已经清空过旧页；本页已上屏的身份（增量到达时去重）。
        bool pageCleared = false;
        QSet<QString> pageDisplayed;
        int page = 1;      // 正在显示的那一页
        bool combined = false;
    };
    void requestPage(ResourceCatalog::Kind kind, ResourceCatalog::Source source,
                     const SearchBatch &batch, const QList<ResourceCatalog::SearchCursor> &pages = {});
    void goToPage(ResourceCatalog::Kind kind, int target);
    void requestCurrentPage(ResourceCatalog::Kind kind, SearchBatch &batch);
    void reloadPage(ResourceCatalog::Kind kind);
    void renderPage(ResourceCatalog::Kind kind, SearchBatch &batch, QTreeWidget *tree);
    void finishPageDisplay(ResourceCatalog::Kind kind, SearchBatch &batch, QTreeWidget *tree);
    void updatePager(ResourceCatalog::Kind kind, const SearchBatch &batch);
    QHash<QString, SearchBatch> m_searchBatches;
};
