// SPDX-License-Identifier: AGPL-3.0-or-later
#include "clientcontroller.h"

#include "appsettings.h"
#include "capability.h"
#include "logmodel.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QJSEngine>
#include <QProcessEnvironment>
#include <QQmlEngine>
#include <QStandardPaths>
#include <QStringDecoder>

#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>

using LogParser::EventKind;

namespace {

constexpr int CurfewEndHour = 6;      // 本科生断网时段为每天 0:00 到 6:00（本地时间）
constexpr int RetryIntervalSecs = 60; // 自动重连未成功时的重试间隔
constexpr int MaxRetries = 30;        // 连续重试次数上限，容忍时钟误差和交换机端口延迟恢复

// 若文件存在且可执行，返回其绝对路径；否则返回空串
QString executableOrEmpty(const QString &path)
{
    if (path.isEmpty())
        return {};
    const QFileInfo fi(path);
    if (fi.isFile() && fi.isExecutable())
        return fi.absoluteFilePath();
    return {};
}

// 单文件发布：编进资源的后端释放到 ~/.local/share/scutclient/scutclient。
// 内容相同就不重写——重写会让 setcap 授予的文件能力失效。
QString embeddedBackendPath()
{
#ifdef SCUTCLIENT_EMBEDDED_BACKEND
    QFile res(QStringLiteral(":/backend/scutclient"));
    if (!res.open(QIODevice::ReadOnly))
        return {};
    const QByteArray data = res.readAll();
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
        + QStringLiteral("/scutclient");
    if (!QDir().mkpath(dir))
        return {};
    const QString target = dir + QStringLiteral("/scutclient");
    const auto exe = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
        | QFileDevice::ReadGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther | QFileDevice::ExeOther;

    QFile current(target);
    if (current.open(QIODevice::ReadOnly) && current.size() == data.size() && current.readAll() == data) {
        current.close();
        if (!(QFile::permissions(target) & QFileDevice::ExeOwner))
            QFile::setPermissions(target, exe);
        return target;
    }
    current.close();

    QSaveFile out(target); // 先写临时文件再原子替换，正在运行的旧后端不受影响
    if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit())
        return {};
    QFile::setPermissions(target, exe);
    return target;
#else
    return {};
#endif
}

// 后端 ERROR 行 → (errorKind, 中文说明)。返回 kind=0 表示没有专门的翻译。
QPair<int, QString> friendlyBackendError(const QString &msg, const QString &iface)
{
    using C = ClientController;
    if (msg.startsWith(QLatin1String("Please specify username and password")))
        return { C::AuthError, QStringLiteral("未填写用户名或密码") };
    if (msg.startsWith(QLatin1String("DNS invalid")))
        return { C::OtherError, QStringLiteral("DNS 地址无效，请检查设置") };
    if (msg.startsWith(QLatin1String("UDP server IP invalid")))
        return { C::OtherError, QStringLiteral("认证服务器地址无效，请检查设置") };
    if (msg.startsWith(QLatin1String("Time invalid")))
        return { C::OtherError, QStringLiteral("允许上网时间格式无效（应为 H:MM）") };
    if (msg.contains(QLatin1String("No such device")))
        return { C::LinkError, QStringLiteral("找不到网卡 %1，请在设置中重新选择").arg(iface) };
    if (msg.startsWith(QLatin1String("Unable to get IP address of")))
        return { C::LinkError, QStringLiteral("网卡 %1 没有 IPv4 地址，请检查网线或网络配置").arg(iface) };
    if (msg.startsWith(QLatin1String("Unable to get MAC address of")))
        return { C::LinkError, QStringLiteral("无法读取网卡 %1 的 MAC 地址").arg(iface) };
    if (msg.startsWith(QLatin1String("Bind UDP socket to device failed")))
        return { C::LinkError, QStringLiteral("无法绑定到网卡 %1").arg(iface) };
    if (msg.startsWith(QLatin1String("Unable to initialize 802.1x socket")))
        return { C::OtherError, QStringLiteral("无法初始化 802.1X 网络接口") };
    if (msg.startsWith(QLatin1String("Unable to initialize UDP socket")))
        return { C::OtherError, QStringLiteral("无法初始化 Dr.com UDP 套接字") };
    return { C::NoError, QString() };
}

} // namespace

