// SPDX-License-Identifier: AGPL-3.0-or-later
// ClientController 集成测试：用 mock_scutclient 假后端跑各场景，检查状态序列。
// 需要环境变量 SCUTCLIENT_MOCK_FAST=1、SCUTCLIENT_MOCK_HEARTBEAT=1 加速（CTest 已设置，本程序也会兜底设置）。
#include "appsettings.h"
#include "clientcontroller.h"
#include "logmodel.h"
#include "platform.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

#ifndef MOCK_SCUTCLIENT_PATH
#error "MOCK_SCUTCLIENT_PATH must be defined by the build system"
#endif

using State = ClientController::State;

namespace {

constexpr int StepTimeout = 20000; // 单步等待上限（毫秒）

QString stateName(int s)
{
    return QString::fromLatin1(QMetaEnum::fromType<ClientController::State>().valueToKey(s));
}

QString describe(const QList<int> &seq)
{
    QStringList names;
    for (int s : seq)
        names << stateName(s);
    return names.join(QStringLiteral(" → "));
}

// expected 是否按顺序（可不连续）出现在 seq 中
bool containsInOrder(const QList<int> &seq, const QList<int> &expected)
{
    qsizetype i = 0;
    for (int s : seq) {
        if (i < expected.size() && s == expected.at(i))
            ++i;
    }
    return i == expected.size();
}

} // namespace

class TestController : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void buildArguments();
    void formatDuration();
    void validationBlocksStart();
    void missingBackend();
    void backendFailsToStart();
    void partialLinesAndStderr();
    void unexpectedExit();

    void scenarioSuccess();
    void scenarioBadPassword();
    void scenarioNoResponse();
    void scenarioLinkDown();
    void scenarioNoPermission();
    void scenarioFlaky();
    void scenarioInUse();
    void scenarioNetTime();
    void standaloneLogoff();
    void logoffWhenGuiKilled();

    void curfewDisconnectsAndReconnects();
    void curfewStartWaitsAndCanBeCancelled();
    void curfewIgnoredForGraduate();
    void curfewSwitchIdentityWhileWaiting();
    void curfewRetriesAfterFailedResume();
    void curfewRetriesWhenServerStillRejects();
    void curfewKeepsFatalErrors();

    void autoIfaceSkipsUnusable();
    void autoIfaceAllSilentStaysOnBest();
    void autoIfaceAllUnusable();
    void autoIfaceNoCable();
    void autoIfaceKeepsAuthError();
    void autoIfaceStopWhileSwitching();
    void autoIfaceRetriesAfterCurfew();
    void manualIfaceNeverSwitches();

    void profileCampusFirst();
    void profileAlreadyActive();
    void profileDirectInternet();
    void profileDialsLast();
    void profileAllSilentRestoresOnStop();
    void profileActivationFails();
    void profileStopWhileActivating();
    void profileRestoresOtherNic();
    void profileNoDialAfterCurfew();
    void profileDirectDropped();
    void profileUntouchedWhenDisabled();

    void linkLostWhileOnline();
    void linkGlitchIgnored();
    void linkLostWhileDirect();
    void linkLostSeenByBackendFirst();
    void linkAdapterReset();
    void linkRetriesUntilNetworkReady();
    void linkWaitCanBeCancelled();
    void linkWaitYieldsToCurfew();

    void reachDegradesAndRecovers();
    void reachStopsWithLink();

    void connectAsksForPrivilege();
    void connectPrivilegeDenied();
    void connectPrivilegeCancelledByStop();
    void autoStartNeverAsksForPrivilege();

private:
    void setTime(int h, int m, int s = 0) { m_now = QDateTime(QDate(2026, 12, 16), QTime(h, m, s)); }
    void startScenario(const QString &scenario);
    QString writeScript(const QString &name, const QByteArray &body);
    void useNics(const QStringList &names);
    QString nicBackend();
    QStringList triedIfaces() const;
    void useLink();
    void useFakePing();
    void useFakePkexec(int exitCode);
    void useFakeNetwork(const QStringList &nics, const QStringList &campus);
    void touchFlag(const QString &name) { writeScript(QStringLiteral("net-") + name, "1"); }
    QStringList netCommands() const;
    int countMessages(const QString &text) const;

    QTemporaryDir m_tmp;
    std::unique_ptr<LogModel> m_log;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<ClientController> m_client;
    QList<int> m_states;
    QByteArray m_path = qgetenv("PATH");
    QDateTime m_now; // 控制器看到的时间
    bool m_linkUp = true; // 网线是否插好（所有网卡）
};

void TestController::initTestCase()
{
    QVERIFY(m_tmp.isValid());
    // 不污染用户的真实配置
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_tmp.filePath(QStringLiteral("config")));
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_tmp.filePath(QStringLiteral("config")));
    if (qEnvironmentVariableIsEmpty("SCUTCLIENT_MOCK_FAST"))
        qputenv("SCUTCLIENT_MOCK_FAST", "1");
    if (qEnvironmentVariableIsEmpty("SCUTCLIENT_MOCK_HEARTBEAT"))
        qputenv("SCUTCLIENT_MOCK_HEARTBEAT", "1");
    QVERIFY2(QFile::exists(QStringLiteral(MOCK_SCUTCLIENT_PATH)), MOCK_SCUTCLIENT_PATH);
}

void TestController::init()
{
#ifdef Q_OS_WIN
    // 这些用例靠 sh 脚本冒充后端或系统命令；profile*、linkLostWhileDirect 和授权用例测的本来就是
    // NetworkManager 与 pkexec，Windows 上没有对应功能
    static const QSet<QByteArray> needShell = {
        "partialLinesAndStderr", "unexpectedExit", "curfewRetriesWhenServerStillRejects",
        "autoIfaceSkipsUnusable", "autoIfaceAllSilentStaysOnBest", "autoIfaceAllUnusable", "autoIfaceNoCable",
        "autoIfaceKeepsAuthError", "autoIfaceStopWhileSwitching", "autoIfaceRetriesAfterCurfew",
        "manualIfaceNeverSwitches", "profileCampusFirst", "profileAlreadyActive", "profileDirectInternet",
        "profileDialsLast", "profileAllSilentRestoresOnStop", "profileActivationFails",
        "profileStopWhileActivating", "profileRestoresOtherNic", "profileNoDialAfterCurfew",
        "profileDirectDropped", "profileUntouchedWhenDisabled", "linkLostWhileOnline", "linkGlitchIgnored",
        "linkLostWhileDirect", "linkLostSeenByBackendFirst", "linkAdapterReset", "linkRetriesUntilNetworkReady",
        "linkWaitCanBeCancelled", "linkWaitYieldsToCurfew", "reachDegradesAndRecovers", "reachStopsWithLink",
        "connectAsksForPrivilege", "connectPrivilegeDenied", "connectPrivilegeCancelledByStop",
        "autoStartNeverAsksForPrivilege",
    };
    if (needShell.contains(QTest::currentTestFunction()))
        QSKIP("needs /bin/sh, NetworkManager or pkexec");
#endif
    m_log = std::make_unique<LogModel>(nullptr);
    m_settings = std::make_unique<AppSettings>(nullptr);
    m_settings->setUsername(QStringLiteral("test"));
    m_settings->setPassword(QStringLiteral("test123"));
    m_settings->setIface(QStringLiteral("eth0"));
    m_settings->setAutoIface(false);
    m_settings->setAutoProfile(false); // 默认不查询也不改动本机网络
    m_settings->setProfile(QString());
    m_settings->setBackendPath(QString());
    m_settings->resetAdvanced();
    m_settings->setIdentity(QStringLiteral("graduate"));
    m_settings->setMockScenario(QStringLiteral("success"));

    m_client = std::make_unique<ClientController>(m_settings.get(), m_log.get());
    // 默认视为已有权限，测试绝不弹出真实的授权窗口
    m_client->setPrivilegeCheck([](const QString &) { return true; });
    m_client->setBackendOverride(QStringLiteral(MOCK_SCUTCLIENT_PATH));
    setTime(12, 0);
    m_client->setClock([this] { return m_now; });
    m_linkUp = true;
    m_client->setLinkProbe([this](const QString &) { return m_linkUp; }, 100); // 不看本机真实网卡
    m_client->reachMonitor()->setProbe({}, 0, 0); // 默认不 ping
    m_states.clear();
    m_states << m_client->state();
    connect(m_client.get(), &ClientController::stateChanged, this,
            [this] { m_states << m_client->state(); });
}

