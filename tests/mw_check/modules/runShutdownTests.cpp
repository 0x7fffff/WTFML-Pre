#include "Support.hpp"
#include "GameLogWindow.hpp"
#include "agent/AgentSettings.hpp"
#include "agent/GameBridge.hpp"
#include "controllers/BackupController.hpp"
#include "controllers/DownloadFilterController.hpp"
#include "controllers/AgentController.hpp"
#include "controllers/LaunchHistoryController.hpp"
#include "controllers/GameAskController.hpp"
#include "controllers/GameSessionController.hpp"
#include "controllers/ResourcePageController.hpp"
#include "launcher/QuickPlay.hpp"
#include "manage/LaunchHistory.hpp"
#include "util/LauncherInstance.hpp"
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <atomic>

namespace {
/// 第二份进程那一头：阻塞地请对方把界面摆出来（见 T43.2c）。
class ShowRequestThread final : public QThread {
public:
    ShowRequestThread(QString root, QString file, std::atomic<bool> *finished, bool *answered)
        : m_root(std::move(root)), m_file(std::move(file)), m_finished(finished), m_answered(answered) {}

protected:
    void run() override {
        *m_answered = LauncherInstance::requestShow(m_root, m_file, 2000, 1);
        m_finished->store(true);
    }

private:
    QString m_root;
    QString m_file;
    std::atomic<bool> *m_finished = nullptr;
    bool *m_answered = nullptr;
};
} // namespace
void runShutdownTests() {
    const QString originalDir = AppPaths::minecraftDir();
    QTemporaryDir root(QCoreApplication::applicationDirPath() + QStringLiteral("/tmp-WTFML-shutdown-XXXXXX"));
    check(root.isValid(), "T43.0 前提：拿得到一个临时的数据根目录");
    if (!root.isValid()) {
        return;
    }

    /**
     * 吊住 4 秒再放。
     *
     * 这个数要**够宽**：从"反查那一趟起来"到"窗口被析构"中间要开一页、收一页、摆一批
     * 下载、跑十几条断言 —— 几百毫秒的东西；而 T43.3 那句"它还在跑"必须在窗口拆之前
     * 成立，不然钉子就空转了。也不能太大：那一段的等待直接变成这一节的时长。
     */
    StallingApi api(4000);
    check(api.startAndWait(), "T43.0 假接口（接了不答话）起来了");

    // 还挂在半路的那批下载用**另一台**：上面那一台只管一发连接，放掉之后端口就没了。
    QTcpServer downloadStall;
    check(downloadStall.listen(QHostAddress::LocalHost, 0),
          "T43.0 第二台假接口（只 listen、一个字节都不发）也起来了");

    QSettings sandbox;
    const QVariant foldersBefore = sandbox.value(QStringLiteral("Launcher/Folders"));
    const QVariant currentBefore = sandbox.value(QStringLiteral("Launcher/CurrentFolder"));
    const QVariant modrinthBefore = sandbox.value(QStringLiteral("Launcher/ModrinthApiBase"));
    const auto restoreSettings = [&] {
        sandbox.setValue(QStringLiteral("Launcher/Folders"), foldersBefore);
        sandbox.setValue(QStringLiteral("Launcher/CurrentFolder"), currentBefore);
        sandbox.setValue(QStringLiteral("Launcher/ModrinthApiBase"), modrinthBefore);
        sandbox.sync();
        AppPaths::setMinecraftDir(originalDir);
    };
    // 数据根目录**两头都要改**（同 T39/T42：`MainWindow` 构造里会拿盘上那个「当前游戏
    // 文件夹」再把 AppPaths 改一次）。反查那一趟的地址也指到假端口上 —— 它**必须写在
    // 造窗口之前**（`LauncherSettings` 是构造那一刻读的这一份，同 T31 那条 NOTE）。
    sandbox.setValue(QStringLiteral("Launcher/Folders"), QStringList({root.path()}));
    sandbox.setValue(QStringLiteral("Launcher/CurrentFolder"), root.path());
    sandbox.setValue(QStringLiteral("Launcher/ModrinthApiBase"), api.base());
    sandbox.sync();
    AppPaths::setMinecraftDir(root.path());

    // 夹具：一个装好的实例 + `mods/` 底下一个**假 jar**（反查那一趟就是拿盘上那几个
    // jar 的 sha1 去发请求的，有一个就够）。
    const QString idV = QStringLiteral("1.20.1");
    const QDir versionsDir(root.path() + QStringLiteral("/versions"));
    makeInstalledVersion(versionsDir, idV);
    makeVersionMeta(versionsDir, idV,
                    QByteArrayLiteral("{\"loaderName\":\"Fabric\",\"loaderVersion\":\"0.15.11\"}"));
    writeFileAt(AppPaths::versionDir(idV) + QStringLiteral("/mods/假模组.jar"),
                QByteArrayLiteral("T43-FAKE-JAR"));

    // ---------- ①② 关窗：没人在跑就一句话都不问；游戏在跑才问，而且默认那一边是「取消」 ----------
    qint64 holderPid = 0;
    {
        MainWindow w;
        w.show();
        QApplication::processEvents();

        auto *backup = w.findChild<BackupController *>();
        check(backup != nullptr, "T43.0 中断恢复检查控制器已接入主窗口");
        if (backup != nullptr) {
            dismissNextPrompt();
            backup->inspectRecovery();
            check(g_modalTitle == QStringLiteral("中断恢复检查"),
                  "T43.0 无事务时仍可打开检查入口并安全取消");
        }

        // ① 没有游戏也没有服务端：不弹任何东西，窗口直接关。
        g_modalTitle.clear();
        g_modalText.clear();
        w.close();
        QApplication::processEvents();
        check(!w.isVisible() && g_modalTitle.isEmpty(),
              "T43.1 没有游戏也没有服务端在跑：关窗**一句话都不问**，窗口直接关掉",
              g_modalTitle.isEmpty() ? QString() : QStringLiteral("却弹了「%1」").arg(g_modalTitle));

        // ② 游戏在跑：先问一句，**默认那一边是「取消」**（回车 = 别动游戏）。
        w.show();
        QApplication::processEvents();
        LauncherManager *manager = w.findChild<LauncherManager *>();
        check(manager != nullptr, "T43.2 前提：找得到那份 LauncherManager");
        if (manager != nullptr) {
            EffectiveJavaSettings holderSettings;
            // 和 AH 段同一套：这个 exe 的一份替身，argv 里那个词让它睡够四分钟。
            holderSettings.javaPath = QCoreApplication::applicationFilePath();
            const int session =
                manager->startGame(QStringList({QStringLiteral("session-holder")}), holderSettings,
                                   idV, QStringLiteral("1.98.1"));
            pumpUntil([manager] { return !manager->runningGames().isEmpty(); }, 5000);
            check(session > 0 && manager->runningGames().size() == 1,
                  "T43.2 前提：真有一份会话在跑", QString::number(manager->runningGames().size()));
            if (!manager->runningGames().isEmpty()) {
                holderPid = manager->runningGames().first().processId;
            }

            // 默认那一边：回车 = 取消 ⇒ `event->ignore()`，窗口不关、游戏照跑。
            answerNextPrompt(1);
            w.close();
            QApplication::processEvents();
            check(w.isVisible() && manager->runningGames().size() == 1 &&
                      g_modalTitle == QStringLiteral("仍有程序正在运行"),
                  "★ T43.2 游戏在跑时关窗**先问一句**（标题就是它），默认那一边是「取消」⇒ "
                  "窗口没关、游戏照跑",
                  QStringLiteral("「%1」· 在跑 %2 份")
                      .arg(g_modalTitle)
                      .arg(manager->runningGames().size()));

            // 换成「关掉启动器」：窗口关掉，而游戏**被交出去**（会话表空了）。
            g_modalTitle.clear();
            answerNextPrompt(0);
            w.close();
            QApplication::processEvents();
            check(!w.isVisible() && manager->runningGames().isEmpty(),
                  "★ T43.2 答「关掉启动器」⇒ 窗口关了、会话表也空了（`detachRunningGame()` "
                  "真的被调到）",
                  QStringLiteral("%1 · 在跑 %2 份")
                      .arg(w.isVisible() ? QStringLiteral("窗口还开着")
                                         : QStringLiteral("窗口关了"))
                      .arg(manager->runningGames().size()));
        }
    }  // ← 窗口连它底下那一堆对象一起拆干净
    check(holderPid > 0 && processAlive(holderPid),
          "★★ T43.2 窗口拆干净之后那个游戏进程**还活在系统里**（用户那句「关掉启动器游戏"
          "继续跑」就是这一条）",
          QStringLiteral("PID %1").arg(holderPid));
    killProcess(holderPid);

    // ---------- 关主窗但留着实时日志窗：会话留着、输出接着收、界面能被叫回来 ----------
    qint64 liveLogPid = 0;
    {
        MainWindow window;
        window.show();
        QApplication::processEvents();
        auto *manager = window.findChild<LauncherManager *>();
        auto *sessions = window.findChild<GameSessionController *>();
        check(manager && sessions, "T43.2b 前提：主窗口接入了启动与日志控制器");
        if (manager && sessions) {
            EffectiveJavaSettings holderSettings;
            holderSettings.javaPath = QCoreApplication::applicationFilePath();
            const int session = manager->startGame(
                {QStringLiteral("session-holder"), QStringLiteral("live-log")},
                holderSettings, idV, QStringLiteral("1.20.1"));
            pumpUntil([&] { return manager->session(session).processId > 0; }, 5000);
            liveLogPid = manager->session(session).processId;
            sessions->openGameLogForSession(session);
            QPointer<GameLogWindow> log = sessions->gameLogWindow(session);
            check(log && log->isVisible(), "T43.2b 前提：游戏的实时日志已经打开");

            // 先答「取消」：这一趟**不该**立「保留实时日志」的旗子 —— 立了的话之后再也开不出日志窗。
            answerNextPrompt(1);
            window.close();
            QApplication::processEvents();
            check(window.isVisible() && !sessions->isKeepingLiveLogs(),
                  "T43.2b 关窗被取消时「保留实时日志」不立旗子",
                  QStringLiteral("windowVisible=%1 keeping=%2")
                      .arg(window.isVisible())
                      .arg(sessions->isKeepingLiveLogs()));

            // 再答「继续关闭」：窗口关掉、会话**留着**（进程没交出去）、日志窗留着。
            answerNextPrompt(0);
            window.close();
            QApplication::processEvents();
            check(!window.isVisible() && log && log->isVisible() &&
                      log->testAttribute(Qt::WA_QuitOnClose) &&
                      sessions->isKeepingLiveLogs() &&
                      manager->runningGames().size() == 1 &&
                      liveLogPid > 0 && processAlive(liveLogPid),
                  "T43.2b 关闭主窗口时保留游戏会话和独立日志窗口",
                  QStringLiteral("windowVisible=%1 log=%2 logVisible=%3 quitOnClose=%4 keeping=%5 running=%6 pidAlive=%7")
                      .arg(window.isVisible()).arg(log != nullptr)
                      .arg(log != nullptr && log->isVisible())
                      .arg(log != nullptr && log->testAttribute(Qt::WA_QuitOnClose))
                      .arg(sessions->isKeepingLiveLogs())
                      .arg(manager->runningGames().size())
                      .arg(processAlive(liveLogPid)));

            // 关窗之后游戏才出的那两行：日志窗要接着收到（会话没交出去）。
            writeFileAt(AppPaths::versionDir(idV) + QStringLiteral("/wtfml-live-log-continue"), "go");
            check(pumpUntil([&] {
                      return log && log->allLogText().contains(QStringLiteral("game stdout after launcher closes")) &&
                             log->allLogText().contains(QStringLiteral("game stderr after launcher closes"));
                  }, 5000),
                  "T43.2b 主窗口关闭后，同一日志窗口收到游戏的新 stdout 和 stderr");

            // 第二份启动器进程把界面叫回来（转交）：窗口重新可见、旗子复位。
            window.showFromAnotherInstance(QString());
            QApplication::processEvents();
            check(window.isVisible() && !sessions->isKeepingLiveLogs() && window.trayIcon() != nullptr,
                  "T43.2b 另一份进程把界面叫回来：主窗重新可见，「保留实时日志」复位",
                  QStringLiteral("windowVisible=%1 keeping=%2")
                      .arg(window.isVisible())
                      .arg(sessions->isKeepingLiveLogs()));

            // 叫回来之后再关一次（这回另开一扇文件查看器）：不再实时的那几扇跟着主窗一起收掉。
            const QString viewerPath = AppPaths::versionDir(idV) + QStringLiteral("/viewer.log");
            writeFileAt(viewerPath, "hello\n");
            sessions->openLogFile(viewerPath);
            QApplication::processEvents();
            QPointer<GameLogWindow> viewer;
            for (QWidget *top : QApplication::topLevelWidgets()) {
                auto *candidate = qobject_cast<GameLogWindow *>(top);
                if (candidate != nullptr && candidate->isFileViewer()) viewer = candidate;
            }
            check(viewer && viewer->isVisible(), "T43.2b 前提：日志文件查看器开着");

            answerNextPrompt(0);
            window.close();
            QApplication::processEvents();
            check(!viewer || !viewer->isVisible(),
                  "T43.2b 关主窗时收掉不再实时的日志窗（文件查看器）");
            if (log) log->close();
        }
    }
    check(liveLogPid > 0 && processAlive(liveLogPid),
          "T43.2b 关闭最后的日志窗口并退出启动器后，游戏仍在运行");
    killProcess(liveLogPid);

    // ---------- 本地通道：第二份进程请第一份把界面摆出来 ----------
    {
        const QString channelRoot = QDir::temp().filePath(
            QStringLiteral("wtfml-instance-channel-%1").arg(QCoreApplication::applicationPid()));
        QString shownFile;
        int shownCount = 0;
        const bool listening = LauncherInstance::listen(
            {channelRoot}, [&](const QString &file) { shownFile = file; ++shownCount; });
        check(listening, "T43.2c 前提：本地通道起得来");
        // 同一把锁再起一次：已经在听的那一条直接跳过、算成功（切换游戏文件夹那一趟会再调
        // 一次，见 ConnectionsController 里 currentFolderChanged 那一段）。
        check(LauncherInstance::listen({channelRoot}, [](const QString &) {}),
              "T43.2c 同一把锁重复起通道算成功（不撞上自己）");

        std::atomic<bool> finished{false};
        bool answered = false;
        // 客户端那一头是**阻塞**的（waitForConnected / waitForReadyRead），所以放在工作线程里，
        // 主线程继续转事件循环 —— 服务端那头（同一个进程里的 QLocalServer）要靠它接连接。
        ShowRequestThread client(channelRoot, QStringLiteral("D:/probe.mrpack"), &finished, &answered);
        client.start();
        pumpUntil([&] { return finished.load(); }, 10000);
        client.wait();
        pumpUntil([&] { return shownCount > 0; }, 3000);
        check(answered && shownCount == 1 && shownFile == QStringLiteral("D:/probe.mrpack"),
              "T43.2c 第二份进程请第一份把界面摆出来：对方应答，并收到转过来的关联文件",
              QStringLiteral("answered=%1 count=%2 file=%3")
                  .arg(answered).arg(shownCount).arg(shownFile));
        check(!LauncherInstance::requestShow(
                  QDir::temp().filePath(QStringLiteral("wtfml-instance-channel-none-%1")
                                            .arg(QCoreApplication::applicationPid())),
                  QString(), 200, 1),
              "T43.2c 没有通道时转交失败（照旧走拒开提示）");
    }

    // ---------- ③④ 拆窗口那一刻后台还有活：反查那一趟 / 还在飞的下载 ----------
    //
    // 这一段**没有"事后"能断言的**：那一趟被等掉这件事，唯一的证据就是"`delete w` 那句
    // 回来了、后面那几行跑到了"。析构不等那几趟的话，走到 `delete w` 就是 `qFatal`，
    // 整个 mw_check 进程当场 abort、后面所有的节连同总数一起没了。所以下面那句
    // check() 是拿"进程还活着、而且真的等了一段时间"当判据的。
    bool lookupRan = false;
    bool lookupStillRunning = false;
    qint64 closingMs = 0;
    {
        // 这一格**故意摆在堆上**（这一节别处的窗口都是栈上的 `MainWindow w;`）：这一节
        // 要量的正是**析构**，而栈上那个窗口的析构发生在 `}` 上 —— 比"我要掐表的那一句"
        // 晚，掐出来的数就永远是 `close()` 那一发（16 ms）。`delete w;`
        // 就是拆窗口那一下，表掐在它两边。
        auto *w = new MainWindow();
        QPointer<DownloadFilterController> filters = w->findChild<DownloadFilterController *>();
        QPointer<ResourcePageController> resources = w->findChild<ResourcePageController *>();
        check(filters && resources && filters->parent() == w && resources->parent() == w,
              "T43 extracted download/resource controllers belong to their main window");
        w->show();
        QApplication::processEvents();

        // 开一页实例设置 ⇒ 里面那一发 `requestInstanceFileIcons()` 就把反查那一趟起上了。
        // 那一页**卡在嵌套事件循环里**，所以"看它一眼、再收页"这两下得排进那个循环里做
        // （同 T20.11 那个 withPage 的手法）。
        QTimer::singleShot(0, [&] {
            OverlayHost *host = currentPageOverlay();
            if (host == nullptr) {
                return;
            }
            for (QThread *thread : w->findChildren<QThread *>()) {
                if (thread != nullptr && thread->isRunning()) {
                    lookupRan = true;
                }
            }
            if (auto *back =
                    host->findChild<QPushButton *>(OverlayHost::overlayBackButtonName())) {
                back->click();
            }
        });
        QMetaObject::invokeMethod(w, "openInstanceSettings", Qt::DirectConnection,
                                  Q_ARG(QString, idV), Q_ARG(QString, QStringLiteral("mod")));
        QApplication::processEvents();

        check(lookupRan, "T43.3 前提：开那一页真的起了一趟后台活（假接口就在那儿等着它）");
        for (QThread *thread : w->findChildren<QThread *>()) {
            if (thread != nullptr && thread->isRunning()) {
                lookupStillRunning = true;
            }
        }
        check(lookupStillRunning,
              "★ T43.3 收掉那一页之后那一趟**还在跑**（它卡在假接口上 —— 钉子要的就是"
              "这个现场）");

        // ④ 顺带：关窗那一刻还挂着一批下载（只 listen 不发字节 ⇒ 那一条作业一直吊着）。
        VersionManager *vm = w->findChild<VersionManager *>();
        const QString slowPath = root.path() + QStringLiteral("/t43-slow.jar");
        QFile::remove(slowPath);  // 上一趟留下的残留（存在就会被当成"已下好"跳过）
        if (vm != nullptr) {
            vm->downloads()->downloadFile(
                QStringLiteral("http://127.0.0.1:%1/slow.jar").arg(downloadStall.serverPort()),
                slowPath, QString(), -1, VerifyMode::ExistsOnly);
            QApplication::processEvents();
        }
        check(vm != nullptr && vm->canCancelDownload(),
              "T43.4 前提：关窗那一刻真有一批下载挂在那儿");

        // 这一下窗口里那几条线程**还活着**，析构必须等它们。
        // 表掐在 `delete` 两边 —— **这一句就是拆窗口**（析构里那几条 `wait()` 全在里面）。
        // 析构不等反查和检查更新那两趟的话，走到这一句就是 `qFatal`，整个 mw_check
        // 进程当场 abort。
        QElapsedTimer clock;
        clock.start();
        delete w;
        check(filters.isNull() && resources.isNull(), "T43 extracted controllers are destroyed with their window");
        closingMs = clock.elapsed();
    }
    // 门槛取 1500：`delete` 本身（线程都闲着的那一档）实测是十几毫秒，而反查那一趟卡在
    // 假接口上的 4 秒里，从"起这一趟"到"拆窗口"中间的活只有几百毫秒 ⇒ 真等到了的话这个数
    // 落在 3 秒上下。取 500 的话"它等了一小会儿"也能蒙混过去，1500 只能靠真等出来。
    check(closingMs >= 1500,
          "★★ T43.3/T43.4 窗口连线程带下载一起拆掉，全程没崩 —— 而且**真的等了**那一趟"
          "（不是它碰巧已经跑完了）",
          QStringLiteral("等了 %1 ms").arg(closingMs));

    api.finish();

    // ---------- ⑤⑥ 重开启动器：还在跑的游戏接回来；对不上的会话记录当场清掉 ----------
    //
    // 「关掉启动器之后游戏继续跑」那一段的另一半：重开之后那一行得回来（否则左下角运行
    // 状态是空的，删除、改文件那些保护也一并失效）。同进程里再立一扇 MainWindow 就是
    // 「重开启动器」——会话账落在启动器目录里，与窗口对象无关。
    const auto recordHasPid = [](qint64 pid) {
        QFile file(AppPaths::gameSessionRecordsPath());
        if (!file.open(QIODevice::ReadOnly)) {
            return false;
        }
        const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
        for (const QJsonValue &value : root.value(QStringLiteral("records")).toArray()) {
            if (value.toObject().value(QStringLiteral("processId")).toInteger() == pid) {
                return true;
            }
        }
        return false;
    };
    QList<qint64> adoptPids;
    {
        MainWindow w;
        w.show();
        QApplication::processEvents();
        LauncherManager *manager = w.findChild<LauncherManager *>();
        check(manager != nullptr, "T43.5 前提：找得到那份 LauncherManager");
        if (manager != nullptr) {
            check(manager->runningGames().isEmpty(),
                  "T43.5 前提：这一扇窗开起来时账上没有对得上的记录（前面几节的进程都退了）",
                  QStringLiteral("在跑 %1 份").arg(manager->runningGames().size()));
            EffectiveJavaSettings holderSettings;
            holderSettings.javaPath = QCoreApplication::applicationFilePath();
            const QStringList holderArgs{QStringLiteral("session-holder")};
            const int first = manager->startGame(holderArgs, holderSettings, idV, QStringLiteral("1.98.1"));
            pumpUntil([manager] { return manager->runningGames().size() == 1; }, 5000);
            // 两份的启动时刻得差得开，序号才按时间排得出来（同一毫秒里只能靠创建时间兜）。
            QThread::msleep(60);
            const int second = manager->startGame(holderArgs, holderSettings, idV, QStringLiteral("1.98.1"));
            pumpUntil([manager] { return manager->runningGames().size() == 2; }, 5000);
            const QList<LauncherManager::GameSession> games = manager->runningGames();
            check(first > 0 && second > 0 && games.size() == 2,
                  "T43.5 前提：同一个实例真开了两份",
                  QStringLiteral("会话 %1/%2 · 在跑 %3 份").arg(first).arg(second).arg(games.size()));
            for (const LauncherManager::GameSession &game : games) {
                adoptPids.append(game.processId);
                check(game.processId > 0 && recordHasPid(game.processId),
                      "T43.5 进程起来之后会话账上有它那一条");
            }
            g_modalTitle.clear();
            answerNextPrompt(0);
            w.close();
            QApplication::processEvents();
            check(!w.isVisible() && manager->runningGames().isEmpty() &&
                      g_modalTitle == QStringLiteral("仍有程序正在运行"),
                  "T43.5 关窗问的是那一句，答完会话表空了（两份都交出去）",
                  g_modalTitle);
        }
    }
    bool bothAlive = adoptPids.size() == 2;
    for (const qint64 pid : adoptPids) {
        bothAlive = bothAlive && processAlive(pid);
    }
    check(bothAlive, "T43.5 关窗之后那两个游戏进程还活着");

    // ⑤ 重开：两份都接回来，多开序号按启动时间排（先起的 #1）。
    {
        MainWindow w;
        w.show();
        QApplication::processEvents();
        LauncherManager *manager = w.findChild<LauncherManager *>();
        const QList<LauncherManager::GameSession> games =
            manager != nullptr ? manager->runningGames() : QList<LauncherManager::GameSession>();
        check(games.size() == 2 && games.at(0).adopted && games.at(1).adopted,
              "★ T43.5 重开启动器后两份都接回来了（运行状态不再为空）",
              QStringLiteral("在跑 %1 份").arg(games.size()));
        if (games.size() == 2) {
            check(games.at(0).processId == adoptPids.at(0) && games.at(1).processId == adoptPids.at(1),
                  "★ T43.5 接回来的顺序按启动时间（先起的会话号在前）");
            check(games.at(0).instanceNumbered && games.at(0).instanceNumber == 1 &&
                      games.at(1).instanceNumbered && games.at(1).instanceNumber == 2,
                  "★ T43.5 多开序号按启动时间重排：先起的 #1、后起的 #2",
                  QStringLiteral("#%1 / #%2")
                      .arg(games.at(0).instanceNumber)
                      .arg(games.at(1).instanceNumber));
        }
        // 底栏那一格要真的重画过：接回发生在构造函数半路，重画排在下一轮事件循环。
        const bool repainted = pumpUntil([&] { return w.ui()->runPanelAvailable(); }, 3000);
        QLabel *runState = w.findChild<QLabel *>(MainWindowUI::runStateLabelName());
        check(repainted && runState != nullptr &&
                  runState->text() == MainWindowUI::runStateRunningCountText(2),
              "★ T43.5 左下角运行状态写着两份在跑",
              runState != nullptr ? runState->text() : QString());
        // 从运行面板那一行结束其中一份：接回的会话走 TerminateProcess，轮询那一趟收掉。
        if (manager != nullptr && games.size() == 2) {
            check(manager->stopGame(games.at(0).sessionId), "T43.5 接回来的会话能停");
            pumpUntil([manager] { return manager->runningGames().size() == 1; }, 5000);
            check(manager->runningGames().size() == 1 && !processAlive(adoptPids.at(0)),
                  "★ T43.5 停掉之后那一行没了、进程也没了");
            check(!recordHasPid(adoptPids.at(0)), "★ T43.5 结束的那一条已经不在会话账上");
        }
        // 另一份留着当 ⑥ 的现场：启动器关着的时候它自己退了。
        g_modalTitle.clear();
        answerNextPrompt(0);
        w.close();
        QApplication::processEvents();
        check(!w.isVisible() && g_modalTitle == QStringLiteral("仍有程序正在运行"),
              "T43.5 关窗时接回来的那一份也算「仍有程序正在运行」",
              g_modalTitle);
    }

    // ⑥ 启动器关着的时候那个进程退了：重开之后不认它，账上那条记录当场清掉。
    const qint64 stalePid = adoptPids.size() == 2 ? adoptPids.at(1) : 0;
    killProcess(stalePid);
    pumpUntil([stalePid] { return !processAlive(stalePid); }, 5000);
    check(stalePid > 0 && !processAlive(stalePid),
          "T43.6 前提：那个进程在启动器关着的时候退了");
    {
        MainWindow w;
        w.show();
        QApplication::processEvents();
        LauncherManager *manager = w.findChild<LauncherManager *>();
        check(manager != nullptr && manager->runningGames().isEmpty(),
              "★ T43.6 重开之后不认它（进程已经没了）",
              manager != nullptr ? QStringLiteral("在跑 %1 份").arg(manager->runningGames().size())
                                 : QString());
        check(!recordHasPid(stalePid), "★ T43.6 对不上的会话记录当场从账上清掉");
    }
    for (const qint64 pid : adoptPids) {
        killProcess(pid);
    }

    // ---------- ⑦ 接回来的那一局：桥按当初的端口与令牌恢复，界面认得这一局 ----------
    //
    // 「游戏内提问」的连接靠启动那一刻交给游戏的环境变量（桥接端口 + 令牌）：模组每 5 秒重连
    // 一次，端口写在它拿到的环境变量里。启动器重开之后要接回这一局，桥得回去听**当初那个端口**、
    // 认**当初那条令牌** —— 所以会话账上多了一栏加密的环境变量表（`environment`）。
    // 这一段验：账上没有明文、接回之后按原端口原令牌握得上手、界面认得这一局、开关关着时不恢复，
    // 以及没有那一栏的旧账照样接得回来。
    {
        // 先找一孔空端口当"当初那个桥端口"。
        quint16 recordedPort = 0;
        {
            QTcpServer probe;
            check(probe.listen(QHostAddress::LocalHost, 0), "T43.7 前提：找得到一个空端口");
            recordedPort = probe.serverPort();
        }
        const QString recordedToken = QString(64, QLatin1Char('d'));
        GameBridge::LaunchEnvironment environment;
        environment.insert(QString::fromLatin1(GameBridge::kPortVariable), QString::number(recordedPort));
        environment.insert(QString::fromLatin1(GameBridge::kTokenVariable), recordedToken);
        EffectiveJavaSettings holderSettings;
        holderSettings.javaPath = QCoreApplication::applicationFilePath();
        const QStringList holderArgs{QStringLiteral("session-holder")};
        qint64 askPid = 0;
        {
            MainWindow w;
            w.show();
            QApplication::processEvents();
            LauncherManager *manager = w.findChild<LauncherManager *>();
            check(manager != nullptr, "T43.7 前提：找得到那份 LauncherManager");
            if (manager != nullptr) {
                const int session = manager->startGame(
                    holderArgs, holderSettings, idV, QStringLiteral("1.98.1"), QString(), QString(),
                    ProcessPriority::Normal, LaunchWrapper::Command(), environment);
                pumpUntil([manager] { return manager->runningGames().size() == 1; }, 5000);
                askPid = manager->session(session).processId;
                check(session > 0 && askPid > 0, "T43.7 前提：带环境变量的那一局起来了",
                      QStringLiteral("会话 %1 / PID %2").arg(session).arg(askPid));
                // 账文件原文里**搜不到明文令牌与变量名**：那一栏存的是密文的 base64。
                QFile ledger(AppPaths::gameSessionRecordsPath());
                const QString text = ledger.open(QIODevice::ReadOnly)
                    ? QString::fromUtf8(ledger.readAll()) : QString();
                ledger.close();
                check(text.contains(QStringLiteral("\"environment\"")) && !text.contains(recordedToken) &&
                          !text.contains(QStringLiteral("WTFML_BRIDGE")),
                      "★ T43.7 会话账上有环境变量那一栏（密文），原文里搜不到明文令牌与变量名",
                      QStringLiteral("%1 字符").arg(text.size()));
                g_modalTitle.clear();
                answerNextPrompt(0);
                w.close();
                QApplication::processEvents();
                check(!w.isVisible() && g_modalTitle == QStringLiteral("仍有程序正在运行"),
                      "T43.7 关窗照旧先问一句「仍有程序正在运行」", g_modalTitle);
            }
        }
        check(askPid > 0 && processAlive(askPid), "T43.7 关掉启动器之后那一局还在跑");

        // 重开启动器（开关开着）：这一局按原端口、原令牌接回来，界面也认得它。
        {
            MainWindow w;
            w.show();
            QApplication::processEvents();
            LauncherManager *manager = w.findChild<LauncherManager *>();
            const QList<LauncherManager::GameSession> games =
                manager != nullptr ? manager->runningGames() : QList<LauncherManager::GameSession>();
            const int sessionId = games.isEmpty() ? 0 : games.constFirst().sessionId;
            check(games.size() == 1 && games.constFirst().adopted && games.constFirst().processId == askPid,
                  "★ T43.7 重开启动器后那一局接回来了", QStringLiteral("在跑 %1 份").arg(games.size()));
            const QMap<QString, QString> restored =
                manager != nullptr ? manager->adoptedEnvironment(sessionId) : QMap<QString, QString>();
            check(restored == environment, "★ T43.7 账上的环境表解回来和当初那张一模一样",
                  QStringList(restored.keys()).join(QLatin1Char(',')));
            GameBridge *bridge = w.gameBridge();
            const QString key = GameBridge::sessionKey(sessionId);
            check(bridge != nullptr && bridge->port() == recordedPort && bridge->hasSession(key),
                  "★ T43.7 桥改听当初那个端口，这一局的槽位已经绑上",
                  bridge != nullptr ? QString::number(bridge->port()) : QString());
            // 模组下一次重连（拿的还是那一趟的环境变量）就握得上手。
            QTcpSocket mod;
            bool welcomed = false;
            QObject::connect(&mod, &QTcpSocket::readyRead, &mod, [&] {
                while (mod.canReadLine()) {
                    const QJsonObject line = QJsonDocument::fromJson(mod.readLine()).object();
                    if (line.value(QStringLiteral("type")).toString() == QLatin1String("welcome")) welcomed = true;
                }
            });
            mod.connectToHost(QHostAddress::LocalHost, recordedPort);
            const bool joined = pumpUntil([&] { return mod.state() == QAbstractSocket::ConnectedState; }, 5000);
            mod.write(QJsonDocument(QJsonObject{
                              {QStringLiteral("type"), QStringLiteral("hello")},
                              {QStringLiteral("protocol"), GameBridge::kProtocolVersion},
                              {QStringLiteral("token"), recordedToken},
                              {QStringLiteral("keys"), QJsonObject{{QStringLiteral("ask"), QStringLiteral("`")}}}})
                          .toJson(QJsonDocument::Compact) + '\n');
            mod.flush();
            check(joined && pumpUntil([&] { return welcomed; }, 5000) && bridge != nullptr &&
                      bridge->isConnected(key),
                  "★ T43.7 模组拿原令牌重连：握手成功、这一局算连着");
            // 界面认得这一局：游戏到前台时小方出现（`GameAskController` 里有这一局的会话）。
            GameAskController *ask = w.gameAsk();
            GameWindowTracker::Target front{sessionId, quintptr(sessionId), QRect(0, 0, 1280, 720)};
            if (ask != nullptr) {
                ask->tracker()->setProbeForTest([&front](const GameWindowTracker::Sessions &) { return front; });
                ask->tracker()->poll();
            }
            check(ask != nullptr && pumpUntil([&] { return ask->overlay()->isShown(); }, 5000),
                  "★ T43.7 界面认得这一局：游戏在前台时小方出现");
            mod.disconnectFromHost();
            g_modalTitle.clear();
            answerNextPrompt(0);
            w.close();
            QApplication::processEvents();
        }

        // 开关关着：不恢复（行为和以前一样，桥还听它自己那个随机端口）。
        {
            AgentSettings::setGameAskEnabled(false);
            {
                MainWindow w;
                w.show();
                QApplication::processEvents();
                LauncherManager *manager = w.findChild<LauncherManager *>();
                const QList<LauncherManager::GameSession> games =
                    manager != nullptr ? manager->runningGames() : QList<LauncherManager::GameSession>();
                const int sessionId = games.isEmpty() ? 0 : games.constFirst().sessionId;
                GameBridge *bridge = w.gameBridge();
                check(games.size() == 1 && games.constFirst().adopted && bridge != nullptr &&
                          !bridge->hasSession(GameBridge::sessionKey(sessionId)) &&
                          bridge->port() != recordedPort,
                      "★ T43.7 「游戏内提问」开关关着时不恢复（桥还听随机端口）",
                      bridge != nullptr ? QString::number(bridge->port()) : QString());
                check(manager != nullptr && manager->adoptedEnvironment(sessionId) == environment,
                      "T43.7 开关关着时账上的环境表照旧解得出来（只是没拿去恢复）");
                g_modalTitle.clear();
                answerNextPrompt(0);
                w.close();
                QApplication::processEvents();
            }
            AgentSettings::setGameAskEnabled(true);
        }

        // 没有那一栏的旧账：照样接得回来，只是这一局没有可恢复的桥。
        {
            QFile ledger(AppPaths::gameSessionRecordsPath());
            QJsonObject root;
            if (ledger.open(QIODevice::ReadOnly)) {
                root = QJsonDocument::fromJson(ledger.readAll()).object();
                ledger.close();
            }
            QJsonArray records = root.value(QStringLiteral("records")).toArray();
            for (int i = 0; i < records.size(); ++i) {
                QJsonObject record = records.at(i).toObject();
                record.remove(QStringLiteral("environment"));
                records.replace(i, record);
            }
            root.insert(QStringLiteral("records"), records);
            if (ledger.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                ledger.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
                ledger.close();
            }
            MainWindow w;
            w.show();
            QApplication::processEvents();
            LauncherManager *manager = w.findChild<LauncherManager *>();
            const QList<LauncherManager::GameSession> games =
                manager != nullptr ? manager->runningGames() : QList<LauncherManager::GameSession>();
            const int sessionId = games.isEmpty() ? 0 : games.constFirst().sessionId;
            GameBridge *bridge = w.gameBridge();
            check(games.size() == 1 && games.constFirst().adopted && games.constFirst().processId == askPid,
                  "★ T43.7 没有环境变量那一栏的旧账照样接得回来");
            check(manager != nullptr && manager->adoptedEnvironment(sessionId).isEmpty() && bridge != nullptr &&
                      !bridge->hasSession(GameBridge::sessionKey(sessionId)),
                  "★ T43.7 旧账那一局没有环境表，桥不恢复（与以前一样）");
            // B2：旧账上也没有 `agentConversation` 那一栏 —— 照旧接得回来，只是没有可装回去的对话。
            check(manager != nullptr && manager->adoptedAgentConversation(sessionId).isEmpty() &&
                      w.agentController() != nullptr &&
                      w.agentController()->gameConversationForTest(GameBridge::sessionKey(sessionId))
                          .isEmpty(),
                  "★ B2 旧账没有 `agentConversation` 那一栏：照样接得回来，对话对应关系是空的");
            g_modalTitle.clear();
            answerNextPrompt(0);
            w.close();
            QApplication::processEvents();
        }
        killProcess(askPid);
        pumpUntil([askPid] { return !processAlive(askPid); }, 5000);
        check(askPid > 0 && !processAlive(askPid), "T43.7 替身进程收拾干净了");
        // 账上那一条留给下一扇窗自己去清（进程已经没了，接回时当场作废）；这里把账删掉，
        // 后面的小节不会看见它。
        QFile::remove(AppPaths::gameSessionRecordsPath());
    }

    // ---------- ⑧ 会话账记着这一局的对话；接回来的那一局退出后「上一次启动」记一笔结局 ----------
    //
    // B2：这一局在游戏里提问用的是哪条对话记在会话账的 `agentConversation` 一栏（**明文**，
    //     对话 id 不是密钥）；一次游戏里换过对话就记最新的那一条。重开启动器接回这一局之后
    //     按它接着用同一条对话（`MainWindow::restoreGameAsk()` 把 id 还给 `AgentController`）。
    // B3：接回来的那一局不走 `GameSessionController::onGameFinished()`，「上一次启动」那本账上
    //     那条一直写着"还在玩"（主页那张卡就此一直写「游玩中」）—— 退出时按**当初的启动时刻**
    //     把结局与时长补上；用户从运行面板停掉的按正常退出记（退出码照实记，不编）。
    {
        quint16 recordedPort = 0;
        {
            QTcpServer probe;
            check(probe.listen(QHostAddress::LocalHost, 0), "T43.8 前提：找得到一个空端口");
            recordedPort = probe.serverPort();
        }
        const QString recordedToken = QString(64, QLatin1Char('c'));
        GameBridge::LaunchEnvironment environment;
        environment.insert(QString::fromLatin1(GameBridge::kPortVariable), QString::number(recordedPort));
        environment.insert(QString::fromLatin1(GameBridge::kTokenVariable), recordedToken);
        EffectiveJavaSettings holderSettings;
        holderSettings.javaPath = QCoreApplication::applicationFilePath();
        const QStringList holderArgs{QStringLiteral("session-holder")};
        // 账上那一栏的读法：按进程号找到那一条，取它的某一栏（找不到回空串）。
        const auto ledgerField = [](qint64 pid, const QString &key) -> QString {
            QFile file(AppPaths::gameSessionRecordsPath());
            if (!file.open(QIODevice::ReadOnly)) return QString();
            const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
            for (const QJsonValue &value : root.value(QStringLiteral("records")).toArray()) {
                const QJsonObject record = value.toObject();
                if (record.value(QStringLiteral("processId")).toInteger() == pid) {
                    return record.value(key).toString();
                }
            }
            return QString();
        };
        const QString firstConversation = QStringLiteral("conv-b2-first");
        const QString laterConversation = QStringLiteral("conv-b2-second");
        const QString historyName = QStringLiteral("1.98.1 接回测试");
        qint64 pid = 0;
        qint64 startedAtMs = 0;
        // 这一节往「上一次启动」那本账里写下的那几条（收尾时按启动时刻一条条拿掉）。
        QList<qint64> writtenTimes;
        {
            MainWindow w;
            w.show();
            QApplication::processEvents();
            LauncherManager *manager = w.findChild<LauncherManager *>();
            LaunchHistoryController *history = w.findChild<LaunchHistoryController *>();
            check(manager != nullptr && history != nullptr,
                  "T43.8 前提：会话账（LauncherManager）与「上一次启动」那本账都在主窗口上");
            if (manager != nullptr && history != nullptr) {
                const int session = manager->startGame(
                    holderArgs, holderSettings, idV, historyName, QString(), QString(),
                    ProcessPriority::Normal, LaunchWrapper::Command(), environment);
                pumpUntil([manager] { return manager->runningGames().size() == 1; }, 5000);
                const LauncherManager::GameSession game = manager->session(session);
                pid = game.processId;
                startedAtMs = game.startedAtMs;
                check(session > 0 && pid > 0 && startedAtMs > 0, "T43.8 前提：那一局起来了",
                      QStringLiteral("会话 %1 / PID %2").arg(session).arg(pid));
                // 启动那一刻记进「上一次启动」那一条（`result` = 还在玩），退出时由 B3 那一笔写结局。
                history->recordStart(idV, historyName, QStringLiteral("offline:acct"),
                                     QuickPlay::Target(), startedAtMs);
                writtenTimes.append(startedAtMs);
                const bool firstWritten = manager->rememberAgentConversation(session, firstConversation);
                check(firstWritten && ledgerField(pid, QStringLiteral("agentConversation")) ==
                                          firstConversation,
                      "★ T43.8 B2：对话 id 写进了会话账上那一栏（明文）",
                      ledgerField(pid, QStringLiteral("agentConversation")));
                {
                    QFile ledger(AppPaths::gameSessionRecordsPath());
                    const QString text = ledger.open(QIODevice::ReadOnly)
                        ? QString::fromUtf8(ledger.readAll()) : QString();
                    ledger.close();
                    check(text.contains(firstConversation),
                          "★ T43.8 B2：对话 id 是明文（不是密文 base64，对话 id 不是密钥）",
                          QStringLiteral("%1 字符").arg(text.size()));
                }
                // 一次游戏里换过对话：写第二遍，账上只留最新的那一条。
                check(manager->rememberAgentConversation(session, laterConversation) &&
                          ledgerField(pid, QStringLiteral("agentConversation")) == laterConversation,
                      "★ T43.8 B2：换过对话之后再记一次，账上是新的那一条");
                {
                    QFile ledger(AppPaths::gameSessionRecordsPath());
                    const QString text = ledger.open(QIODevice::ReadOnly)
                        ? QString::fromUtf8(ledger.readAll()) : QString();
                    ledger.close();
                    check(!text.contains(firstConversation) && text.contains(laterConversation),
                          "T43.8 B2：换过之后账上不再留着旧的那一条");
                }
                g_modalTitle.clear();
                answerNextPrompt(0);
                w.close();
                QApplication::processEvents();
                check(!w.isVisible() && g_modalTitle == QStringLiteral("仍有程序正在运行"),
                      "T43.8 关窗照旧先问一句「仍有程序正在运行」", g_modalTitle);
            }
        }
        check(pid > 0 && processAlive(pid), "T43.8 关掉启动器之后那一局还在跑");

        // 重开启动器：对话 id 读得回来，也装回了智能体；这一局停掉之后账上那条写下结局与时长。
        {
            MainWindow w;
            w.show();
            QApplication::processEvents();
            LauncherManager *manager = w.findChild<LauncherManager *>();
            LaunchHistoryController *history = w.findChild<LaunchHistoryController *>();
            const QList<LauncherManager::GameSession> games =
                manager != nullptr ? manager->runningGames() : QList<LauncherManager::GameSession>();
            const int sessionId = games.isEmpty() ? 0 : games.constFirst().sessionId;
            check(games.size() == 1 && games.constFirst().adopted && games.constFirst().processId == pid,
                  "★ T43.8 重开启动器后那一局接回来了", QStringLiteral("在跑 %1 份").arg(games.size()));
            check(manager != nullptr &&
                      manager->adoptedAgentConversation(sessionId) == laterConversation,
                  "★ T43.8 B2：账上那一栏读得回来",
                  manager != nullptr ? manager->adoptedAgentConversation(sessionId) : QString());
            AgentController *agent = w.agentController();
            check(agent != nullptr &&
                      agent->gameConversationForTest(GameBridge::sessionKey(sessionId)) ==
                          laterConversation,
                  "★ T43.8 B2：接回成功之后对话 id 装回了智能体（接着问落在同一条对话里）",
                  agent != nullptr
                      ? agent->gameConversationForTest(GameBridge::sessionKey(sessionId)) : QString());

            const auto findRecord = [history](qint64 at) {
                const QList<LaunchHistory::Record> records =
                    history != nullptr ? history->records() : QList<LaunchHistory::Record>();
                for (const LaunchHistory::Record &record : records) {
                    if (record.startedAt.toMSecsSinceEpoch() == at) return record;
                }
                return LaunchHistory::Record();
            };
            check(history != nullptr && findRecord(startedAtMs).isValid() &&
                      findRecord(startedAtMs).result == LaunchHistory::Result::Running,
                  "T43.8 B3 前提：接回来的那一刻账上那条还写着「还在玩」");

            // 从运行面板停掉它（等价于产品里那一趟：先记「用户停过」再停）。
            w.markGameStopRequestedForTest(sessionId);
            check(manager != nullptr && manager->stopGame(sessionId),
                  "T43.8 B3 前提：接回来的那一局停得掉");
            check(pumpUntil([manager] { return manager->runningGames().isEmpty(); }, 8000),
                  "T43.8 B3 前提：那一局真的退出了");
            LaunchHistory::Record finished;
            const bool written = pumpUntil(
                [&] {
                    finished = findRecord(startedAtMs);
                    return finished.result != LaunchHistory::Result::Running;
                },
                5000);
            check(written && finished.result == LaunchHistory::Result::NormalExit,
                  "★ T43.8 B3：接回来的那一局退出后，账上那条写了结局（用户停掉的按正常退出记）",
                  QString::number(static_cast<int>(finished.result)));
            check(written && finished.durationSeconds >= 0 && finished.exitCode >= 0,
                  "★ T43.8 B3：那一笔还带着时长与退出码（不编 0，拿不到才是 -1）",
                  QStringLiteral("时长 %1 秒 / 退出码 %2")
                      .arg(finished.durationSeconds)
                      .arg(finished.exitCode));
            check(ledgerField(pid, QStringLiteral("agentConversation")).isEmpty() &&
                      !recordHasPid(pid),
                  "T43.8 B3：结束的那一条已经从会话账上删掉（对话 id 那一栏跟着没了）");

            // ---- B3：退出码怎么算异常（直接调控制器，不用再起几份进程）----
            //
            // 真崩溃的退出码是**负数**：Minecraft 自己崩退 -1 / -2，系统级崩溃是 0xC0000005 这类
            // NTSTATUS（转成 int 还是负数）。那几格正是"把负数当成读不到"会整批漏掉的情形。
            GameSessionController *sessions = w.findChild<GameSessionController *>();
            check(sessions != nullptr, "T43.8 B3 前提：找得到那份 GameSessionController");
            if (sessions != nullptr) {
                qint64 at = QDateTime::currentMSecsSinceEpoch() - 60000;  // 一条条往前挪，互不相撞
                int fakeSession = 9000;
                const auto finishWith = [&](int exitCode, bool userStopped,
                                            LaunchHistory::Result want, const QString &label) {
                    const qint64 startedAt = at;
                    at -= 1000;
                    ++fakeSession;
                    history->recordStart(idV, QStringLiteral("1.98.1 退出码用例"),
                                         QStringLiteral("offline:acct"), QuickPlay::Target(),
                                         startedAt);
                    writtenTimes.append(startedAt);
                    if (userStopped) w.markGameStopRequestedForTest(fakeSession);
                    sessions->onAdoptedSessionFinished(fakeSession, exitCode, startedAt);
                    const LaunchHistory::Record record = findRecord(startedAt);
                    check(record.isValid() && record.result == want && record.exitCode == exitCode &&
                              record.durationSeconds >= 0,
                          label,
                          QStringLiteral("结局 %1 / 退出码 %2 / 时长 %3 秒")
                              .arg(static_cast<int>(record.result))
                              .arg(record.exitCode)
                              .arg(record.durationSeconds));
                };
                finishWith(-1, false, LaunchHistory::Result::Crash,
                           "★ T43.8 B3：退出码 -1（Minecraft 自己崩）记成 Crash，不记成正常退出");
                finishWith(static_cast<int>(0xC0000005u), false, LaunchHistory::Result::Crash,
                           "★ T43.8 B3：退出码 0xC0000005（系统级崩溃，int 是负数）记成 Crash");
                finishWith(0, false, LaunchHistory::Result::NormalExit,
                           "T43.8 B3：退出码 0 记成 NormalExit");
                finishWith(1, true, LaunchHistory::Result::NormalExit,
                           "★ T43.8 B3：用户从运行面板停掉的（退出码 1）按正常退出记，不记成崩溃");
            }

            g_modalTitle.clear();
            answerNextPrompt(0);
            w.close();
            QApplication::processEvents();
        }
        killProcess(pid);
        pumpUntil([pid] { return !processAlive(pid); }, 5000);
        check(pid > 0 && !processAlive(pid), "T43.8 替身进程收拾干净了");
        QFile::remove(AppPaths::gameSessionRecordsPath());
        // 「上一次启动」那本是**启动器级**的账（跨游戏文件夹、后面的小节也读它）：只把这一节
        // 写下的那几条拿掉，别处一个字都不动。
        {
            QList<LaunchHistory::Record> kept;
            for (const LaunchHistory::Record &record :
                 LaunchHistory::load(LaunchHistory::historyPath())) {
                if (!writtenTimes.contains(record.startedAt.toMSecsSinceEpoch())) kept.append(record);
            }
            LaunchHistory::save(LaunchHistory::historyPath(), kept);
        }
    }

    restoreSettings();
    check(AppPaths::minecraftDir() == originalDir, "T43.9 数据根目录换回来了");
}