ClientController::ClientController(AppSettings *settings, LogModel *log, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_log(log)
{
    Q_ASSERT(settings && log);
    if (!s_instance)
        s_instance = this;

    m_ticker.setInterval(1000);
    connect(&m_ticker, &QTimer::timeout, this, &ClientController::tick);

    m_killTimer.setSingleShot(true);
    connect(&m_killTimer, &QTimer::timeout, this, [this] {
        if (m_process && m_process->state() != QProcess::NotRunning) {
            m_log->appendGui(QStringLiteral("后端未在规定时间内退出，强制结束"), LogParser::LevelError);
            m_process->kill();
        }
    });

    connect(m_settings, &AppSettings::backendPathChanged, this, &ClientController::refreshBackend);
    refreshBackend();
}

ClientController::~ClientController()
{
    // 析构时不再驱动状态机，只确保后端被终止（尽量让它发送 Logoff）
    for (QProcess *p : { m_process.data(), m_logoffProcess.data(), m_grantProcess.data() }) {
        if (!p)
            continue;
        p->disconnect(this);
        if (p->state() != QProcess::NotRunning) {
            p->terminate();
            if (!p->waitForFinished(3000))
                p->kill();
            p->waitForFinished(1000);
        }
    }
    if (s_instance == this)
        s_instance = nullptr;
}

ClientController *ClientController::create(QQmlEngine *, QJSEngine *)
{
    Q_ASSERT_X(s_instance, "ClientController::create", "ClientController must be created in main() first");
    QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
    return s_instance;
}

// ---------------------------------------------------------------- 属性

QString ClientController::stateTextFor(State s)
{
    switch (s) {
    case Offline:        return QStringLiteral("未连接");
    case Starting:       return QStringLiteral("正在启动");
    case Connecting:     return QStringLiteral("正在连接");
    case Authenticating: return QStringLiteral("正在认证");
    case Online:         return QStringLiteral("已在线");
    case Reconnecting:   return QStringLiteral("正在重连");
    case Waiting:        return QStringLiteral("等待时段");
    case Stopping:       return QStringLiteral("正在断开");
    case Error:          return QStringLiteral("出错");
    }
    return {};
}

QString ClientController::stateText() const
{
    return stateTextFor(m_state);
}

bool ClientController::running() const
{
    // 断网时段内等待自动重连也算运行中：界面上应显示“断开连接”而不是“连接”
    return m_processRunning || m_wait != NoWait;
}

bool ClientController::busy() const
{
    return m_busy;
}

bool ClientController::backendIsMock() const
{
    return !m_backendPath.isEmpty()
        && QFileInfo(m_backendPath).fileName().contains(QLatin1String("mock"), Qt::CaseInsensitive);
}

QString ClientController::formatDuration(int seconds) const
{
    if (seconds < 0)
        seconds = 0;
    const int days = seconds / 86400;
    const int h = (seconds / 3600) % 24;
    const int m = (seconds / 60) % 60;
    const int s = seconds % 60;
    auto two = [](int v) { return QStringLiteral("%1").arg(v, 2, 10, QLatin1Char('0')); };
    if (days > 0)
        return QStringLiteral("%1 天 %2:%3:%4").arg(days).arg(two(h), two(m), two(s));
    if (h > 0)
        return QStringLiteral("%1:%2:%3").arg(h).arg(two(m), two(s));
    return QStringLiteral("%1:%2").arg(two(m), two(s));
}

void ClientController::setState(State s)
{
    if (s == m_state)
        return;
    const State old = m_state;
    m_state = s;

    if (s == Online) {
        m_onlineClock.start();
        m_onlineOffsetSecs = 0;
    } else if (old == Online && m_onlineSeconds != 0) {
        m_onlineSeconds = 0;
        emit onlineSecondsChanged();
    }
    if (s != Reconnecting)
        m_retryCountdown = 0;
    if (s != Waiting && !m_waitUntil.isEmpty()) {
        m_waitUntil.clear();
        emit detailTextChanged();
    }

    emit stateChanged();
    updateBusy();
}

void ClientController::setDetail(const QString &text)
{
    if (text == m_detailText)
        return;
    m_detailText = text;
    emit detailTextChanged();
}

void ClientController::setError(int kind, const QString &text)
{
    if (kind == m_errorKind && text == m_errorText)
        return;
    m_errorKind = kind;
    m_errorText = text;
    emit errorTextChanged();
}

void ClientController::updateBusy()
{
    const bool b = m_state == Starting || m_state == Stopping
        || (m_logoffProcess && m_logoffProcess->state() != QProcess::NotRunning);
    if (b == m_busy)
        return;
    m_busy = b;
    emit busyChanged();
}

void ClientController::resetSession()
{
    m_stdoutBuf.clear();
    m_stderrBuf.clear();
    m_lastGenericError.clear();
    m_pendingAuthError.clear();
    m_retryCountdown = 0;
    m_onlineClock.invalidate();
    m_onlineOffsetSecs = 0;
    if (m_onlineSeconds) {
        m_onlineSeconds = 0;
        emit onlineSecondsChanged();
    }
    if (m_heartbeatCount || m_lastHeartbeat.isValid()) {
        m_heartbeatCount = 0;
        m_lastHeartbeat = QDateTime();
        emit heartbeatCountChanged();
    }
    if (m_retryCount) {
        m_retryCount = 0;
        emit retryCountChanged();
    }
    m_localIp.clear();
    m_mac.clear();
    m_hostname.clear();
    m_dns.clear();
    m_serverIp.clear();
    m_serverMessage.clear();
    emit infoChanged();
}

// ---------------------------------------------------------------- 后端定位

void ClientController::setBackendOverride(const QString &path)
{
    m_backendOverride = path;
    refreshBackend();
}

void ClientController::setScenarioOverride(const QString &scenario)
{
    m_scenarioOverride = scenario;
}

QString ClientController::effectiveScenario() const
{
    if (!m_scenarioOverride.isEmpty())
        return m_scenarioOverride;
    const QString s = m_settings->mockScenario();
    return s.isEmpty() ? QStringLiteral("success") : s;
}

QString ClientController::resolveBackend() const
{
    // 显式指定（--mock / 测试 / 设置）时不再回退，指定无效即视为找不到
    if (!m_backendOverride.isEmpty())
        return executableOrEmpty(m_backendOverride);
    if (!m_settings->backendPath().trimmed().isEmpty())
        return executableOrEmpty(m_settings->backendPath().trimmed());

    QStringList candidates;
    const QString env = qEnvironmentVariable("SCUTCLIENT_BIN");
    if (!env.isEmpty())
        candidates << env;
    const QString appDir = QCoreApplication::applicationDirPath();
    candidates << appDir + QStringLiteral("/scutclient");
    // 内嵌后端（单文件发布）优先于开发目录和 PATH
    candidates << embeddedBackendPath();
    candidates << appDir + QStringLiteral("/../build/scutclient");
    for (const QString &c : std::as_const(candidates)) {
        const QString p = executableOrEmpty(c);
        if (!p.isEmpty())
            return QDir::cleanPath(p);
    }
    const QString inPath = QStandardPaths::findExecutable(QStringLiteral("scutclient"));
    if (!inPath.isEmpty())
        return inPath;
#ifdef SCUTCLIENT_SOURCE_DIR
    // 开发便利：源码树里的构建产物，优先级最低
    return executableOrEmpty(QStringLiteral(SCUTCLIENT_SOURCE_DIR "/build/scutclient"));
#else
    return QString();
#endif
}

void ClientController::refreshBackend()
{
    const QString path = resolveBackend();
    const bool isMock = !path.isEmpty()
        && QFileInfo(path).fileName().contains(QLatin1String("mock"), Qt::CaseInsensitive);
    const bool priv = !path.isEmpty() && (isMock || Capability::canUseRawSocket(path));
    if (path == m_backendPath && priv == m_hasPrivilege)
        return;
    m_backendPath = path;
    m_hasPrivilege = priv;
    emit backendChanged();
}

QStringList ClientController::buildArguments() const
{
    const AppSettings *s = m_settings;
    QStringList args;
    auto add = [&args](const char *opt, const QString &value) {
        const QString v = value.trimmed();
        if (!v.isEmpty())
            args << QLatin1String(opt) << v;
    };
    // 密码不放在命令行（所有用户可通过 ps 看到），由 prepareProcess 经环境变量 SCUTCLIENT_PASSWORD 传递
    args << QStringLiteral("--username") << s->username().trimmed();
    add("--iface", s->iface());
    add("--dns", s->dns());
    add("--hostname", s->hostname());
    add("--udp-server", s->udpServer());
    add("--cli-version", s->clientVersion());
    add("--hash", s->hash());
    add("--net-time", s->netTime());
    // hook 是 shell 命令，保留原样（仅判断是否为空）
    if (!s->onlineHook().trimmed().isEmpty())
        args << QStringLiteral("--online-hook") << s->onlineHook();
    if (!s->offlineHook().trimmed().isEmpty())
        args << QStringLiteral("--offline-hook") << s->offlineHook();
    // --debug 是 optional_argument，必须写成 --debug=N
    // 状态机依赖 INF 级别的日志行，所以后端级别不能低于默认的 INF(2)
    if (s->debugLevel() > AppSettings::DefaultDebugLevel)
        args << QStringLiteral("--debug=%1").arg(qMin(s->debugLevel(), 4));
    return args;
}

void ClientController::prepareProcess(QProcess *proc, bool withPassword) const
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove(QStringLiteral("SCUTCLIENT_PASSWORD"));
    if (withPassword)
        env.insert(QStringLiteral("SCUTCLIENT_PASSWORD"), m_settings->password());
    if (backendIsMock())
        env.insert(QStringLiteral("SCUTCLIENT_MOCK_SCENARIO"), effectiveScenario());
    // GUI 意外退出时让后端收到 SIGTERM 从而发送 Logoff。带文件 capability 的后端 exec 时内核会清掉
    // 这里设置的 PDEATHSIG，所以后端会根据此变量自行重新设置。
    env.insert(QStringLiteral("SCUTCLIENT_PARENT_PID"), QString::number(QCoreApplication::applicationPid()));
    proc->setProcessEnvironment(env);
    proc->setChildProcessModifier([] {
        ::prctl(PR_SET_PDEATHSIG, SIGTERM);
        // 独立进程组：终端的 SIGHUP/SIGINT 只发给 GUI，由 GUI 有序地停止后端并下线
        ::setpgid(0, 0);
    });
}

