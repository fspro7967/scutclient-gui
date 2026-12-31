// SPDX-License-Identifier: AGPL-3.0-or-later
// 后端进程控制与认证状态机（QML 单例 Client）。
// 启动 scutclient 后端，按行读取其 stdout/stderr，交给 LogParser 解析并驱动状态。
#pragma once

#include "logparser.h"
#include "netprofile.h"
#include "nicselector.h"
#include "reachmonitor.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <functional>

class QQmlEngine;
class QJSEngine;
class AppSettings;
class LogModel;

class ClientController : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(Client)
    QML_SINGLETON

public:
    enum State { Offline, Starting, Connecting, Authenticating, Online, Reconnecting, Waiting, Stopping, Error,
                 Direct /* 当前网络无需校园网认证，已直接联网 */,
                 NoLink /* 使用中的网卡网线断开，插回后自动重连 */ };
    Q_ENUM(State)

    enum ErrorKind {
        NoError = 0,
        PermissionError = 1,
        AuthError = 2,
        LinkError = 3,
        NoResponseError = 4,
        BackendMissingError = 5,
        OtherError = 6,
    };
    Q_ENUM(ErrorKind)

private:
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString stateText READ stateText NOTIFY stateTextChanged)
    Q_PROPERTY(QString detailText READ detailText NOTIFY detailTextChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)
    Q_PROPERTY(int errorKind READ errorKind NOTIFY errorTextChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    // 正在等待管理员授权，通过后自动继续连接
    Q_PROPERTY(bool authorizing READ authorizing NOTIFY authorizingChanged)
    // 当前（或最近一次）认证使用的网卡
    Q_PROPERTY(QString activeIface READ activeIface NOTIFY activeIfaceChanged)
    Q_PROPERTY(QString activeIfaceName READ activeIfaceName NOTIFY activeIfaceChanged) // 显示名称
    // 正在使用的系统网络配置名称；未切换或未使用 NetworkManager 时为空
    Q_PROPERTY(QString activeProfile READ activeProfile NOTIFY activeIfaceChanged)
    Q_PROPERTY(int onlineSeconds READ onlineSeconds NOTIFY onlineSecondsChanged)
    Q_PROPERTY(int heartbeatCount READ heartbeatCount NOTIFY heartbeatCountChanged)
    Q_PROPERTY(QDateTime lastHeartbeat READ lastHeartbeat NOTIFY heartbeatCountChanged)
    // 在线但网关或外网 ping 不通；reachText 为说明，正常时为空
    Q_PROPERTY(bool degraded READ degraded NOTIFY reachChanged)
    Q_PROPERTY(QString reachText READ reachText NOTIFY reachChanged)
    // 网关 / 外网的检测结果，如“10.0.0.1 · 0.6 ms”；未检测时为空
    Q_PROPERTY(QString intranetText READ intranetText NOTIFY reachChanged)
    Q_PROPERTY(QString internetText READ internetText NOTIFY reachChanged)
    Q_PROPERTY(int retryCount READ retryCount NOTIFY retryCountChanged)
    Q_PROPERTY(QString localIp READ localIp NOTIFY infoChanged)
    Q_PROPERTY(QString mac READ mac NOTIFY infoChanged)
    Q_PROPERTY(QString hostname READ hostname NOTIFY infoChanged)
    Q_PROPERTY(QString dns READ dns NOTIFY infoChanged)
    Q_PROPERTY(QString serverIp READ serverIp NOTIFY infoChanged)
    Q_PROPERTY(QString serverMessage READ serverMessage NOTIFY infoChanged)
    Q_PROPERTY(QString waitUntil READ waitUntil NOTIFY detailTextChanged)
    Q_PROPERTY(QString backendPath READ backendPath NOTIFY backendChanged)
    Q_PROPERTY(bool backendFound READ backendFound NOTIFY backendChanged)
    Q_PROPERTY(bool backendIsMock READ backendIsMock NOTIFY backendChanged)
    Q_PROPERTY(bool hasPrivilege READ hasPrivilege NOTIFY backendChanged)

public:
    ClientController(AppSettings *settings, LogModel *log, QObject *parent = nullptr);
    ~ClientController() override;

    static ClientController *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);
    static ClientController *instance() { return s_instance; }

    State state() const { return m_state; }
    QString stateText() const;
    static QString stateTextFor(State s);
    QString detailText() const { return m_detailText; }
    QString errorText() const { return m_errorText; }
    int errorKind() const { return m_errorKind; }
    bool running() const;
    bool busy() const;
    bool authorizing() const { return m_connectAfterGrant; }
    QString activeIface() const { return m_activeIface; }
    QString activeIfaceName() const;
    QString activeProfile() const { return m_activeProfile; }
    int onlineSeconds() const { return m_onlineSeconds; }
    int heartbeatCount() const { return m_heartbeatCount; }
    QDateTime lastHeartbeat() const { return m_lastHeartbeat; }
    bool degraded() const { return m_reach == ReachMonitor::NoInternet || m_reach == ReachMonitor::NoIntranet; }
    QString reachText() const;
    QString intranetText() const;
    QString internetText() const;
    int retryCount() const { return m_retryCount; }
    QString localIp() const { return m_localIp; }
    QString mac() const { return m_mac; }
    QString hostname() const { return m_hostname; }
    QString dns() const { return m_dns; }
    QString serverIp() const { return m_serverIp; }
    QString serverMessage() const { return m_serverMessage; }
    QString waitUntil() const { return m_waitUntil; }
    QString backendPath() const { return m_backendPath; }
    bool backendFound() const { return !m_backendPath.isEmpty(); }
    bool backendIsMock() const;
    bool hasPrivilege() const { return m_hasPrivilege; }

    // 用户点击“连接”：缺少网络权限时先弹出管理员授权，通过后自动继续
    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void logoff();
    Q_INVOKABLE void grantPrivilege();
    Q_INVOKABLE void refreshBackend();
    Q_INVOKABLE QString formatDuration(int seconds) const;

    // ---- 仅 C++ 使用 ----
    // 本次运行强制使用的后端（--mock / 测试），不写入设置；空串表示取消覆盖
    void setBackendOverride(const QString &path);
    // 本次运行强制使用的 mock 场景（不写入设置）；空串表示使用 AppSettings.mockScenario
    void setScenarioOverride(const QString &scenario);
    // 同步停止后端（退出程序前调用）：SIGTERM，最多等待 timeoutMs，再 SIGKILL
    void shutdown(int timeoutMs = 4000);
    // 内网 / 外网检测（测试用来替换网关读取与间隔）
    ReachMonitor *reachMonitor() { return &m_reachMonitor; }
    // 截图用的演示状态：offline / connecting / online / reconnecting / waiting / error / direct / nolink /
    // nointernet / nointranet
    bool applyDemoState(const QString &name);
    // 替换时钟（测试断网时段用）；默认为系统本地时间
    void setClock(std::function<QDateTime()> clock) { m_clock = std::move(clock); }
    // 替换网卡特征采集与权限检测（测试用）；默认读取本机状态
    void setNicProbe(std::function<QList<NicSelector::Nic>()> probe) { m_nicProbe = std::move(probe); }
    void setPrivilegeCheck(std::function<bool(const QString &)> check);
    // 替换网线检测（测试用）及其间隔；默认读取本机网卡状态
    void setLinkProbe(std::function<bool(const QString &)> probe, int intervalMs);
    // 程序启动时的自动连接：无人值守，不弹出授权窗口
    void autoStart();
    // 按 AppSettings 组装后端参数（不含程序路径）
    QStringList buildArguments(const QString &iface) const;