void TestController::cleanup()
{
    if (m_client)
        m_client->shutdown(4000);
    m_client.reset();
    m_settings.reset();
    m_log.reset();
    qputenv("PATH", m_path);
}

void TestController::startScenario(const QString &scenario)
{
    m_settings->setMockScenario(scenario);
    QVERIFY(m_client->backendFound());
    QVERIFY(m_client->backendIsMock());
    QVERIFY(m_client->hasPrivilege());
    m_client->start();
    QCOMPARE(m_client->state(), State::Starting);
    QVERIFY(m_client->busy());
}

QString TestController::writeScript(const QString &name, const QByteArray &body)
{
    const QString path = m_tmp.filePath(name);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return {};
    f.write("#!/bin/sh\n" + body);
    f.close();
    f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return path;
}

int TestController::countMessages(const QString &text) const
{
    int n = 0;
    for (const LogModel::Entry &e : m_log->entries())
        n += e.message.contains(text) ? 1 : 0;
    return n;
}

// ---------------------------------------------------------------- 不依赖 mock 的部分

void TestController::buildArguments()
{
    QStringList args = m_client->buildArguments(QStringLiteral("eth0"));
    QVERIFY(args.contains(QStringLiteral("--username")));
    // 密码经环境变量传递，绝不能出现在命令行（ps 可见）
    QVERIFY(!args.contains(QStringLiteral("--password")));
    QVERIFY(!args.contains(QStringLiteral("test123")));
    QCOMPARE(args.at(args.indexOf(QStringLiteral("--iface")) + 1), QStringLiteral("eth0"));
    QCOMPARE(args.at(args.indexOf(QStringLiteral("--udp-server")) + 1), AppSettings::defaultUdpServer());
    QVERIFY(!args.contains(QStringLiteral("--net-time")));
    for (const QString &a : args)
        QVERIFY2(!a.startsWith(QStringLiteral("--debug")), "debug level 2 is the default and must not be passed");

    m_settings->setDebugLevel(3);
    m_settings->setNetTime(QStringLiteral("6:10"));
    m_settings->setOnlineHook(QStringLiteral("echo up"));
    args = m_client->buildArguments(QStringLiteral("eth0"));
    QVERIFY(args.contains(QStringLiteral("--debug=3")));
    QCOMPARE(args.at(args.indexOf(QStringLiteral("--net-time")) + 1), QStringLiteral("6:10"));
    QCOMPARE(args.at(args.indexOf(QStringLiteral("--online-hook")) + 1), QStringLiteral("echo up"));

    // 低于 INF 的级别会让状态机收不到关键日志，不传给后端
    m_settings->setDebugLevel(0);
    for (const QString &a : m_client->buildArguments(QStringLiteral("eth0")))
        QVERIFY(!a.startsWith(QStringLiteral("--debug")));
}

void TestController::formatDuration()
{
    QCOMPARE(m_client->formatDuration(0), QStringLiteral("00:00"));
    QCOMPARE(m_client->formatDuration(123), QStringLiteral("02:03"));
    QCOMPARE(m_client->formatDuration(3723), QStringLiteral("1:02:03"));
    QCOMPARE(m_client->formatDuration(90061), QStringLiteral("1 天 01:01:01"));
}

void TestController::validationBlocksStart()
{
    m_settings->setPassword(QString());
    m_client->start();
    QCOMPARE(m_client->state(), State::Error);
    QCOMPARE(m_client->errorKind(), int(ClientController::AuthError));
    QVERIFY(m_client->errorText().contains(QStringLiteral("密码")));
    QVERIFY(!m_client->running());

    // 空闲时 stop() 清除错误并回到 Offline
    m_client->stop();
    QCOMPARE(m_client->state(), State::Offline);
    QCOMPARE(m_client->errorKind(), 0);
}

void TestController::missingBackend()
{
    m_client->setBackendOverride(m_tmp.filePath(QStringLiteral("does-not-exist/scutclient")));
    QVERIFY(!m_client->backendFound());
    QVERIFY(m_client->backendPath().isEmpty());
    QVERIFY(!m_client->hasPrivilege());
    m_client->start();
    QCOMPARE(m_client->state(), State::Error);
    QCOMPARE(m_client->errorKind(), int(ClientController::BackendMissingError));
    QVERIFY(!m_client->running());
}

void TestController::backendFailsToStart()
{
    // 可执行但解释器不存在 → execve 失败 → QProcess::FailedToStart
    const QString path = m_tmp.filePath(Platform::executableName(QStringLiteral("broken_backend")));
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("#!/nonexistent/interpreter\n");
    }
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    m_client->setBackendOverride(path);
    QVERIFY(m_client->backendFound());
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Error, 5000);
    QCOMPARE(m_client->errorKind(), int(ClientController::BackendMissingError));
    QVERIFY(!m_client->running());
    QVERIFY(!m_client->busy());
}

void TestController::partialLinesAndStderr()
{
    // 一行分两次写出；stderr 的非格式化行记为 ERROR；文件名含 mock → 视为假后端
    const QString path = writeScript(QStringLiteral("mock_partial.sh"), R"(
printf '[2026-12-11 20:01:02][INIT ][INF]:[IP: 10.9.0.2]\n[2026-12-11 20:01:02][8021X][INF]:[Client: Multcast Start.]\n[2026-12-11 20:01:02][8021X][INF]:[Server: Su'
sleep 0.3
printf 'ccess.]\n'
echo "something went wrong: Bad thing" >&2
trap 'printf "[2026-12-11 20:01:03][ALL  ][INF]:[Exiting...]\n[2026-12-11 20:01:03][8021X][INF]:[Logged off.]\n"; exit 0' TERM
while true; do sleep 0.1; done
)");
    QVERIFY(!path.isEmpty());
    m_client->setBackendOverride(path);
    QVERIFY(m_client->backendIsMock());
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, 5000);
    QCOMPARE(m_client->localIp(), QStringLiteral("10.9.0.2"));
    QCOMPARE(countMessages(QStringLiteral("Server: Success.")), 1);
    QCOMPARE(countMessages(QStringLiteral("ccess.")), 1); // 没有被拆成两条
    QTRY_VERIFY_WITH_TIMEOUT(countMessages(QStringLiteral("something went wrong")) == 1, 5000);
    for (const LogModel::Entry &e : m_log->entries()) {
        if (e.message.contains(QStringLiteral("something went wrong"))) {
            QCOMPARE(e.category, QStringLiteral("RAW"));
            QCOMPARE(e.level, int(LogParser::LevelError));
        }
    }
    QVERIFY(containsInOrder(m_states, { State::Starting, State::Connecting, State::Online }));

    m_client->stop();
    QCOMPARE(m_client->state(), State::Stopping);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Offline, 8000);
    QVERIFY(m_log->containsMessage(QStringLiteral("Logged off.")));
}