// ---------------------------------------------------------------- 操作

void ClientController::start()
{
    if (m_process && m_process->state() != QProcess::NotRunning)
        return; // 已在运行
    if (m_wait == CurfewWait)
        return; // 已在等待断网时段结束
    m_wantOnline = true;
    m_resuming = false;
    m_retriesLeft = MaxRetries;
    launch();
}

void ClientController::launch()
{
    setWait(NoWait);
    m_timeRejected = false;
    refreshBackend();
    resetSession();
    clearError();

    const QStringList problems = m_settings->validate();
    if (!problems.isEmpty()) {
        const bool account = m_settings->username().trimmed().isEmpty() || m_settings->password().isEmpty();
        m_wantOnline = false;
        setError(account ? AuthError : OtherError, problems.join(QStringLiteral("；")));
        setDetail(QStringLiteral("请先完善设置"));
        setState(Error);
        m_log->appendGui(QStringLiteral("无法连接：%1").arg(m_errorText), LogParser::LevelError);
        return;
    }
    if (!backendFound()) {
        m_wantOnline = false;
        setError(BackendMissingError, QStringLiteral("找不到后端程序 scutclient，请在设置中指定路径"));
        setDetail(m_errorText);
        setState(Error);
        m_log->appendGui(m_errorText, LogParser::LevelError);
        return;
    }

    if (inCurfew()) {
        enterCurfewWait();
        return;
    }

    const QStringList args = buildArguments();
    auto *proc = new QProcess(this);
    m_process = proc;
    m_stopRequested = false;
    prepareProcess(proc, true);
    connect(proc, &QProcess::readyReadStandardOutput, this,
            [this] { onReadyRead(QProcess::StandardOutput); });
    connect(proc, &QProcess::readyReadStandardError, this,
            [this] { onReadyRead(QProcess::StandardError); });
    connect(proc, &QProcess::started, this, &ClientController::onProcessStarted);
    connect(proc, &QProcess::finished, this, &ClientController::onProcessFinished);
    connect(proc, &QProcess::errorOccurred, this, &ClientController::onProcessError);

    const QStringList &shown = args; // 密码经环境变量传递，参数里没有敏感信息
    m_log->appendGui(QStringLiteral("启动后端%1：%2 %3")
                         .arg(backendIsMock() ? QStringLiteral("（模拟场景 %1）").arg(effectiveScenario())
                                              : QString(),
                              m_backendPath, shown.join(QLatin1Char(' '))));

    setDetail(QStringLiteral("正在启动后端…"));
    setState(Starting);
    proc->start(m_backendPath, args, QIODevice::ReadOnly);
}