signals:
    void stateChanged();
    void stateTextChanged();
    void reachChanged();
    void detailTextChanged();
    void errorTextChanged();
    void runningChanged();
    void busyChanged();
    void authorizingChanged();
    void activeIfaceChanged();
    void onlineSecondsChanged();
    void heartbeatCountChanged();
    void retryCountChanged();
    void infoChanged();
    void backendChanged();
    void linkChanged(); // 使用中的网卡网线断开或重新插好
    void notify(const QString &title, const QString &body);

private:
    void setState(State s);
    void setDetail(const QString &text);
    void setError(int kind, const QString &text);
    void clearError() { setError(NoError, QString()); }
    void resetSession();
    void updateBusy();
    void updateRunning();
    void setActive(const QString &iface, const QString &profile);

    void onReadyRead(QProcess::ProcessChannel channel);
    void onProcessStarted();
    void onProcessFinished(int exitCode, QProcess::ExitStatus status);
    void onProcessError(QProcess::ProcessError error);
    void consumeBuffer(QByteArray &buffer, int rawLevel, bool flush);
    void handleLine(const QString &line, int rawLevel);
    void handleEvent(const LogParser::ParsedEvent &ev);
    void handleGenericError(const QString &message);
    void tick();

    // ---- 本科生断网时段（每天 0:00–6:00）：到点断开，结束后自动重连 ----
    enum Wait {
        NoWait,
        CurfewWait, // 断网时段内，后端未运行，等时段结束
        RetryWait,  // 自动重连未成功，到 m_retryAt 再试
        LinkWait,   // 网线断开，等插回
    };
    void begin(bool interactive);
    bool preflight();            // 清理上次状态并检查设置与后端；有问题则进入 Error 并返回 false
    void launch();               // 启动后端；处于断网时段则改为等待
    void settleError();          // 运行失败后的收尾：安排重试，或进入 Error
    void resume();               // 等待结束，自动重连
    void checkSchedule();        // 每秒检查一次
    bool inCurfew() const;
    void enterCurfewWait();
    bool scheduleRetry();        // 后端意外退出时：需要稍后重试则进入 RetryWait 并返回 true
    void enterWait(Wait kind, const QString &until, const QString &detail);
    void setWait(Wait kind);

    // ---- 网线检测：后端没有心跳时发现不了断线，所以由 GUI 定时检查网卡 ----
    void checkLink();
    void loseLink();             // 使用中的网卡网线断开：停止后端并等待插回
    void enterLinkWait();

    void startReach();           // 上线后开始检测内网与外网
    void onReachUpdated();

    // ---- 自动识别：按可能性依次尝试“网卡 + 网络配置”，直到有交换机响应或能直接上网 ----
    QList<NicSelector::Candidate> rankNics() const;
    NicSelector::Hints hints() const;
    QList<NetProfile::Attempt> planAttempts();
    void beginAttempt(qsizetype index);
    void activateProfile(const NetProfile::Attempt &attempt); // 异步启用网络配置，完成后继续
    void onProfileActivated(bool ok, const QString &message);
    void startBackend(const QString &iface);
    void handleNoResponse();                  // 当前尝试没有交换机响应
    qsizetype takeNext(bool noResponse);      // 当前尝试不成功时的下一个；-1 表示不换
    void attemptUnusable();                   // 当前尝试无法使用（m_errorText 为原因）
    void enterDirect();
    void pollDirect();                        // 直接联网时定期确认配置仍然启用
    void confirmNetwork();                    // 已确定正确的网络：其余网卡恢复原状
    void restoreNetwork(const QString &exceptIface = {}); // 把切换过的网卡恢复为原来的配置

    void finishGrant(const QString &problem); // problem 为空表示授权成功
    void setConnectAfterGrant(bool v);

    QString resolveBackend() const;
    QString effectiveScenario() const;
    void prepareProcess(QProcess *proc, bool withPassword) const;
    static QString decode(const QByteArray &bytes);

    AppSettings *m_settings;
    LogModel *m_log;
    QPointer<QProcess> m_process;
    QPointer<QProcess> m_logoffProcess;
    QPointer<QProcess> m_grantProcess;
    QPointer<QProcess> m_netProcess;  // nmcli connection up
    QPointer<QProcess> m_pollProcess;
    QTimer m_directTimer;
    QByteArray m_stdoutBuf;
    QByteArray m_stderrBuf;
    QTimer m_ticker;          // 每秒：在线时长、重试倒计时
    QTimer m_killTimer;       // stop() 超时后 SIGKILL

    State m_state = Offline;
    QString m_detailText;
    QString m_errorText;
    int m_errorKind = NoError;
    bool m_stopRequested = false;
    bool m_busy = false;
    bool m_processRunning = false;
    bool m_lastRunning = false;

    std::function<QDateTime()> m_clock = [] { return QDateTime::currentDateTime(); };
    std::function<QList<NicSelector::Nic>()> m_nicProbe;
    std::function<bool(const QString &)> m_privilegeCheck;

    QString m_activeIface;
    QString m_activeProfile;
    QList<NetProfile::Attempt> m_attempts; // 本次要依次尝试的组合
    qsizetype m_attempt = 0;         // 当前尝试
    bool m_probing = false;          // 尚未确定正确的网络
    QList<qsizetype> m_silent;       // 可用但没有交换机响应的尝试
    QString m_firstLinkError;        // 首选网络的失败原因，全部失败时展示
    enum After { AfterNothing, AfterNext, AfterDirect, AfterLinkLost };
    After m_after = AfterNothing;    // 当前后端正在退出，退出后要做的事
    qsizetype m_nextAttempt = -1;
    QHash<QString, QString> m_liveProfile;     // 网卡 → 当前启用的配置 UUID
    QHash<QString, QString> m_originalProfile; // 切换过的网卡 → 原来的配置 UUID（可能为空）
    bool m_connectAfterGrant = false;

    Wait m_wait = NoWait;
    QDateTime m_retryAt;
    int m_retriesLeft = 0;
    bool m_wantOnline = false;    // 用户要求保持在线（点了断开或遇到无法自动恢复的错误后为 false）
    bool m_resuming = false;      // 当前这次启动是自动重连，且尚未成功上线
    ReachMonitor m_reachMonitor;
    ReachMonitor::Reach m_reach = ReachMonitor::Pending;
    QTimer m_linkTimer;
    int m_linkIntervalMs;
    std::function<bool(const QString &)> m_linkProbe;
    QString m_linkIface;          // 正在等待插回网线的网卡
    bool m_linkSuspect = false;   // 上次检查网线已断开，待复查确认
    bool m_established = false;   // 本次连接曾经可用：之后网线断开时等待插回，而不是报错结束
    bool m_wasDirect = false;     // 最近一次可用时是直接联网
    bool m_linkRecovery = false;  // 正在因网线插回而重连，且尚未成功
    bool m_timeRejected = false;  // 本次运行中服务器以“当前时段不允许上网”拒绝
    QString m_lastGenericError;   // 最近一条未单独处理的 ERROR 行（进程异常退出时作为原因）
    QString m_pendingAuthError;   // 认证失败原因（中文），用于通知

    QElapsedTimer m_onlineClock;   // 单调时钟：上线后 NTP 校时不影响在线时长
    qint64 m_onlineOffsetSecs = 0;   // 演示状态用的起始偏移
    int m_onlineSeconds = 0;
    int m_heartbeatCount = 0;
    QDateTime m_lastHeartbeat;
    int m_retryCount = 0;
    int m_retryCountdown = 0;

    QString m_localIp, m_mac, m_hostname, m_dns, m_serverIp, m_serverMessage, m_waitUntil;

    QString m_backendOverride;
    QString m_scenarioOverride;
    QString m_backendPath;
    bool m_hasPrivilege = false;

    inline static ClientController *s_instance = nullptr;
};
