// SPDX-License-Identifier: AGPL-3.0-or-later
// 后端进程控制与认证状态机（QML 单例 Client）。
// 启动 scutclient 后端，按行读取其 stdout/stderr，交给 LogParser 解析并驱动状态。
#pragma once

#include "logparser.h"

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
    enum State { Offline, Starting, Connecting, Authenticating, Online, Reconnecting, Waiting, Stopping, Error };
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
    Q_PROPERTY(QString stateText READ stateText NOTIFY stateChanged)
    Q_PROPERTY(QString detailText READ detailText NOTIFY detailTextChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)
    Q_PROPERTY(int errorKind READ errorKind NOTIFY errorTextChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(int onlineSeconds READ onlineSeconds NOTIFY onlineSecondsChanged)
    Q_PROPERTY(int heartbeatCount READ heartbeatCount NOTIFY heartbeatCountChanged)
    Q_PROPERTY(QDateTime lastHeartbeat READ lastHeartbeat NOTIFY heartbeatCountChanged)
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
    int onlineSeconds() const { return m_onlineSeconds; }
    int heartbeatCount() const { return m_heartbeatCount; }
    QDateTime lastHeartbeat() const { return m_lastHeartbeat; }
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
    // 截图用的演示状态：offline / connecting / online / reconnecting / waiting / error
    bool applyDemoState(const QString &name);
    // 替换时钟（测试断网时段用）；默认为系统本地时间
    void setClock(std::function<QDateTime()> clock) { m_clock = std::move(clock); }
    // 按 AppSettings 组装后端参数（不含程序路径）
    QStringList buildArguments() const;

signals:
    void stateChanged();
    void detailTextChanged();
    void errorTextChanged();
    void runningChanged();
    void busyChanged();
    void onlineSecondsChanged();
    void heartbeatCountChanged();
    void retryCountChanged();
    void infoChanged();
    void backendChanged();
    void notify(const QString &title, const QString &body);

private:
    void setState(State s);
    void setDetail(const QString &text);
    void setError(int kind, const QString &text);
    void clearError() { setError(NoError, QString()); }
    void resetSession();
    void updateBusy();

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
        RetryWait,  // 时段边界附近重连未成功，到 m_retryAt 再试
    };
    void launch();               // 启动后端；处于断网时段则改为等待
    void resume();               // 等待结束，自动重连
    void checkSchedule();        // 每秒检查一次
    bool inCurfew() const;
    void enterCurfewWait();
    bool scheduleRetry();        // 后端意外退出时：需要稍后重试则进入 RetryWait 并返回 true
    void enterWait(Wait kind, const QString &until, const QString &detail);
    void setWait(Wait kind);

    QString resolveBackend() const;
    QString effectiveScenario() const;
    void prepareProcess(QProcess *proc, bool withPassword) const;
    static QString decode(const QByteArray &bytes);

    AppSettings *m_settings;
    LogModel *m_log;
    QPointer<QProcess> m_process;
    QPointer<QProcess> m_logoffProcess;
    QPointer<QProcess> m_grantProcess;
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

    std::function<QDateTime()> m_clock = [] { return QDateTime::currentDateTime(); };
    Wait m_wait = NoWait;
    QDateTime m_retryAt;
    int m_retriesLeft = 0;
    bool m_wantOnline = false;    // 用户要求保持在线（点了断开或遇到无法自动恢复的错误后为 false）
    bool m_resuming = false;      // 当前这次启动是自动重连，且尚未成功上线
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