void ClientController::stop()
{
    m_wantOnline = false;
    if (!m_process || m_process->state() == QProcess::NotRunning) {
        // 后端没在跑：取消自动重连，把错误/残留状态清回“未连接”
        if (m_wait != NoWait)
            m_log->appendGui(QStringLiteral("已取消自动重连"));
        setWait(NoWait);
        m_ticker.stop();
        clearError();
        setDetail(QString());
        setState(Offline);
        return;
    }
    if (m_stopRequested)
        return;
    m_stopRequested = true;
    m_log->appendGui(QStringLiteral("正在断开连接…"));
    setDetail(QStringLiteral("正在发送下线请求…"));
    setState(Stopping);
    m_process->terminate(); // SIGTERM → 后端打印 Exiting... 并发送 Logoff
    m_killTimer.start(4000);
}

void ClientController::toggle()
{
    if ((m_process && m_process->state() != QProcess::NotRunning) || m_wait != NoWait)
        stop();
    else
        start();
}

void ClientController::shutdown(int timeoutMs)
{
    m_wantOnline = false;
    setWait(NoWait);
    if (!m_process || m_process->state() == QProcess::NotRunning)
        return;
    if (!m_stopRequested) {
        m_stopRequested = true;
        m_log->appendGui(QStringLiteral("程序退出，正在断开连接…"));
        setState(Stopping);
        m_process->terminate();
    }
    if (!m_process->waitForFinished(timeoutMs)) {
        m_process->kill();
        m_process->waitForFinished(1000);
    }
}

void ClientController::logoff()
{
    if ((m_process && m_process->state() != QProcess::NotRunning) || m_wait != NoWait) {
        stop(); // 运行中：SIGTERM 会让后端自己发送 Logoff
        return;
    }
    if (m_logoffProcess)
        return;
    refreshBackend();
    if (!backendFound()) {
        setError(BackendMissingError, QStringLiteral("找不到后端程序 scutclient，请在设置中指定路径"));
        m_log->appendGui(m_errorText, LogParser::LevelError);
        return;
    }

    auto *proc = new QProcess(this);
    m_logoffProcess = proc;
    prepareProcess(proc, false);
    proc->setProcessChannelMode(QProcess::MergedChannels);
    connect(proc, &QProcess::finished, this, [this, proc](int code, QProcess::ExitStatus) {
        const QList<QByteArray> lines = proc->readAll().split('\n');
        for (const QByteArray &l : lines) {
            const QString text = decode(l);
            if (!text.trimmed().isEmpty())
                m_log->appendEntry(LogParser::parseLine(text));
        }
        m_log->appendGui(code == 0 ? QStringLiteral("下线请求已发送")
                                   : QStringLiteral("下线命令失败（代码 %1）").arg(code),
                         code == 0 ? LogParser::LevelInfo : LogParser::LevelError);
        proc->deleteLater();
        m_logoffProcess = nullptr;
        updateBusy();
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        m_log->appendGui(QStringLiteral("无法执行下线命令：%1").arg(proc->errorString()), LogParser::LevelError);
        proc->deleteLater();
        m_logoffProcess = nullptr;
        updateBusy();
    });
    m_log->appendGui(QStringLiteral("发送下线请求（网卡 %1）").arg(m_settings->iface()));
    proc->start(m_backendPath,
                { QStringLiteral("--iface"), m_settings->iface().trimmed(), QStringLiteral("--logoff") },
                QIODevice::ReadOnly);
    updateBusy();
}

void ClientController::grantPrivilege()
{
    refreshBackend();
    if (!backendFound()) {
        m_log->appendGui(QStringLiteral("找不到后端程序，无法授予权限"), LogParser::LevelError);
        return;
    }
    if (backendIsMock()) {
        m_log->appendGui(QStringLiteral("模拟后端无需授予权限"));
        return;
    }
    if (m_grantProcess)
        return;

    // 解析符号链接，确保授权的就是将要运行的那个文件，且看起来确实是 scutclient
    const QString target = QFileInfo(m_backendPath).canonicalFilePath();
    if (target.isEmpty() || !QFileInfo(target).fileName().startsWith(QLatin1String("scutclient"))) {
        m_log->appendGui(QStringLiteral("拒绝授权：%1 不是 scutclient 程序（文件名须以 scutclient 开头）")
                             .arg(target.isEmpty() ? m_backendPath : target),
                         LogParser::LevelError);
        return;
    }
    QString quoted = target;
    quoted.replace(QLatin1Char('\''), QLatin1String("'\\''"));
    const QString setcapCmd = QStringLiteral("setcap cap_net_raw,cap_net_admin=ep '%1'").arg(quoted);
    const QString pkexec = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
    const QStringList sbin = { QStringLiteral("/usr/sbin"), QStringLiteral("/sbin"),
                               QStringLiteral("/usr/bin"), QStringLiteral("/bin") };
    QString setcap = QStandardPaths::findExecutable(QStringLiteral("setcap"), sbin);
    if (pkexec.isEmpty() || setcap.isEmpty()) {
        m_log->appendGui(QStringLiteral("未找到 %1，请在终端手动执行：sudo %2")
                             .arg(pkexec.isEmpty() ? QStringLiteral("pkexec") : QStringLiteral("setcap"),
                                  setcapCmd),
                         LogParser::LevelError);
        return;
    }

    auto *proc = new QProcess(this);
    m_grantProcess = proc;
    proc->setProcessChannelMode(QProcess::MergedChannels);
    connect(proc, &QProcess::finished, this, [this, proc, setcapCmd](int code, QProcess::ExitStatus status) {
        const QString out = decode(proc->readAll()).trimmed();
        if (!out.isEmpty())
            m_log->appendGui(out, LogParser::LevelError);
        proc->deleteLater();
        m_grantProcess = nullptr;
        refreshBackend();

        if (status == QProcess::NormalExit && code == 0 && m_hasPrivilege) {
            m_log->appendGui(QStringLiteral("已为后端授予 cap_net_raw/cap_net_admin 权限：%1").arg(m_backendPath));
            if (m_errorKind == PermissionError) {
                clearError();
                if (!running())
                    setState(Offline);
            }
        } else if (code == 126 || code == 127) {
            m_log->appendGui(QStringLiteral("授权已取消或认证失败"), LogParser::LevelError);
        } else if (code == 0) {
            m_log->appendGui(QStringLiteral("setcap 已执行，但后端仍不具备 cap_net_raw（文件系统可能不支持扩展属性或挂载为 nosuid）。"
                                            "可尝试将后端复制到 /usr/local/bin 后再授权"),
                             LogParser::LevelError);
        } else {
            m_log->appendGui(QStringLiteral("授予权限失败（代码 %1），可在终端手动执行：sudo %2").arg(code).arg(setcapCmd),
                             LogParser::LevelError);
        }
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        m_log->appendGui(QStringLiteral("无法运行 pkexec：%1").arg(proc->errorString()), LogParser::LevelError);
        proc->deleteLater();
        m_grantProcess = nullptr;
    });
    m_log->appendGui(QStringLiteral("请求管理员授权：%1").arg(setcapCmd));
    proc->start(pkexec, { setcap, QStringLiteral("cap_net_raw,cap_net_admin=ep"), target });
}