void TestController::unexpectedExit()
{
    // 非 0 退出码 + 最后一行没有换行
    const QString path = writeScript(QStringLiteral("fake_exit.sh"), R"(
printf '[2026-12-11 20:01:02][8021X][INF]:[Client: Multcast Start.]\n[2026-12-11 20:01:02][ALL  ][ERROR]:[Exit.]'
exit 3
)");
    m_client->setBackendOverride(path);
    QSignalSpy notifySpy(m_client.get(), &ClientController::notify);
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Error, 5000);
    QCOMPARE(m_client->errorKind(), int(ClientController::OtherError));
    QVERIFY2(m_client->errorText().contains(QStringLiteral("代码 3")), qPrintable(m_client->errorText()));
    QVERIFY(m_log->containsMessage(QStringLiteral("Exit."))); // 残留半行被处理
    QVERIFY(!m_client->running());
    QCOMPARE(notifySpy.count(), 1);
}

// ---------------------------------------------------------------- mock 场景

void TestController::scenarioSuccess()
{
    QSignalSpy notifySpy(m_client.get(), &ClientController::notify);
    QSignalSpy runningSpy(m_client.get(), &ClientController::runningChanged);
    startScenario(QStringLiteral("success"));
    QTRY_VERIFY_WITH_TIMEOUT(m_client->running(), 5000);

    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QVERIFY2(containsInOrder(m_states, { State::Offline, State::Starting, State::Connecting,
                                         State::Authenticating, State::Online }),
             qPrintable(describe(m_states)));
    QVERIFY(!m_client->busy());
    QCOMPARE(m_client->errorKind(), 0);
    QVERIFY(!m_client->localIp().isEmpty());
    QVERIFY(!m_client->mac().isEmpty());
    QVERIFY(!notifySpy.isEmpty());
    QCOMPARE(notifySpy.first().at(0).toString(), QStringLiteral("已连接校园网"));

    // 心跳计数增长、在线时长递增
    QTRY_VERIFY_WITH_TIMEOUT(m_client->heartbeatCount() >= 2, StepTimeout);
    QVERIFY(m_client->lastHeartbeat().isValid());
    QTRY_VERIFY_WITH_TIMEOUT(m_client->onlineSeconds() >= 1, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->serverMessage(), QStringLiteral("欢迎使用校园网"), StepTimeout);
    QCOMPARE(m_client->state(), State::Online);
    QVERIFY(m_log->totalCount() > 10);

    const int loggedOffBefore = countMessages(QStringLiteral("Logged off."));
    m_client->stop();
    QCOMPARE(m_client->state(), State::Stopping);
    QVERIFY(m_client->busy());
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Offline, 8000);
    QVERIFY(!m_client->running());
    QVERIFY(!m_client->busy());
    QCOMPARE(m_client->errorKind(), 0);
    QCOMPARE(m_client->onlineSeconds(), 0);
    QVERIFY2(countMessages(QStringLiteral("Logged off.")) > loggedOffBefore, "stop() must make the backend log off");
    QVERIFY(m_log->containsMessage(QStringLiteral("Exiting...")));
    QVERIFY(containsInOrder(m_states, { State::Online, State::Stopping, State::Offline }));
}

void TestController::scenarioBadPassword()
{
    QSignalSpy notifySpy(m_client.get(), &ClientController::notify);
    startScenario(QStringLiteral("bad_password"));
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Error, StepTimeout);
    QVERIFY2(containsInOrder(m_states, { State::Starting, State::Connecting, State::Authenticating, State::Error }),
             qPrintable(describe(m_states)));
    QVERIFY(!m_states.contains(State::Online));
    QCOMPARE(m_client->errorKind(), int(ClientController::AuthError));
    QVERIFY2(m_client->errorText().contains(QStringLiteral("用户名或密码错误")), qPrintable(m_client->errorText()));
    QVERIFY(!m_client->running());
    bool notified = false;
    for (const auto &args : notifySpy)
        notified |= args.at(0).toString() == QStringLiteral("认证失败");
    QVERIFY(notified);
}

void TestController::scenarioNoResponse()
{
    startScenario(QStringLiteral("no_response"));
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Reconnecting, StepTimeout);
    QCOMPARE(m_client->errorKind(), int(ClientController::NoResponseError));
    QTRY_VERIFY_WITH_TIMEOUT(m_client->retryCount() >= 2, StepTimeout);
    QVERIFY2(containsInOrder(m_states, { State::Starting, State::Connecting, State::Reconnecting,
                                         State::Connecting, State::Reconnecting }),
             qPrintable(describe(m_states)));
    QVERIFY(!m_states.contains(State::Online));
    QVERIFY(m_client->running());

    m_client->stop();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Offline, 8000);
    QCOMPARE(m_client->errorKind(), 0);
}

void TestController::scenarioLinkDown()
{
    startScenario(QStringLiteral("link_down"));
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Error, StepTimeout);
    QVERIFY2(containsInOrder(m_states, { State::Starting, State::Error }), qPrintable(describe(m_states)));
    QCOMPARE(m_client->errorKind(), int(ClientController::LinkError));
    QVERIFY(!m_client->running());
}

void TestController::scenarioNoPermission()
{
    startScenario(QStringLiteral("no_permission"));
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Error, StepTimeout);
    QVERIFY2(containsInOrder(m_states, { State::Starting, State::Error }), qPrintable(describe(m_states)));
    QCOMPARE(m_client->errorKind(), int(ClientController::PermissionError));
    QVERIFY(m_client->errorText().contains(QStringLiteral("权限")));
    QVERIFY(!m_client->running());
}

void TestController::scenarioFlaky()
{
    QSignalSpy notifySpy(m_client.get(), &ClientController::notify);
    startScenario(QStringLiteral("flaky"));
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    // 掉线→重连→再次上线可能很快，按记录的状态序列判断而不是轮询当前状态
    QTRY_VERIFY2_WITH_TIMEOUT(containsInOrder(m_states, { State::Starting, State::Connecting, State::Online,
                                                          State::Reconnecting, State::Online }),
                              qPrintable(describe(m_states)), 3 * StepTimeout);
    QCOMPARE(m_client->state(), State::Online);
    QVERIFY(m_client->retryCount() >= 1);
    bool dropNotified = false;
    for (const auto &args : notifySpy)
        dropNotified |= args.at(0).toString() == QStringLiteral("网络连接中断");
    QVERIFY(dropNotified);

    m_client->stop();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Offline, 8000);
}

void TestController::scenarioInUse()
{
    startScenario(QStringLiteral("in_use"));
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Error, StepTimeout);
    QVERIFY2(containsInOrder(m_states, { State::Starting, State::Error }), qPrintable(describe(m_states)));
    QVERIFY(!m_states.contains(State::Online));
    QCOMPARE(m_client->errorKind(), int(ClientController::AuthError));
    QVERIFY2(m_client->errorText().contains(QStringLiteral("账号已在别处登录")), qPrintable(m_client->errorText()));
}

void TestController::scenarioNetTime()
{
    startScenario(QStringLiteral("net_time"));
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Waiting, StepTimeout);
    QCOMPARE(m_client->waitUntil(), QStringLiteral("06:10"));
    QCOMPARE(m_client->errorKind(), 0); // 时段等待不算错误
    QVERIFY(m_client->detailText().contains(QStringLiteral("06:10")));
    QVERIFY(m_client->running());

    m_client->stop();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Offline, 8000);
    QVERIFY(m_client->waitUntil().isEmpty());
}

void TestController::standaloneLogoff()
{
    QVERIFY(!m_client->running());
    m_client->logoff();
    QVERIFY(m_client->busy());
    QTRY_VERIFY_WITH_TIMEOUT(!m_client->busy(), StepTimeout);
    QVERIFY(m_log->containsMessage(QStringLiteral("下线请求已发送")));
    QVERIFY(m_log->containsMessage(QStringLiteral("Logged off.")));
    QCOMPARE(m_client->state(), State::Offline);
}

