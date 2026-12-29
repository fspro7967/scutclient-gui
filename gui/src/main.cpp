// SPDX-License-Identifier: AGPL-3.0-or-later
// scutclient 图形前端入口。
//
// 命令行：
//   --screenshot <file.png>   加载界面约 1.5 秒后截图保存并退出（默认使用 offscreen 平台）
//   --page <N>                初始页面（设置根对象 currentPage）
//   --theme <light|dark>      本次运行覆盖主题（设置根对象 themeOverride，不保存）
//   --state <demo>            演示状态：offline/connecting/online/reconnecting/waiting/error/direct/nolink/
//                             nointernet/nointranet
//   --mock [scenario]         本次运行使用 mock_scutclient 假后端（不写入设置）

#include "appsettings.h"
#include "clientcontroller.h"
#include "interfacemodel.h"
#include "logmodel.h"
#include "trayicon.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QStandardPaths>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSocketNotifier>
#include <QTimer>

#include <csignal>
#include <type_traits>
#include <cstdio>
#include <sys/socket.h>
#include <unistd.h>

// QML_SINGLETON 若可默认构造，引擎会忽略 create() 自建实例，导致 QML 与 C++ 各用一份对象
static_assert(!std::is_default_constructible_v<LogModel>);
static_assert(!std::is_default_constructible_v<AppSettings>);
static_assert(!std::is_default_constructible_v<InterfaceModel>);
static_assert(!std::is_default_constructible_v<ClientController>);
static_assert(!std::is_default_constructible_v<TrayIcon>);

namespace {

struct Options
{
    QString screenshot;
    int page = -1;
    QString theme;
    QString demoState;
    bool mock = false;
    QString mockScenario;
    bool connect = false; // 截图模式下先发起连接
    int delayMs = 1500;   // 截图前等待
};

void printUsage()
{
    std::fprintf(stderr,
                 "Usage: scutclient-gui [--mock [scenario]] [--screenshot <file.png>] [--page N]\n"
                 "                      [--theme light|dark] [--state offline|connecting|online|reconnecting|waiting|error|direct|nolink|nointernet|nointranet]\n"
                 "                      [--connect] [--delay ms]\n");
}

// 解析命令行（--mock 的场景名是可选值，QCommandLineParser 不支持，故手写）
bool parseOptions(const QStringList &args, Options &o)
{
    for (qsizetype i = 1; i < args.size(); ++i) {
        const QString &a = args.at(i);
        auto value = [&](QString &out) {
            if (i + 1 >= args.size())
                return false;
            out = args.at(++i);
            return true;
        };
        QString v;
        if (a == QLatin1String("--screenshot")) {
            if (!value(o.screenshot))
                return false;
        } else if (a == QLatin1String("--page")) {
            bool ok = false;
            if (!value(v) || (o.page = v.toInt(&ok), !ok))
                return false;
        } else if (a == QLatin1String("--theme")) {
            if (!value(o.theme))
                return false;
        } else if (a == QLatin1String("--state")) {
            if (!value(o.demoState))
                return false;
        } else if (a == QLatin1String("--connect")) {
            o.connect = true;
        } else if (a == QLatin1String("--delay")) {
            bool ok = false;
            if (!value(v) || (o.delayMs = v.toInt(&ok), !ok) || o.delayMs < 0)
                return false;
        } else if (a == QLatin1String("--mock")) {
            o.mock = true;
            if (i + 1 < args.size() && !args.at(i + 1).startsWith(QLatin1Char('-')))
                o.mockScenario = args.at(++i);
        } else if (a.startsWith(QLatin1String("--mock="))) {
            o.mock = true;
            o.mockScenario = a.mid(7);
        } else if (a == QLatin1String("-h") || a == QLatin1String("--help")) {
            printUsage();
            std::exit(0);
        } else {
            std::fprintf(stderr, "Unknown argument: %s\n", qPrintable(a));
            return false;
        }
    }
    return true;
}

QString mockBackendPath()
{
#ifdef MOCK_SCUTCLIENT_PATH
    if (QFileInfo::exists(QStringLiteral(MOCK_SCUTCLIENT_PATH)))
        return QStringLiteral(MOCK_SCUTCLIENT_PATH);
#endif
    return QCoreApplication::applicationDirPath() + QStringLiteral("/mock_scutclient");
}

// SIGINT/SIGTERM → 通过 socketpair 通知事件循环，正常退出（从而让后端发送 Logoff）
int g_signalFds[2] = { -1, -1 };

void unixSignalHandler(int)
{
    const char c = 1;
    [[maybe_unused]] ssize_t n = ::write(g_signalFds[0], &c, 1);
}

void installSignalHandlers(QCoreApplication *app)
{
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, g_signalFds) != 0)
        return;
    auto *notifier = new QSocketNotifier(g_signalFds[1], QSocketNotifier::Read, app);
    QObject::connect(notifier, &QSocketNotifier::activated, app, [notifier] {
        notifier->setEnabled(false);
        char c;
        [[maybe_unused]] ssize_t n = ::read(g_signalFds[1], &c, 1);
        QCoreApplication::quit();
    });
    struct sigaction sa = {};
    sa.sa_handler = unixSignalHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    ::sigaction(SIGINT, &sa, nullptr);
    ::sigaction(SIGTERM, &sa, nullptr);
    ::sigaction(SIGHUP, &sa, nullptr); // 关闭启动它的终端时也要有序退出并下线
}