// ---------------------------------------------------------------- 进程事件

void ClientController::onProcessStarted()
{
    if (!m_processRunning) {
        m_processRunning = true;
        emit runningChanged();
    }
    m_ticker.start();
}

void ClientController::onProcessError(QProcess::ProcessError error)
{
    if (error != QProcess::FailedToStart)
        return; // 其余错误（崩溃等）由 finished 处理
    const QString reason = m_process ? m_process->errorString() : QString();
    setError(BackendMissingError, QStringLiteral("无法启动后端程序：%1").arg(reason));
    m_log->appendGui(m_errorText, LogParser::LevelError);
    setDetail(m_errorText);
    if (m_process) {
        m_process->deleteLater();
        m_process = nullptr;
    }
    m_stopRequested = false;
    m_wantOnline = false;
    m_killTimer.stop();
    m_ticker.stop();
    if (m_processRunning) {
        m_processRunning = false;
        emit runningChanged();
    }
    setState(Error);
}

void ClientController::onProcessFinished(int exitCode, QProcess::ExitStatus status)
{
    // 处理残留的半行
    if (m_process) {
        m_stdoutBuf += m_process->readAllStandardOutput();
        m_stderrBuf += m_process->readAllStandardError();
    }
    consumeBuffer(m_stdoutBuf, LogParser::LevelInfo, true);
    consumeBuffer(m_stderrBuf, LogParser::LevelError, true);

    m_killTimer.stop();
    m_ticker.stop();
    if (m_process) {
        m_process->deleteLater();
        m_process = nullptr;
    }
    if (m_processRunning) {
        m_processRunning = false;
        emit runningChanged();
    }

    if (m_stopRequested) {
        m_stopRequested = false;
        clearError();
        m_log->appendGui(QStringLiteral("已断开连接"));
        if (m_wantOnline) { // 不是用户要求的断开，而是到了断网时段
            enterCurfewWait();
            return;
        }
        setDetail(QStringLiteral("已断开"));
        setState(Offline);
        return;
    }

    if (status == QProcess::CrashExit) {
        if (m_errorText.isEmpty())
            setError(OtherError, QStringLiteral("后端进程异常终止"));
    } else if (m_errorText.isEmpty()) {
        // 不是用户要求的退出：真实后端在多数失败路径上也以 0 退出，因此一律视为错误
        if (!m_lastGenericError.isEmpty())
            setError(OtherError, QStringLiteral("后端错误：%1").arg(m_lastGenericError));
        else
            setError(OtherError, QStringLiteral("后端进程意外退出（代码 %1）").arg(exitCode));
    }

    m_log->appendGui(QStringLiteral("后端已退出（%1）")
                         .arg(status == QProcess::CrashExit ? QStringLiteral("崩溃")
                                                            : QStringLiteral("代码 %1").arg(exitCode)),
                     m_errorText.isEmpty() ? LogParser::LevelInfo : LogParser::LevelError);

    if (scheduleRetry())
        return;
    // 需要用户处理的错误不再自动重连；其余错误保留意图，本科生下一次断网时段结束后会再试
    if ((m_errorKind == AuthError && !m_timeRejected) || m_errorKind == PermissionError)
        m_wantOnline = false;
    if (m_wantOnline)
        m_ticker.start();

    if (!m_errorText.isEmpty()) {
        setDetail(m_errorText);
        setState(Error);
        // 认证失败在收到 AuthFailed 时已通知过
        if (m_errorKind != AuthError)
            emit notify(QStringLiteral("scutclient 出错"), m_errorText);
    } else {
        setDetail(QStringLiteral("后端已退出"));
        setState(Offline);
    }
}

QString ClientController::decode(const QByteArray &bytes)
{
    QStringDecoder utf8(QStringDecoder::Utf8);
    QString text = utf8(bytes);
    if (!utf8.hasError())
        return text;
    // 服务器信息可能是 GBK 编码
    QStringDecoder gb("GB18030");
    if (gb.isValid()) {
        QString alt = gb(bytes);
        if (!gb.hasError())
            return alt;
    }
    return text;
}

void ClientController::onReadyRead(QProcess::ProcessChannel channel)
{
    if (!m_process)
        return;
    if (channel == QProcess::StandardOutput) {
        m_stdoutBuf += m_process->readAllStandardOutput();
        consumeBuffer(m_stdoutBuf, LogParser::LevelInfo, false);
    } else {
        m_stderrBuf += m_process->readAllStandardError();
        consumeBuffer(m_stderrBuf, LogParser::LevelError, false);
    }
}