// ---------------------------------------------------------------- 本科生断网时段

void TestController::curfewDisconnectsAndReconnects()
{
    const QString marker = m_tmp.filePath(QStringLiteral("hook-ran"));
    m_settings->setIdentity(QStringLiteral("undergraduate"));
    m_settings->setOfflineHook(QStringLiteral("echo x >> \"%1\"").arg(QDir::toNativeSeparators(marker)));
    setTime(23, 59, 59);
    startScenario(QStringLiteral("success"));
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QTest::qWait(1500);
    QCOMPARE(m_client->state(), State::Online); // 0:00 之前不动

    setTime(0, 0);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Waiting, 8000);
    QVERIFY2(containsInOrder(m_states, { State::Online, State::Stopping, State::Waiting }), qPrintable(describe(m_states)));
    QVERIFY(m_log->containsMessage(QStringLiteral("Logged off.")));
    QCOMPARE(m_client->waitUntil(), QStringLiteral("06:00"));
    QCOMPARE(m_client->errorKind(), 0);
    QVERIFY(m_client->running()); // 界面上可以取消
    QVERIFY(!m_client->busy());
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(marker), 5000);

    setTime(5, 59, 59);
    QTest::qWait(1500);
    QCOMPARE(m_client->state(), State::Waiting);

    setTime(6, 0);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QVERIFY(m_client->waitUntil().isEmpty());

    // 第二天同样生效
    setTime(0, 0);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Waiting, 8000);
    setTime(6, 0);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
}

void TestController::curfewStartWaitsAndCanBeCancelled()
{
    m_settings->setIdentity(QStringLiteral("undergraduate"));
    setTime(3, 0);
    m_client->start();
    QCOMPARE(m_client->state(), State::Waiting);
    QVERIFY(!m_states.contains(State::Starting));

    m_client->toggle(); // “断开连接”
    QCOMPARE(m_client->state(), State::Offline);
    QVERIFY(!m_client->running());
    setTime(6, 0);
    QTest::qWait(1500);
    QCOMPARE(m_client->state(), State::Offline); // 用户取消后不再自动重连
}

void TestController::curfewIgnoredForGraduate()
{
    setTime(0, 30);
    startScenario(QStringLiteral("success"));
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QTest::qWait(1500);
    QCOMPARE(m_client->state(), State::Online);
}

void TestController::curfewSwitchIdentityWhileWaiting()
{
    m_settings->setIdentity(QStringLiteral("undergraduate"));
    setTime(3, 0);
    m_client->start();
    QCOMPARE(m_client->state(), State::Waiting);
    m_settings->setIdentity(QStringLiteral("graduate"));
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    m_settings->setIdentity(QStringLiteral("undergraduate"));
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Waiting, 8000);
}

void TestController::curfewRetriesAfterFailedResume()
{
    m_settings->setIdentity(QStringLiteral("undergraduate"));
    m_settings->setMockScenario(QStringLiteral("link_down"));
    setTime(5, 0);
    m_client->start();
    setTime(6, 0);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->waitUntil(), QStringLiteral("06:01"), StepTimeout);
    QCOMPARE(m_client->state(), State::Waiting);
    QVERIFY(!m_states.contains(State::Error));

    m_settings->setMockScenario(QStringLiteral("success"));
    setTime(6, 1);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
}

void TestController::curfewRetriesWhenServerStillRejects()
{
    // 本机时钟比服务器慢：0:00 前就被拒绝，随后进入正常的断网等待
    const QString path = writeScript(QStringLiteral("mock_reject.sh"), R"(
echo '[2026-12-16 23:59:30][8021X][ERROR]:[Server: Authentication failed: You are not allowed to access the internet now.]'
echo '[2026-12-16 23:59:30][ALL  ][ERROR]:[Exit.]'
)");
    m_client->setBackendOverride(path);
    QSignalSpy notifySpy(m_client.get(), &ClientController::notify);
    m_settings->setIdentity(QStringLiteral("undergraduate"));
    setTime(23, 58, 30);
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->waitUntil(), QStringLiteral("23:59"), 5000);
    QCOMPARE(m_client->state(), State::Waiting);
    QCOMPARE(notifySpy.count(), 0);
    setTime(0, 0);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->waitUntil(), QStringLiteral("06:00"), 5000);
}

void TestController::curfewKeepsFatalErrors()
{
    // 密码错误不应被自动重试
    m_settings->setIdentity(QStringLiteral("undergraduate"));
    m_settings->setMockScenario(QStringLiteral("bad_password"));
    setTime(5, 0);
    m_client->start();
    setTime(6, 0);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Error, StepTimeout);
    QCOMPARE(m_client->errorKind(), int(ClientController::AuthError));
    setTime(0, 0);
    QTest::qWait(1500);
    QCOMPARE(m_client->state(), State::Error);
}

// ---------------------------------------------------------------- 自动识别网卡

// 模拟本机有这些已插网线的物理网卡，按给定顺序优先
void TestController::useNics(const QStringList &names)
{
    QList<NicSelector::Nic> nics;
    for (const QString &name : names) {
        NicSelector::Nic n;
        n.name = name;
        n.mac = QStringLiteral("00:16:3e:00:00:01");
        n.ipv4 = QStringLiteral("10.0.0.2");
        n.isRunning = true;
        nics << n;
    }
    m_client->setNicProbe([nics] { return nics; });
    m_settings->setAutoIface(true);
}

// 行为由网卡名决定的假后端：nolink* 未插网线，silent* 无响应，badpw* 密码错误，其余成功。
// 文件名含 mock，因此视为具备权限
QString TestController::nicBackend()
{
    return writeScript(QStringLiteral("mock_nics.sh"), R"(
while [ $# -gt 0 ]; do [ "$1" = --iface ] && nic=$2; shift; done
say() { echo "[2026-12-16 12:00:00][$1][$2]:[$3]"; }
trap 'say "ALL  " INF Exiting...; exit 0' TERM
case $nic in
nolink*) say "INIT " ERROR "$nic link down. Please check it."; say 8021X ERROR "Unable to initialize 802.1x socket."; exit 1;;
esac
say "INIT " INF "$nic link up."
say 8021X INF "Client: Multcast Start."
case $nic in
silent*) say 8021X ERROR "Error! No Response"; say "ALL  " INF "Retry in 1 secs.";;
badpw*) say 8021X INF "Received the first request."
    say 8021X ERROR "Server: Authentication failed: Username or password invalid."; say "ALL  " ERROR Exit.; exit 0;;
*) say 8021X INF "Received the first request."; say 8021X INF "Server: Success.";;
esac
while true; do sleep 0.05; done
)");
}

QStringList TestController::triedIfaces() const
{
    static const QRegularExpression re(QStringLiteral("^启动后端.*--iface (\\S+)"));
    QStringList names;
    for (const LogModel::Entry &e : m_log->entries()) {
        if (const auto m = re.match(e.message); m.hasMatch())
            names << m.captured(1);
    }
    return names;
}

void TestController::autoIfaceSkipsUnusable()
{
    m_client->setBackendOverride(nicBackend());
    useNics({ QStringLiteral("nolink0"), QStringLiteral("silent0"), QStringLiteral("good0"), QStringLiteral("good1") });
    QSignalSpy notifySpy(m_client.get(), &ClientController::notify);
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QCOMPARE(triedIfaces(), QStringList({ "nolink0", "silent0", "good0" }));
    QCOMPARE(m_client->activeIface(), QStringLiteral("good0"));
    QCOMPARE(m_settings->iface(), QStringLiteral("good0")); // 记住，下次优先
    QCOMPARE(m_client->errorKind(), 0);
    QVERIFY2(!m_states.contains(State::Error), qPrintable(describe(m_states)));
    QCOMPARE(notifySpy.count(), 1); // 换网卡的过程不打扰用户，只有上线通知

    // 下次连接直接用成功过的网卡
    m_client->stop();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Offline, 8000);
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QCOMPARE(triedIfaces().size(), 4);
    QCOMPARE(triedIfaces().constLast(), QStringLiteral("good0"));
}

