// SPDX-License-Identifier: AGPL-3.0-or-later
// ClientController 集成测试：用 mock_scutclient 假后端跑各场景，检查状态序列。
// 需要环境变量 SCUTCLIENT_MOCK_FAST=1、SCUTCLIENT_MOCK_HEARTBEAT=1 加速（CTest 已设置，本程序也会兜底设置）。
#include "appsettings.h"
#include "clientcontroller.h"
#include "logmodel.h"

#include <QFile>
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

    void curfewDisconnectsAndReconnects();
    void curfewStartWaitsAndCanBeCancelled();
    void curfewIgnoredForGraduate();
    void curfewSwitchIdentityWhileWaiting();
    void curfewRetriesAfterFailedResume();
    void curfewRetriesWhenServerStillRejects();
    void curfewKeepsFatalErrors();

private:
    void setTime(int h, int m, int s = 0) { m_now = QDateTime(QDate(2026, 12, 16), QTime(h, m, s)); }
    void startScenario(const QString &scenario);
    QString writeScript(const QString &name, const QByteArray &body);
    int countMessages(const QString &text) const;

    QTemporaryDir m_tmp;
    std::unique_ptr<LogModel> m_log;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<ClientController> m_client;
    QList<int> m_states;
    QDateTime m_now; // 控制器看到的时间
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
    m_log = std::make_unique<LogModel>(nullptr);
    m_settings = std::make_unique<AppSettings>(nullptr);
    m_settings->setUsername(QStringLiteral("test"));
    m_settings->setPassword(QStringLiteral("test123"));
    m_settings->setIface(QStringLiteral("eth0"));
    m_settings->setBackendPath(QString());
    m_settings->resetAdvanced();
    m_settings->setIdentity(QStringLiteral("graduate"));
    m_settings->setMockScenario(QStringLiteral("success"));

    m_client = std::make_unique<ClientController>(m_settings.get(), m_log.get());
    m_client->setBackendOverride(QStringLiteral(MOCK_SCUTCLIENT_PATH));
    setTime(12, 0);
    m_client->setClock([this] { return m_now; });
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
    QStringList args = m_client->buildArguments();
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
    args = m_client->buildArguments();
    QVERIFY(args.contains(QStringLiteral("--debug=3")));
    QCOMPARE(args.at(args.indexOf(QStringLiteral("--net-time")) + 1), QStringLiteral("6:10"));
    QCOMPARE(args.at(args.indexOf(QStringLiteral("--online-hook")) + 1), QStringLiteral("echo up"));

    // 低于 INF 的级别会让状态机收不到关键日志，不传给后端
    m_settings->setDebugLevel(0);
    for (const QString &a : m_client->buildArguments())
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
    const QString path = m_tmp.filePath(QStringLiteral("broken_backend"));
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
    m_settings->setOfflineHook(QStringLiteral("echo x >> '%1'").arg(marker));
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

QTEST_GUILESS_MAIN(TestController)
#include "tst_controller.moc"