void ClientController::consumeBuffer(QByteArray &buffer, int rawLevel, bool flush)
{
    qsizetype nl;
    while ((nl = buffer.indexOf('\n')) >= 0) {
        const QByteArray line = buffer.left(nl);
        buffer.remove(0, nl + 1);
        handleLine(decode(line), rawLevel);
    }
    // 没有换行的超长数据或进程结束时的残留：按一行处理
    if (!buffer.isEmpty() && (flush || buffer.size() > 64 * 1024)) {
        const QByteArray rest = buffer;
        buffer.clear();
        handleLine(decode(rest), rawLevel);
    }
}

void ClientController::handleLine(const QString &line, int rawLevel)
{
    if (line.trimmed().isEmpty())
        return;
    const LogParser::LogEntry entry = LogParser::parseLine(line, rawLevel);
    m_log->appendEntry(entry);
    handleEvent(LogParser::classify(entry));
}

void ClientController::handleGenericError(const QString &message)
{
    const auto [kind, text] = friendlyBackendError(message, m_settings->iface().trimmed());
    if (kind != NoError) {
        if (m_errorText.isEmpty())
            setError(kind, text);
    } else {
        m_lastGenericError = message;
    }
}

void ClientController::handleEvent(const LogParser::ParsedEvent &ev)
{
    // stop() 之后管道里残留的行只用于展示，不再改变状态/错误或弹通知
    if (m_stopRequested) {
        switch (ev.kind) {
        case EventKind::Info:
        case EventKind::ServerMessage:
        case EventKind::LogoffSent:
        case EventKind::LoggedOff:
            break;
        default:
            return;
        }
    }

    switch (ev.kind) {
    case EventKind::None:
    case EventKind::HeartbeatSent:
    case EventKind::Exiting:
    case EventKind::Exit:
        break;

    case EventKind::Banner:
        if (m_state == Starting)
            setDetail(QStringLiteral("后端已启动，正在初始化网卡…"));
        break;

    case EventKind::LinkUp:
        setDetail(QStringLiteral("网卡 %1 已连接").arg(ev.arg(0)));
        break;

    case EventKind::LinkDown:
        setError(LinkError, QStringLiteral("网卡 %1 未连接网线，请检查网线或网卡").arg(ev.arg(0)));
        setDetail(m_errorText);
        break;

    case EventKind::PermissionDenied:
        // 只在初始化/重连阶段认定：在线或等待时出现的多半是 hook 命令（如 ip route）的输出，
        // 后端 hook 经 system() 执行时并不继承文件 capability
        if (m_state == Online || m_state == Waiting
            || (m_errorKind != NoError && m_errorKind != PermissionError))
            break;
        setError(PermissionError, QStringLiteral("权限不足：后端需要 CAP_NET_RAW 权限才能收发认证报文"));
        setDetail(m_errorText);
        break;

    case EventKind::Info: {
        const QString key = ev.arg(0);
        const QString value = ev.arg(1);
        QString *field = nullptr;
        if (key == QLatin1String("IP"))              field = &m_localIp;
        else if (key == QLatin1String("MAC"))        field = &m_mac;
        else if (key == QLatin1String("Hostname"))   field = &m_hostname;
        else if (key == QLatin1String("DNS"))        field = &m_dns;
        else if (key == QLatin1String("UDP server")) field = &m_serverIp;
        if (field && *field != value) {
            *field = value;
            emit infoChanged();
        }
        break;
    }

    case EventKind::EapStart:
        if (m_state != Stopping) {
            setState(Connecting);
            setDetail(QStringLiteral("已发送 EAPOL-Start（%1），等待交换机响应")
                          .arg(ev.arg(0) == QLatin1String("Broadcast") ? QStringLiteral("广播")
                                                                       : QStringLiteral("组播")));
        }
        break;

    case EventKind::FirstRequest:
        setDetail(QStringLiteral("已收到交换机响应"));
        break;

    case EventKind::RequestIdentity:
        if (m_state != Stopping && m_state != Online) {
            setState(Authenticating);
            setDetail(QStringLiteral("正在发送身份信息"));
        }
        break;

    case EventKind::RequestMd5:
        if (m_state != Stopping && m_state != Online) {
            setState(Authenticating);
            setDetail(QStringLiteral("正在进行 MD5 质询认证"));
        }
        break;

    case EventKind::Notification:
        setDetail(QStringLiteral("服务器通知：%1").arg(ev.arg(0)));
        break;

    case EventKind::AuthFailed: {
        const QString zh = ev.arg(1);
        setError(AuthError, QStringLiteral("认证失败：%1").arg(zh));
        setDetail(m_errorText);
        // 配置了允许上网时段时，“当前时段不允许上网”是预期内的，后面会跟 Waiting till，不弹失败通知
        // 本科生身份同理：由 scheduleRetry() 自动重试
        m_timeRejected = ev.arg(0).startsWith(QLatin1String("You are not allowed to access the internet now"));
        const bool expectedNetTime = m_timeRejected
            && (!m_settings->netTime().trimmed().isEmpty() || m_settings->isUndergraduate());
        if (!expectedNetTime)
            emit notify(QStringLiteral("认证失败"), zh);
        break;
    }

    case EventKind::EapFailure:
        if (m_state == Online)
            emit notify(QStringLiteral("网络连接中断"), QStringLiteral("认证服务器要求重新认证，正在自动重连…"));
        if (m_state != Stopping) {
            setState(Reconnecting);
            setDetail(QStringLiteral("认证服务器返回失败，准备重新认证"));
        }
        break;

    case EventKind::ReconnectFailed:
        setError(OtherError, QStringLiteral("多次重连失败（服务器错误类型 %1）").arg(ev.arg(0)));
        setDetail(m_errorText);
        break;

    case EventKind::EapSuccess:
        clearError();
        m_lastGenericError.clear();
        m_resuming = false;
        m_timeRejected = false;
        m_retriesLeft = MaxRetries;
        setState(Online);
        setDetail(QStringLiteral("802.1X 认证成功，正在建立 Dr.com 会话"));
        emit notify(QStringLiteral("已连接校园网"),
                    m_localIp.isEmpty() ? QStringLiteral("认证成功")
                                        : QStringLiteral("本机 IP：%1").arg(m_localIp));
        break;

    case EventKind::DrcomAliveResp:
    case EventKind::DrcomInfoResp:
        if (m_state == Online && m_heartbeatCount == 0)
            setDetail(QStringLiteral("正在建立 Dr.com 会话"));
        break;

    case EventKind::HeartbeatDone:
        ++m_heartbeatCount;
        m_lastHeartbeat = QDateTime::currentDateTime();
        emit heartbeatCountChanged();
        if (m_state == Online)
            setDetail(QStringLiteral("心跳正常 · 上次 %1").arg(m_lastHeartbeat.toString(QStringLiteral("HH:mm:ss"))));
        break;

    case EventKind::HeartbeatTimeout:
        if (m_state == Online)
            emit notify(QStringLiteral("网络连接中断"), QStringLiteral("心跳无响应，正在自动重连…"));
        if (m_state != Stopping) {
            setState(Reconnecting);
            setDetail(QStringLiteral("心跳无响应，准备重新认证"));
        }
        break;

    case EventKind::ServerMessage:
        if (m_serverMessage != ev.arg(0)) {
            m_serverMessage = ev.arg(0);
            emit infoChanged();
        }
        break;

    case EventKind::NoResponse:
        if (m_state != Stopping) {
            setError(NoResponseError, QStringLiteral("交换机无响应：未收到 802.1X 认证请求，请检查网线与网卡"));
            setState(Reconnecting);
            setDetail(QStringLiteral("交换机无响应"));
        }
        break;

    case EventKind::RetryIn:
        if (m_state != Stopping) {
            ++m_retryCount;
            emit retryCountChanged();
            setState(Reconnecting);
            m_retryCountdown = qMax(0, ev.arg(0).toInt());
            setDetail(QStringLiteral("%1 秒后重试（第 %2 次）").arg(m_retryCountdown).arg(m_retryCount));
        }
        break;

    case EventKind::RestartAuth:
        if (m_state != Stopping) {
            ++m_retryCount;
            emit retryCountChanged();
            setState(Reconnecting);
            setDetail(QStringLiteral("正在重新认证（第 %1 次）").arg(m_retryCount));
        }
        break;

    case EventKind::WaitingTill:
        // 时段限制是预期内的等待，不作为错误展示
        clearError();
        setState(Waiting);
        m_waitUntil = ev.arg(0);
        setDetail(QStringLiteral("当前时段不允许上网，将于 %1 自动重连").arg(m_waitUntil));
        emit detailTextChanged(); // waitUntil 共用该信号
        break;

    case EventKind::LogoffSent:
        if (m_state == Stopping)
            setDetail(QStringLiteral("已发送下线请求"));
        break;

    case EventKind::LoggedOff:
        if (m_state == Stopping)
            setDetail(QStringLiteral("已下线"));
        break;

    case EventKind::GenericError:
        handleGenericError(ev.arg(0));
        break;
    }
}