void TestController::autoIfaceAllSilentStaysOnBest()
{
    m_client->setBackendOverride(nicBackend());
    useNics({ QStringLiteral("silent0"), QStringLiteral("silent1") });
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->retryCount(), 1, StepTimeout);
    QCOMPARE(triedIfaces(), QStringList({ "silent0", "silent1", "silent0" }));
    QCOMPARE(m_client->state(), State::Reconnecting);
    QCOMPARE(m_client->errorKind(), int(ClientController::NoResponseError));
    QTest::qWait(500);
    QCOMPARE(triedIfaces().size(), 3); // 不会无限轮换
    QCOMPARE(m_settings->iface(), QStringLiteral("eth0"));
}

void TestController::autoIfaceAllUnusable()
{
    m_client->setBackendOverride(nicBackend());
    useNics({ QStringLiteral("nolink0"), QStringLiteral("nolink1") });
    QSignalSpy notifySpy(m_client.get(), &ClientController::notify);
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Error, StepTimeout);
    QCOMPARE(triedIfaces(), QStringList({ "nolink0", "nolink1" }));
    QCOMPARE(m_client->errorKind(), int(ClientController::LinkError));
    QVERIFY2(m_client->errorText().contains(QStringLiteral("nolink0")), qPrintable(m_client->errorText()));
    QCOMPARE(notifySpy.count(), 1);
}

void TestController::autoIfaceNoCable()
{
    m_client->setBackendOverride(writeScript(QStringLiteral("scutclient_unused.sh"), "exit 0\n"));
    useNics({});
    m_client->start();
    QCOMPARE(m_client->state(), State::Error);
    QCOMPARE(m_client->errorKind(), int(ClientController::LinkError));
    QVERIFY(triedIfaces().isEmpty());
    QVERIFY(!m_client->running());
}

void TestController::autoIfaceKeepsAuthError()
{
    // 交换机已响应说明网卡选对了，密码错误不能再换网卡重试
    m_client->setBackendOverride(nicBackend());
    useNics({ QStringLiteral("badpw0"), QStringLiteral("good0") });
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Error, StepTimeout);
    QCOMPARE(m_client->errorKind(), int(ClientController::AuthError));
    QCOMPARE(triedIfaces(), QStringList({ "badpw0" }));
}

void TestController::autoIfaceStopWhileSwitching()
{
    m_client->setBackendOverride(nicBackend());
    useNics({ QStringLiteral("silent0"), QStringLiteral("good0") });
    // 在决定换网卡的那一刻点“断开”
    connect(m_client.get(), &ClientController::detailTextChanged, this, [this] {
        if (m_client->detailText().contains(QStringLiteral("正在改用")))
            QMetaObject::invokeMethod(m_client.get(), &ClientController::stop, Qt::QueuedConnection);
    });
    m_client->start();
    QTRY_VERIFY_WITH_TIMEOUT(m_states.contains(State::Stopping), StepTimeout);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Offline, 8000);
    QTest::qWait(300);
    QCOMPARE(triedIfaces(), QStringList({ "silent0" }));
    QCOMPARE(m_client->state(), State::Offline);
}

void TestController::autoIfaceRetriesAfterCurfew()
{
    // 6:00 时网线还没恢复：稍后重新识别
    m_client->setBackendOverride(nicBackend());
    useNics({ QStringLiteral("nolink0") });
    m_settings->setIdentity(QStringLiteral("undergraduate"));
    setTime(5, 0);
    m_client->start();
    setTime(6, 0);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->waitUntil(), QStringLiteral("06:01"), StepTimeout);
    useNics({ QStringLiteral("good0") });
    setTime(6, 1);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QCOMPARE(m_client->activeIface(), QStringLiteral("good0"));
}

void TestController::manualIfaceNeverSwitches()
{
    m_client->setBackendOverride(nicBackend());
    useNics({ QStringLiteral("good0"), QStringLiteral("good1") });
    m_settings->setAutoIface(false);
    m_settings->setIface(QStringLiteral("silent0"));
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->retryCount(), 1, StepTimeout);
    QCOMPARE(triedIfaces(), QStringList({ "silent0" }));
}

// ---------------------------------------------------------------- 自动切换网络配置

// PATH 最前面放一个假 nmcli，配置与用户常见情形一致：宿舍静态 IP、DHCP、另一处的静态 IP、拨号。
// campus 里的“网卡/配置”有交换机响应；标记文件 net-full / net-fail-<uuid> / net-slow / net-nopppoe / net-dropped 改变行为
void TestController::useFakeNetwork(const QStringList &nics, const QStringList &campus)
{
    const QString dir = m_tmp.path();
    for (const QString &f : QDir(dir).entryList({ QStringLiteral("net-*") }, QDir::Files))
        QFile::remove(dir + QLatin1Char('/') + f);

    QByteArray devices;
    for (const QString &nic : nics)
        devices += "echo GENERAL.DEVICE:" + nic.toUtf8() + "; echo GENERAL.CON-UUID:$(cat \"$D/net-cur-" + nic.toUtf8()
            + "\" 2>/dev/null)\n"
              "echo 'CONNECTIONS.AVAILABLE-CONNECTIONS[1]:u-ppp | 宽带拨号'\n"
              "echo 'CONNECTIONS.AVAILABLE-CONNECTIONS[2]:u-dhcp | GeneralDHCP'\n"
              "echo 'CONNECTIONS.AVAILABLE-CONNECTIONS[3]:u-office | Office'\n"
              "echo 'CONNECTIONS.AVAILABLE-CONNECTIONS[4]:u-dorm | SCUT_STU_DORM'\necho\n";
    QVERIFY(!writeScript(QStringLiteral("nmcli"), "D='" + dir.toUtf8() + R"sh('
prof() { echo "connection.id:$2"; echo "connection.uuid:$1"; echo "connection.type:$3"; echo connection.timestamp:0
  echo 802-3-ethernet.mac-address:; echo "ipv4.method:$4"; echo "ipv4.addresses:$5"; echo "ipv4.dns:$6"; echo; }
case "$*" in
*GENERAL.DEVICE*) )sh" + devices + R"sh( ;;
*connection.id*) prof u-dhcp GeneralDHCP 802-3-ethernet auto; prof u-office Office 802-3-ethernet manual 192.168.9.9/24 8.8.8.8
  prof u-dorm SCUT_STU_DORM 802-3-ethernet manual 10.0.0.8/23 202.38.193.33,202.112.17.33; prof u-ppp 宽带拨号 pppoe auto ;;
*IP4-CONNECTIVITY*) [ -e "$D/net-full" ] && echo "GENERAL.IP4-CONNECTIVITY:4 (full)" || echo "GENERAL.IP4-CONNECTIVITY:3 (limited)" ;;
*GENERAL.STATE*) [ -e "$D/net-dropped" ] || { echo GENERAL.STATE:activated; echo "IP4.ADDRESS[1]:192.168.1.7/24"; } ;;
*"connection up"*) echo "up $6 $8" >> "$D/net-log"
  [ "$2" != 0 ] && [ -e "$D/net-slow" ] && exec sleep 5
  if [ -e "$D/net-fail-$6" ]; then rm -f "$D/net-cur-$8"; echo "Error: activation failed"; exit 4; fi
  echo "$6" > "$D/net-cur-$8" ;;