// 单实例的 socket 与锁文件放在用户私有的运行时目录（$XDG_RUNTIME_DIR，0700），而非共享的 /tmp
QString runtimeDir()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (dir.isEmpty())
        dir = QDir::tempPath();
    return dir;
}

QString instanceServerName()
{
    return runtimeDir() + QStringLiteral("/scutclient-gui-%1.sock").arg(::getuid());
}

} // namespace

int main(int argc, char *argv[])
{
    // 截图模式默认离屏渲染（显式设置的 QT_QPA_PLATFORM 优先）
    for (int i = 1; i < argc; ++i) {
        if (qstrcmp(argv[i], "--screenshot") == 0 && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
            qputenv("QT_QPA_PLATFORM", "offscreen");
    }

    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("scutclient"));
    QApplication::setApplicationName(QStringLiteral("scutclient-gui"));
    QApplication::setApplicationDisplayName(QStringLiteral("scutclient"));
    QApplication::setApplicationVersion(QStringLiteral(SCUTCLIENT_GUI_VERSION));
    QApplication::setDesktopFileName(QStringLiteral("scutclient-gui"));
    QApplication::setWindowIcon(TrayIcon::makeIcon(QColor(0x25, 0x63, 0xeb)));

    Options opt;
    if (!parseOptions(app.arguments(), opt)) {
        printUsage();
        return 2;
    }
    const bool screenshotMode = !opt.screenshot.isEmpty();

    // ---- 单实例：已有实例时让它显示窗口，然后退出 ----
    QLocalServer instanceServer;
    QLockFile instanceLock(runtimeDir() + QStringLiteral("/scutclient-gui-%1.lock").arg(::getuid()));
    if (!screenshotMode && !instanceLock.tryLock(0)) {
        // 锁被占用 → 已有实例（锁文件以 PID 判活，崩溃残留会被自动接管）
        QLocalSocket probe;
        probe.connectToServer(instanceServerName());
        if (probe.waitForConnected(500)) {
            probe.write("show\n");
            probe.flush();
            probe.waitForBytesWritten(500);
            probe.disconnectFromServer();
            std::fprintf(stderr, "scutclient-gui is already running; activated the existing window.\n");
            return 0;
        }
        std::fprintf(stderr, "scutclient-gui is already running (lock held), but it did not respond.\n");
        return 1;
    }
    if (!screenshotMode) {
        // 持有锁的才是主实例，此时残留的 socket 文件可以安全删除
        QLocalServer::removeServer(instanceServerName()); // 清理崩溃残留的 socket 文件
        instanceServer.setSocketOptions(QLocalServer::UserAccessOption);
        if (!instanceServer.listen(instanceServerName()))
            qWarning("single instance server: %s", qPrintable(instanceServer.errorString()));
    }

    QQuickStyle::setStyle(QStringLiteral("Basic"));

    // ---- 核心对象（QML 单例返回这些实例）----
    LogModel logModel(nullptr);
    AppSettings settings(nullptr);
    InterfaceModel interfaces(nullptr);
    ClientController client(&settings, &logModel);
    TrayIcon tray(&client);
    // 设置页网卡列表里的“已连接 / 未插网线”同步更新
    QObject::connect(&client, &ClientController::linkChanged, &interfaces, &InterfaceModel::refresh);

    if (opt.mock) {
        const QString mock = mockBackendPath();
        client.setBackendOverride(mock);
        client.setScenarioOverride(opt.mockScenario);
        if (!client.backendFound())
            qWarning("mock backend not found: %s", qPrintable(mock));
        logModel.appendGui(QStringLiteral("模拟模式：使用假后端 %1").arg(mock));
    }
    if (!opt.demoState.isEmpty() && !client.applyDemoState(opt.demoState))
        qWarning("unknown demo state: %s", qPrintable(opt.demoState));

    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("ScutClient", "Main");
    if (engine.rootObjects().isEmpty()) {
        std::fprintf(stderr, "Failed to load QML module ScutClient/Main\n");
        return 1;
    }
    QObject *root = engine.rootObjects().constFirst();
    auto *window = qobject_cast<QQuickWindow *>(root);

    if (opt.page >= 0 && !root->setProperty("currentPage", opt.page))
        qWarning("root object has no property currentPage");
    if (!opt.theme.isEmpty() && !root->setProperty("themeOverride", opt.theme))
        qWarning("root object has no property themeOverride");

    // ---- 截图模式 ----
    if (screenshotMode) {
        if (!window) {
            std::fprintf(stderr, "Root object is not a window; cannot take screenshot\n");
            return 1;
        }
        window->show();
        if (opt.connect)
            QTimer::singleShot(0, &client, &ClientController::autoStart);
        QObject::connect(&app, &QCoreApplication::aboutToQuit, &client, [&client] { client.shutdown(4000); });
        QTimer::singleShot(opt.delayMs, &app, [window, &opt] {
            const QImage img = window->grabWindow();
            if (img.isNull() || !img.save(opt.screenshot)) {
                std::fprintf(stderr, "Failed to save screenshot to %s\n", qPrintable(opt.screenshot));
                QCoreApplication::exit(1);
                return;
            }
            std::fprintf(stderr, "Screenshot saved to %s (%dx%d)\n", qPrintable(opt.screenshot),
                         img.width(), img.height());
            QCoreApplication::exit(0);
        });
        return app.exec();
    }

    // ---- 正常运行 ----
    installSignalHandlers(&app);
    tray.setWindow(window);
    tray.show();

    QObject::connect(&instanceServer, &QLocalServer::newConnection, &app, [&instanceServer, &tray] {
        while (QLocalSocket *s = instanceServer.nextPendingConnection()) {
            QObject::connect(s, &QLocalSocket::readyRead, s, [s, &tray] {
                if (s->readAll().contains("show"))
                    tray.showWindow();
            });
            QObject::connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
        }
    });

    // 有托盘时窗口隐藏（托盘单击、关闭到托盘）不应导致退出；
    // 真正的关闭由 Main.qml 的 onClosing 决定：最小化到托盘或 Qt.quit()
    if (tray.available() && window)
        QApplication::setQuitOnLastWindowClosed(false);

    // 退出前停止后端，确保发送 Logoff
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &client, [&client] { client.shutdown(4000); });

    if (settings.autoConnect() && opt.demoState.isEmpty())
        QTimer::singleShot(0, &client, &ClientController::autoStart);

    return app.exec();
}