void ClientController::tick()
{
    if (m_state == Online && m_onlineClock.isValid()) {
        const int secs = int(m_onlineOffsetSecs + m_onlineClock.elapsed() / 1000);
        if (secs != m_onlineSeconds) {
            m_onlineSeconds = secs;
            emit onlineSecondsChanged();
        }
    }
    if (m_state == Reconnecting && m_retryCountdown > 0) {
        --m_retryCountdown;
        setDetail(m_retryCountdown > 0
                      ? QStringLiteral("%1 秒后重试（第 %2 次）").arg(m_retryCountdown).arg(m_retryCount)
                      : QStringLiteral("正在重试…"));
    }
    checkSchedule();
}

// ---------------------------------------------------------------- 断网时段

bool ClientController::inCurfew() const
{
    return m_settings->isUndergraduate() && m_clock().time().hour() < CurfewEndHour;
}

// 每秒对照系统时间，而不是定一个长定时器：系统休眠、校时、中途切换身份都能正确处理
void ClientController::checkSchedule()
{
    if (!m_wantOnline || m_stopRequested)
        return;

    if (inCurfew()) {
        if (m_wait == CurfewWait)
            return;
        if (m_process && m_process->state() != QProcess::NotRunning) {
            m_stopRequested = true; // 退出后由 onProcessFinished 进入等待
            m_log->appendGui(QStringLiteral("已到断网时段（0:00–%1:00），正在断开连接…").arg(CurfewEndHour));
            setDetail(QStringLiteral("已到断网时段，正在发送下线请求…"));
            setState(Stopping);
            m_process->terminate();
            m_killTimer.start(4000);
        } else {
            enterCurfewWait();
        }
        return;
    }

    if (m_wait == CurfewWait) {
        m_log->appendGui(QStringLiteral("断网时段已结束，自动重连"));
        m_retriesLeft = MaxRetries;
        resume();
    } else if (m_wait == RetryWait && m_clock() >= m_retryAt) {
        resume();
    }
}

void ClientController::resume()
{
    m_resuming = true;
    launch();
}

void ClientController::enterCurfewWait()
{
    const QString until = QTime(CurfewEndHour, 0).toString(QStringLiteral("HH:mm"));
    const QString text = QStringLiteral("本科生断网时段，将于 %1 自动重连").arg(until);
    m_log->appendGui(text);
    enterWait(CurfewWait, until, text);
    emit notify(QStringLiteral("已到断网时段"), QStringLiteral("将于 %1 自动重连").arg(until));
    // 后端只在自己等待时段时才执行 --offline-hook；这里由 GUI 等待，所以由 GUI 执行
    const QString hook = m_settings->offlineHook();
    if (!hook.trimmed().isEmpty()
        && !QProcess::startDetached(QStringLiteral("/bin/sh"), { QStringLiteral("-c"), hook }))
        m_log->appendGui(QStringLiteral("无法执行下线后命令"), LogParser::LevelError);
}