*"connection down"*) echo "down $6" >> "$D/net-log" ;;
esac
)sh").isEmpty());
    qputenv("PATH", dir.toLocal8Bit() + ':' + m_path);

    m_client->setBackendOverride(writeScript(QStringLiteral("scutclient_net.sh"), "D='" + dir.toUtf8() + "'\nOK=' "
        + campus.join(QLatin1Char(' ')).toUtf8() + R"sh( '
while [ $# -gt 0 ]; do [ "$1" = --iface ] && nic=$2; shift; done
say() { echo "[2026-12-16 12:00:00][$1][$2]:[$3]"; }
trap 'say "ALL  " INF Exiting...; exit 0' TERM
say 8021X INF "Client: Multcast Start."
case "$OK" in
*" $nic/$(cat "$D/net-cur-$nic" 2>/dev/null) "*) say 8021X INF "Received the first request."; say 8021X INF "Server: Success." ;;
*) say 8021X ERROR "Error! No Response"; say "ALL  " INF "Retry in 1 secs." ;;
esac
while true; do sleep 0.05; done
)sh"));
    useNics(nics);
    m_settings->setAutoProfile(true);
}

QStringList TestController::netCommands() const
{
    QFile f(m_tmp.filePath(QStringLiteral("net-log")));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

void TestController::profileCampusFirst()
{
    useFakeNetwork({ QStringLiteral("nic0") }, { QStringLiteral("nic0/u-dorm") });
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QCOMPARE(netCommands(), QStringList({ "up u-dorm nic0" }));
    QCOMPARE(m_client->activeProfile(), QStringLiteral("SCUT_STU_DORM"));
    QCOMPARE(m_settings->profile(), QStringLiteral("u-dorm"));

    // 认证成功过的网络，断开后保留配置
    m_client->stop();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Offline, 8000);
    QTest::qWait(200);
    QCOMPARE(netCommands().size(), 1);
}

void TestController::profileAlreadyActive()
{
    useFakeNetwork({ QStringLiteral("nic0") }, { QStringLiteral("nic0/u-dorm") });
    QFile f(m_tmp.filePath(QStringLiteral("net-cur-nic0")));
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("u-dorm");
    f.close();
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QVERIFY(netCommands().isEmpty()); // 不重复启用，不断开现有连接
}

void TestController::profileDirectInternet()
{
    // 宿舍配置没有响应，也上不了网 → DHCP 能上网 → 直接使用，不拨号
    useFakeNetwork({ QStringLiteral("nic0") }, {});
    connect(m_client.get(), &ClientController::activeIfaceChanged, this, [this] {
        if (m_client->activeProfile() == QStringLiteral("GeneralDHCP"))
            touchFlag(QStringLiteral("full"));
    });
    QSignalSpy runningSpy(m_client.get(), &ClientController::runningChanged);
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Direct, StepTimeout);
    QCOMPARE(netCommands(), QStringList({ "up u-dorm nic0", "up u-dhcp nic0" }));
    QVERIFY(m_client->running());
    QCOMPARE(m_client->errorKind(), 0);
    QVERIFY(m_settings->profile().isEmpty()); // 不是校园网，不影响下次排序
    QTRY_COMPARE_WITH_TIMEOUT(m_client->localIp(), QStringLiteral("192.168.1.7"), 5000);

    m_client->toggle(); // 断开 → 恢复为原来的“未启用”
    QCOMPARE(m_client->state(), State::Offline);
    QVERIFY(!m_client->running());
    QTRY_COMPARE_WITH_TIMEOUT(netCommands().constLast(), QStringLiteral("down u-dhcp"), 5000);
}

void TestController::profileDialsLast()
{
    useFakeNetwork({ QStringLiteral("nic0") }, {});
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Direct, StepTimeout);
    // Office 的静态 IP 与校园网无关，不会被启用
    QCOMPARE(netCommands(), QStringList({ "up u-dorm nic0", "up u-dhcp nic0", "up u-ppp nic0" }));
    QVERIFY(m_client->detailText().contains(QStringLiteral("拨号联网")));
}

void TestController::profileAllSilentRestoresOnStop()
{
    useFakeNetwork({ QStringLiteral("nic0") }, {});
    touchFlag(QStringLiteral("fail-u-ppp"));
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->retryCount(), 1, StepTimeout);
    QCOMPARE(m_client->errorKind(), int(ClientController::NoResponseError));
    QCOMPARE(netCommands(), QStringList({ "up u-dorm nic0", "up u-dhcp nic0", "up u-ppp nic0", "up u-dorm nic0" }));
    m_client->stop();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Offline, 8000);
    QTRY_COMPARE_WITH_TIMEOUT(netCommands().constLast(), QStringLiteral("down u-dorm"), 5000);
}

void TestController::profileActivationFails()
{
    useFakeNetwork({ QStringLiteral("nic0") }, { QStringLiteral("nic0/u-dorm") });
    for (const char *u : { "fail-u-dorm", "fail-u-dhcp", "fail-u-ppp" })
        touchFlag(QString::fromLatin1(u));
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Error, StepTimeout);
    QCOMPARE(m_client->errorKind(), int(ClientController::LinkError));
    QVERIFY2(m_client->errorText().contains(QStringLiteral("SCUT_STU_DORM")), qPrintable(m_client->errorText()));
    QVERIFY(!m_client->running());
    QVERIFY(triedIfaces().isEmpty());
}

void TestController::profileStopWhileActivating()
{
    useFakeNetwork({ QStringLiteral("nic0") }, { QStringLiteral("nic0/u-dorm") });
    touchFlag(QStringLiteral("slow"));
    m_client->start();
    QCOMPARE(m_client->state(), State::Connecting);
    QVERIFY(m_client->running());
    QVERIFY(!m_client->busy()); // 界面上可以取消
    QTRY_COMPARE_WITH_TIMEOUT(netCommands().size(), 1, 5000);
    m_client->toggle();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Offline, 3000);
    QVERIFY(!m_client->running());
    QTRY_COMPARE_WITH_TIMEOUT(netCommands().constLast(), QStringLiteral("down u-dorm"), 5000);
    QVERIFY(triedIfaces().isEmpty());
}

void TestController::profileRestoresOtherNic()
{
    // 正确的是第二块网卡：第一块网卡上原来的配置要恢复
    useFakeNetwork({ QStringLiteral("nic0"), QStringLiteral("nic1") }, { QStringLiteral("nic1/u-dorm") });
    QFile f(m_tmp.filePath(QStringLiteral("net-cur-nic0")));
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("u-dhcp");
    f.close();
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QCOMPARE(m_client->activeIface(), QStringLiteral("nic1"));
    QTRY_COMPARE_WITH_TIMEOUT(netCommands(), QStringList({ "up u-dorm nic0", "up u-dorm nic1", "up u-dhcp nic0" }), 5000);
}

void TestController::profileNoDialAfterCurfew()
{
    useFakeNetwork({ QStringLiteral("nic0") }, {});
    touchFlag(QStringLiteral("full"));
    m_settings->setIdentity(QStringLiteral("undergraduate"));
    setTime(5, 0);
    m_client->start();
    QCOMPARE(m_client->state(), State::Waiting);
    setTime(6, 0);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->retryCount(), 1, StepTimeout);
    QVERIFY(!m_states.contains(State::Direct));
    QVERIFY2(!netCommands().contains(QStringLiteral("up u-ppp nic0")), qPrintable(netCommands().join(QLatin1Char(','))));
}

void TestController::profileDirectDropped()
{
    useFakeNetwork({ QStringLiteral("nic0") }, {});
    touchFlag(QStringLiteral("full"));
    touchFlag(QStringLiteral("dropped"));
    m_client->start();
    QTRY_VERIFY_WITH_TIMEOUT(m_states.contains(State::Direct), StepTimeout);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Error, 5000);
    QVERIFY(m_client->errorText().contains(QStringLiteral("已断开")));
    QVERIFY(!m_client->running());
}