bool ClientController::scheduleRetry()
{
    if (!m_wantOnline || m_retriesLeft <= 0 || !m_settings->isUndergraduate())
        return false;
    // 服务器仍按断网时段拒绝（两边时钟有误差），或者刚恢复供网时网线/IP 还没就绪
    const bool transient = m_errorKind == LinkError || m_errorKind == NoResponseError || m_errorKind == OtherError;
    if (!m_timeRejected && !(m_resuming && transient))
        return false;

    --m_retriesLeft;
    m_retryAt = m_clock().addSecs(RetryIntervalSecs);
    const QString until = m_retryAt.toString(QStringLiteral("HH:mm"));
    const QString text = QStringLiteral("网络尚未开放，将于 %1 再次尝试").arg(until);
    m_log->appendGui(text);
    enterWait(RetryWait, until, text);
    return true;
}

void ClientController::enterWait(Wait kind, const QString &until, const QString &detail)
{
    clearError(); // 预期内的等待，不作为错误展示
    setWait(kind);
    setState(Waiting);
    m_waitUntil = until;
    setDetail(detail);
    emit detailTextChanged(); // waitUntil 共用该信号
    m_ticker.start();
}

void ClientController::setWait(Wait kind)
{
    const bool before = running();
    m_wait = kind;
    if (running() != before)
        emit runningChanged();
}

// ---------------------------------------------------------------- 演示状态（截图）

bool ClientController::applyDemoState(const QString &name)
{
    static const QStringList known = { QStringLiteral("offline"), QStringLiteral("connecting"),
                                       QStringLiteral("online"), QStringLiteral("reconnecting"),
                                       QStringLiteral("waiting"), QStringLiteral("error") };
    if (!known.contains(name))
        return false;

    resetSession();
    clearError();
    auto fillInfo = [this] {
        m_localIp = QStringLiteral("10.9.0.2");
        m_mac = QStringLiteral("3c:7c:3f:12:ab:cd");
        m_hostname = m_settings->hostname();
        m_dns = AppSettings::defaultDns();
        m_serverIp = AppSettings::defaultUdpServer();
        emit infoChanged();
    };
    auto log = [this](const char *cat, int lvl, const QString &msg) {
        LogModel::Entry e;
        e.category = QLatin1String(cat);
        e.level = lvl;
        e.message = msg;
        m_log->append(e);
    };

    if (name == QLatin1String("offline")) {
        setDetail(QString());
        setState(Offline);
    } else if (name == QLatin1String("connecting")) {
        fillInfo();
        log("8021X", 2, QStringLiteral("Client: Multcast Start."));
        log("8021X", 2, QStringLiteral("Received the first request."));
        log("8021X", 2, QStringLiteral("Server: Request MD5-Challenge."));
        setState(Authenticating);
        setDetail(QStringLiteral("正在进行 MD5 质询认证"));
    } else if (name == QLatin1String("online")) {
        fillInfo();
        m_serverMessage = QStringLiteral("欢迎使用校园网");
        emit infoChanged();
        log("8021X", 2, QStringLiteral("Server: Success."));
        log("DRCOM", 2, QStringLiteral("Server: MISC_RESPONSE_FOR_ALIVE. Send MISC_INFO."));
        log("DRCOM", 2, QStringLiteral("Server: MISC_RESPONSE_INFO. Send MISC_HEART_BEAT_01."));
        log("DRCOM", 2, QStringLiteral("Client: Send alive heartbeat."));
        log("DRCOM", 2, QStringLiteral("Server: MISC_HEART_BEAT_04. Waiting next heart beat cycle."));
        setState(Online);
        m_onlineOffsetSecs = 3723;
        m_onlineSeconds = 3723;
        emit onlineSecondsChanged();
        m_heartbeatCount = 42;
        m_lastHeartbeat = QDateTime::currentDateTime().addSecs(-7);
        emit heartbeatCountChanged();
        m_retryCount = 1;
        emit retryCountChanged();
        setDetail(QStringLiteral("心跳正常 · 上次 %1").arg(m_lastHeartbeat.toString(QStringLiteral("HH:mm:ss"))));
        m_ticker.start();
    } else if (name == QLatin1String("reconnecting")) {
        fillInfo();
        log("8021X", 1, QStringLiteral("Error! No Response"));
        log("ALL", 2, QStringLiteral("Retry in 4 secs."));
        setError(NoResponseError, QStringLiteral("交换机无响应：未收到 802.1X 认证请求，请检查网线与网卡"));
        m_retryCount = 3;
        emit retryCountChanged();
        setState(Reconnecting);
        setDetail(QStringLiteral("4 秒后重试（第 3 次）"));
    } else if (name == QLatin1String("waiting")) {
        fillInfo();
        log("8021X", 1, QStringLiteral("Server: Authentication failed: You are not allowed to access the internet now."));
        log("ALL", 2, QStringLiteral("Waiting till 06:10. Have a good sleep..."));
        setState(Waiting);
        m_waitUntil = QStringLiteral("06:10");
        setDetail(QStringLiteral("当前时段不允许上网，将于 06:10 自动重连"));
        emit detailTextChanged();
    } else if (name == QLatin1String("error")) {
        log("8021X", 1, QStringLiteral("Unable to create raw socket: Operation not permitted"));
        log("8021X", 1, QStringLiteral("Unable to initialize 802.1x socket."));
        setError(PermissionError, QStringLiteral("权限不足：后端需要 CAP_NET_RAW 权限才能收发认证报文"));
        setDetail(m_errorText);
        setState(Error);
    }
    return true;
}