void TestController::profileUntouchedWhenDisabled()
{
    useFakeNetwork({ QStringLiteral("nic0") }, {});
    m_settings->setAutoProfile(false);
    touchFlag(QStringLiteral("full"));
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->retryCount(), 1, StepTimeout);
    QVERIFY(netCommands().isEmpty());
    QVERIFY(!m_states.contains(State::Direct));
}

// ---------------------------------------------------------------- 网线断开与插回

// 上线后不再输出任何日志的后端（真实校园网上就是这样）；拔线时启动则和真实后端一样报错退出
void TestController::useLink()
{
    QFile::remove(m_tmp.filePath(QStringLiteral("no-ip")));
    m_client->setBackendOverride(writeScript(QStringLiteral("scutclient_link.sh"), "D='" + m_tmp.path().toUtf8() + R"sh('
say() { echo "[2026-12-16 12:00:00][$1][$2]:[$3]"; }
trap 'say "ALL  " INF Exiting...; exit 0' TERM
[ -e "$D/no-ip" ] && { say "INIT " ERROR "Unable to get IP address of eth0: Cannot assign requested address"; exit 0; }
say "INIT " INF "IP: 10.0.0.2"
say 8021X INF "Client: Multcast Start."
say 8021X INF "Received the first request."
say 8021X INF "Server: Success."
while true; do
  [ -e "$D/reset" ] && { rm "$D/reset"; say "ALL  " ERROR "select socket failed: No such device"; say "ALL  " ERROR Exit.; exit 0; }
  [ -e "$D/drop" ] && { rm "$D/drop"; say "INIT " ERROR "eth0 link down. Please check it."; exit 1; }
  sleep 0.05
done
)sh"));
}

void TestController::linkLostWhileOnline()
{
    useLink();
    QSignalSpy notifySpy(m_client.get(), &ClientController::notify);
    QSignalSpy linkSpy(m_client.get(), &ClientController::linkChanged);
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    notifySpy.clear();

    m_linkUp = false;
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::NoLink, 3000);
    QCOMPARE(m_client->stateText(), QStringLiteral("网线已断开"));
    QCOMPARE(m_client->errorKind(), int(ClientController::LinkError));
    QVERIFY(m_client->detailText().contains(QStringLiteral("eth0")));
    QVERIFY(m_client->localIp().isEmpty());
    QVERIFY(m_client->running()); // 界面上可以取消
    QTRY_VERIFY_WITH_TIMEOUT(m_log->containsMessage(QStringLiteral("Exiting...")), 5000);
    QTest::qWait(500);
    QCOMPARE(m_client->state(), State::NoLink);
    QCOMPARE(notifySpy.count(), 1); // 只提示一次
    QCOMPARE(notifySpy.first().at(0).toString(), QStringLiteral("网线已断开"));
    QCOMPARE(linkSpy.count(), 1);

    m_linkUp = true;
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QCOMPARE(m_client->errorKind(), 0);
    QCOMPARE(linkSpy.count(), 2);
    QVERIFY2(!m_states.contains(State::Error), qPrintable(describe(m_states)));

    // 再次断开同样有效
    m_linkUp = false;
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::NoLink, 3000);
}

void TestController::linkGlitchIgnored()
{
    useLink();
    int probes = 0;
    m_client->setLinkProbe([&probes](const QString &) { return ++probes % 2 == 0; }, 50); // 每次断开后立即恢复
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QTRY_VERIFY_WITH_TIMEOUT(probes >= 8, 5000);
    QVERIFY(!m_states.contains(State::NoLink));
    m_client->setLinkProbe([](const QString &) { return true; }, 1000); // probes 即将失效
}

void TestController::linkLostWhileDirect()
{
    useFakeNetwork({ QStringLiteral("nic0") }, {});
    touchFlag(QStringLiteral("full"));
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Direct, StepTimeout);
    m_linkUp = false;
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::NoLink, 3000);
    m_linkUp = true;
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Direct, StepTimeout);
}

void TestController::linkLostSeenByBackendFirst()
{
    useLink();
    m_client->setLinkProbe([this](const QString &) { return m_linkUp; }, 1500);
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    m_linkUp = false;
    writeScript(QStringLiteral("drop"), "");
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::NoLink, 1000);
    QVERIFY2(!m_states.contains(State::Error), qPrintable(describe(m_states)));
    m_linkUp = true;
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
}

void TestController::linkAdapterReset()
{
    // 网卡被重置又立刻恢复（如睡眠唤醒）：后端退出时网线是好的，也要自动重连
    useLink();
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    writeScript(QStringLiteral("reset"), "");
    QTRY_COMPARE_WITH_TIMEOUT(m_client->waitUntil(), QStringLiteral("12:00:10"), StepTimeout);
    QCOMPARE(m_client->state(), State::Waiting);
    setTime(12, 0, 10);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QVERIFY2(!m_states.contains(State::Error), qPrintable(describe(m_states)));
}

void TestController::linkRetriesUntilNetworkReady()
{
    // 刚插回时网卡还没有 IP：稍后重试（与身份无关），而不是报错结束
    useLink();
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    m_linkUp = false;
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::NoLink, 3000);
    writeScript(QStringLiteral("no-ip"), "");
    m_linkUp = true;
    QTRY_COMPARE_WITH_TIMEOUT(m_client->waitUntil(), QStringLiteral("12:00:10"), StepTimeout);
    QCOMPARE(m_client->state(), State::Waiting);
    QFile::remove(m_tmp.filePath(QStringLiteral("no-ip")));
    setTime(12, 0, 10);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QVERIFY2(!m_states.contains(State::Error), qPrintable(describe(m_states)));
}

void TestController::linkWaitCanBeCancelled()
{
    useLink();
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    // 刚断开、后端还在退出时就点“断开连接”
    connect(m_client.get(), &ClientController::linkChanged, m_client.get(), &ClientController::stop, Qt::QueuedConnection);
    m_linkUp = false;
    QTRY_VERIFY_WITH_TIMEOUT(m_states.contains(State::NoLink), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Offline, 8000);
    QVERIFY(!m_client->running());
    QCOMPARE(m_client->errorKind(), 0);
    m_linkUp = true;
    QTest::qWait(500);
    QCOMPARE(m_client->state(), State::Offline); // 取消后插回网线不再自动重连
}

void TestController::linkWaitYieldsToCurfew()
{
    useLink();
    m_settings->setIdentity(QStringLiteral("undergraduate"));
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    m_linkUp = false;
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::NoLink, 3000);
    setTime(0, 0);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Waiting, 8000);
    m_linkUp = true; // 断网时段内插回也不连接
    QTest::qWait(500);
    QCOMPARE(m_client->state(), State::Waiting);
    setTime(6, 0);
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
}

// ---------------------------------------------------------------- 内网与外网检测（细节见 tst_reachmonitor）

// 假 ping：存在 noping-gw / noping-net 时网关 / 外网无响应
void TestController::useFakePing()
{
    QFile::remove(m_tmp.filePath(QStringLiteral("noping-gw")));
    QFile::remove(m_tmp.filePath(QStringLiteral("noping-net")));
    writeScript(QStringLiteral("ping"), "D='" + m_tmp.path().toUtf8() + R"sh('
for ip; do :; done
[ "$ip" = 10.0.0.1 ] && t=gw || t=net
[ -e "$D/noping-$t" ] && exit 1
echo "64 bytes from $ip: icmp_seq=1 ttl=64 time=1.25 ms"
)sh");
    qputenv("PATH", m_tmp.path().toLocal8Bit() + ':' + m_path);
    m_client->reachMonitor()->setProbe([](const QString &) { return QStringLiteral("10.0.0.1"); }, 50, 20);
}

void TestController::reachDegradesAndRecovers()
{
    useLink();
    useFakePing();
    QSignalSpy notifySpy(m_client.get(), &ClientController::notify);
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QTRY_COMPARE(m_client->internetText(), QStringLiteral("114.114.114.114 · 1.3 ms"));
    QCOMPARE(m_client->intranetText(), QStringLiteral("10.0.0.1 · 1.3 ms"));
    QCOMPARE(m_client->stateText(), QStringLiteral("已在线"));
    QVERIFY(!m_client->degraded());
    notifySpy.clear();

    writeScript(QStringLiteral("noping-net"), "");
    QTRY_COMPARE(m_client->stateText(), QStringLiteral("外网不通"));
    QVERIFY(m_client->degraded());
    QVERIFY(m_client->reachText().contains(QStringLiteral("内网正常")));
    QCOMPARE(m_client->state(), State::Online); // 认证会话仍在，不主动断开
    writeScript(QStringLiteral("noping-gw"), "");
    QTRY_COMPARE(m_client->stateText(), QStringLiteral("内网不通"));
    QVERIFY(m_client->reachText().contains(QStringLiteral("10.0.0.1")));

    QFile::remove(m_tmp.filePath(QStringLiteral("noping-gw")));
    QFile::remove(m_tmp.filePath(QStringLiteral("noping-net")));
    QTRY_COMPARE(m_client->stateText(), QStringLiteral("已在线"));
    QVERIFY(m_client->reachText().isEmpty());
    QCOMPARE(notifySpy.first().at(0).toString(), QStringLiteral("外网不通"));
    QCOMPARE(notifySpy.at(1).at(0).toString(), QStringLiteral("内网不通"));
    QCOMPARE(notifySpy.constLast().at(0).toString(), QStringLiteral("网络已恢复"));
}

void TestController::reachStopsWithLink()
{
    useLink();
    useFakePing();
    m_client->start();
    writeScript(QStringLiteral("noping-net"), "");
    QTRY_COMPARE_WITH_TIMEOUT(m_client->stateText(), QStringLiteral("外网不通"), StepTimeout);
    QSignalSpy notifySpy(m_client.get(), &ClientController::notify);
    m_linkUp = false;
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::NoLink, 3000);
    QCOMPARE(m_client->stateText(), QStringLiteral("网线已断开"));
    QVERIFY(!m_client->degraded());
    QVERIFY(m_client->internetText().isEmpty());
    QCOMPARE(notifySpy.count(), 1); // 只有“网线已断开”，没有误报“网络已恢复”
}

// ---------------------------------------------------------------- 点击连接时授权

// PATH 最前面放一个假 pkexec：记录调用，创建 granted 标记，以指定代码退出
void TestController::useFakePkexec(int exitCode)
{
    const QString marker = m_tmp.filePath(QStringLiteral("granted"));
    QFile::remove(marker);
    QVERIFY(!writeScript(QStringLiteral("pkexec"),
                         QStringLiteral("sleep 0.3\n[ %1 = 0 ] && touch '%2'\nexit %1\n")
                             .arg(exitCode).arg(marker).toUtf8()).isEmpty());
    qputenv("PATH", m_tmp.path().toLocal8Bit() + ':' + m_path);
    m_client->setPrivilegeCheck([marker](const QString &) { return QFile::exists(marker); });
    m_client->setBackendOverride(writeScript(QStringLiteral("scutclient_fake.sh"), R"(
echo '[2026-12-16 12:00:00][8021X][INF]:[Server: Success.]'
trap 'exit 0' TERM
while true; do sleep 0.05; done
)"));
}

void TestController::connectAsksForPrivilege()
{
    useFakePkexec(0);
    QVERIFY(!m_client->hasPrivilege());
    m_client->start();
    QVERIFY(m_client->authorizing());
    QVERIFY(m_client->busy());
    m_client->start(); // 重复点击不会再弹一次
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout); // 授权后自动继续
    QVERIFY(m_client->hasPrivilege());
    QVERIFY(!m_client->authorizing());
    QCOMPARE(countMessages(QStringLiteral("请求管理员授权")), 1);
    QVERIFY2(!m_states.contains(State::Error), qPrintable(describe(m_states)));

    // 已有权限后不再询问
    m_client->stop();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Offline, 8000);
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QCOMPARE(countMessages(QStringLiteral("请求管理员授权")), 1);
}

void TestController::connectPrivilegeDenied()
{
    useFakePkexec(126);
    m_client->start();
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Error, 5000);
    QCOMPARE(m_client->errorKind(), int(ClientController::PermissionError));
    QVERIFY(!m_client->authorizing());
    QVERIFY(!m_client->busy());
    QVERIFY(triedIfaces().isEmpty());

    m_client->start(); // 再点一次会重新询问
    QVERIFY(m_client->authorizing());
    QTRY_COMPARE_WITH_TIMEOUT(countMessages(QStringLiteral("授权已取消")), 2, 5000);
}

void TestController::connectPrivilegeCancelledByStop()
{
    useFakePkexec(0);
    m_client->start();
    m_client->stop();
    QCOMPARE(m_client->state(), State::Offline);
    QTRY_VERIFY_WITH_TIMEOUT(m_client->hasPrivilege(), 5000);
    QTest::qWait(200);
    QCOMPARE(m_client->state(), State::Offline); // 授权完成也不再自动连接
    QVERIFY(triedIfaces().isEmpty());
}

void TestController::autoStartNeverAsksForPrivilege()
{
    useFakePkexec(0);
    m_client->autoStart();
    QVERIFY(!m_client->authorizing());
    QTRY_COMPARE_WITH_TIMEOUT(m_client->state(), State::Online, StepTimeout);
    QCOMPARE(countMessages(QStringLiteral("请求管理员授权")), 0);
}

// ---------------------------------------------------------------- GUI 意外退出

namespace {

QByteArray readFile(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// 以 --hold-backend 运行时冒充 GUI：启动后端后什么都不做，等着被强制结束
int holdBackend(const QString &output)
{
    QProcess backend;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("SCUTCLIENT_PARENT_PID"), QString::number(QCoreApplication::applicationPid()));
    env.insert(QStringLiteral("SCUTCLIENT_PASSWORD"), QStringLiteral("test123"));
    env.insert(QStringLiteral("SCUTCLIENT_MOCK_SCENARIO"), QStringLiteral("success"));
    Platform::prepareBackend(&backend, env);
    backend.setProcessEnvironment(env);
    backend.setStandardOutputFile(output);
    backend.start(QStringLiteral(MOCK_SCUTCLIENT_PATH), { QStringLiteral("--username"), QStringLiteral("test") },
                  QIODevice::ReadWrite);
    return QCoreApplication::exec();
}

} // namespace

void TestController::logoffWhenGuiKilled()
{
    const QString output = m_tmp.filePath(QStringLiteral("held.log"));
    QProcess gui;
    gui.start(QCoreApplication::applicationFilePath(), { QStringLiteral("--hold-backend"), output });
    QTRY_VERIFY_WITH_TIMEOUT(readFile(output).contains("Server: Success."), StepTimeout);
    QVERIFY(!readFile(output).contains("Exiting..."));
    gui.kill();
    QVERIFY(gui.waitForFinished(5000));
    QTRY_VERIFY_WITH_TIMEOUT(readFile(output).contains("Exiting..."), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(readFile(output).contains("Logged off."), 5000);
}

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    if (argc == 3 && qstrcmp(argv[1], "--hold-backend") == 0)
        return holdBackend(app.arguments().at(2));
    TestController test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_controller.moc"
