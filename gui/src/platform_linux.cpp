// SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform.h"

#include "capability.h"
#include "reachmonitor.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QNetworkInterface>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSocketNotifier>
#include <QStandardPaths>

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace Platform {

namespace {

// 运行只读查询命令；命令不存在、失败或超时返回空串
QString runQuery(const QString &program, const QStringList &args)
{
    QProcess p;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    p.setProcessEnvironment(env);
    p.start(program, args, QIODevice::ReadOnly);
    if (!p.waitForFinished(800)) {
        p.kill();
        p.waitForFinished(200);
        return {};
    }
    return p.exitCode() == 0 ? QString::fromUtf8(p.readAllStandardOutput()) : QString();
}

// 绑定到网卡后能否与公共 DNS 建立 TCP 连接（只握手，不发送数据）
bool canReachPublicDns(const QString &iface)
{
    const QByteArray dev = iface.toLocal8Bit();
    pollfd fds[2];
    nfds_t n = 0;
    bool ok = false;
    for (const char *ip : { "223.5.5.5", "119.29.29.29" }) {
        const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0)
            continue;
        sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(53);
        ::inet_pton(AF_INET, ip, &addr.sin_addr);
        if (::setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, dev.constData(), socklen_t(dev.size())) != 0
            || (::connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0 && errno != EINPROGRESS)) {
            ::close(fd);
            continue;
        }
        fds[n++] = { fd, POLLOUT, 0 };
    }
    QElapsedTimer timer;
    timer.start();
    for (nfds_t pending = n; pending > 0 && !ok;) {
        const int left = 700 - int(timer.elapsed());
        if (left <= 0 || ::poll(fds, n, left) <= 0)
            break;
        for (nfds_t i = 0; i < n; ++i) {
            if (fds[i].fd < 0 || !fds[i].revents)
                continue;
            int err = 0;
            socklen_t len = sizeof err;
            ok |= ::getsockopt(fds[i].fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0;
            ::close(fds[i].fd);
            fds[i].fd = -1; // poll 忽略负数
            --pending;
        }
    }
    for (nfds_t i = 0; i < n; ++i) {
        if (fds[i].fd >= 0)
            ::close(fds[i].fd);
    }
    return ok;
}

// 访问 server 时系统会选用的本机地址。UDP connect 只查路由表，不发送任何报文
QString localAddressTowards(const QString &server)
{
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(61440);
    if (::inet_pton(AF_INET, server.toLatin1().constData(), &addr.sin_addr) != 1)
        return {};
    const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return {};
    QString result;
    socklen_t len = sizeof addr;
    char buf[INET_ADDRSTRLEN];
    if (::connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof addr) == 0
        && ::getsockname(fd, reinterpret_cast<sockaddr *>(&addr), &len) == 0
        && ::inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof buf))
        result = QString::fromLatin1(buf);
    ::close(fd);
    return result;
}

} // namespace

// ---------------------------------------------------------------- 网卡

QList<Iface> interfaces()
{
    QList<Iface> list;
    const auto all = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &ni : all) {
        const auto flags = ni.flags();
        if (flags.testFlag(QNetworkInterface::IsLoopBack) || ni.name() == QLatin1String("lo"))
            continue;

        Iface it;
        it.name = ni.name();
        it.displayName = it.name;
        it.mac = ni.hardwareAddress().toLower();
        for (const QNetworkAddressEntry &a : ni.addressEntries()) {
            if (a.ip().protocol() == QAbstractSocket::IPv4Protocol) {
                it.ipv4 = a.ip().toString();
                break;
            }
        }
        it.isUp = flags.testFlag(QNetworkInterface::IsUp);
        it.isRunning = flags.testFlag(QNetworkInterface::IsRunning);
        it.isWireless = QFileInfo::exists(QStringLiteral("/sys/class/net/%1/wireless").arg(it.name))
            || ni.type() == QNetworkInterface::Wifi;
        it.isVirtual = QFileInfo::exists(QStringLiteral("/sys/devices/virtual/net/%1").arg(it.name));
        list.append(it);
    }
    return list;
}

QString displayName(const QString &iface)
{
    return iface;
}

bool hasLink(const QString &iface)
{
    // 与后端相同，按 IFF_RUNNING 判断
    return QNetworkInterface::interfaceFromName(iface).flags().testFlag(QNetworkInterface::IsRunning);
}

void probeDetails(QList<NicSelector::Nic> &nics, const QString &udpServer)
{
    for (NicSelector::Nic &n : nics) {
        const QFileInfo driver(QStringLiteral("/sys/class/net/%1/device/driver").arg(n.name));
        if (driver.exists())
            n.driver = QFileInfo(driver.canonicalFilePath()).fileName();
    }
    // 只有一个候选时无需比较，省去外部命令
    if (std::count_if(nics.cbegin(), nics.cend(), NicSelector::isEligible) < 2)
        return;

    auto dns = NicSelector::parseResolvectlDns(runQuery(QStringLiteral("resolvectl"), { QStringLiteral("dns") }));
    if (dns.isEmpty())
        dns = NicSelector::parseNmcliDns(runQuery(QStringLiteral("nmcli"),
                                                  { QStringLiteral("-t"), QStringLiteral("-f"),
                                                    QStringLiteral("GENERAL.DEVICE,IP4.DNS"),
                                                    QStringLiteral("device"), QStringLiteral("show") }));
    const QString local = localAddressTowards(udpServer);
    for (NicSelector::Nic &n : nics) {
        n.dns = dns.value(n.name);
        n.routesToServer = !local.isEmpty() && n.ipv4 == local;
    }
}

NetProfile::Snapshot networkProfiles(const QStringList &ifaces)
{
    const QString nmcli = QStringLiteral("nmcli");
    NetProfile::Snapshot s;
    s.devices = NetProfile::parseDevices(
        runQuery(nmcli, { QStringLiteral("-t"), QStringLiteral("-f"), QLatin1String(NetProfile::DeviceFields),
                          QStringLiteral("device"), QStringLiteral("show") }));
    QStringList uuids;
    for (const QString &iface : ifaces)
        uuids << s.devices.value(iface).available;
    uuids.removeDuplicates();
    if (!uuids.isEmpty())
        s.profiles = NetProfile::parseProfiles(
            runQuery(nmcli, QStringList{ QStringLiteral("-t"), QStringLiteral("-f"),
                                         QLatin1String(NetProfile::ProfileFields), QStringLiteral("connection"),
                                         QStringLiteral("show") } + uuids));
    return s;
}

bool hasInternet(const QString &iface)
{
    // NetworkManager 的检测会被代理软件（TUN/fake-ip）干扰而误报 limited，所以不通过时再直连一次
    return runQuery(QStringLiteral("nmcli"),
                    { QStringLiteral("-t"), QStringLiteral("-f"), QStringLiteral("GENERAL.IP4-CONNECTIVITY"),
                      QStringLiteral("device"), QStringLiteral("show"), iface })
               .contains(QLatin1String("(full)"))
        || canReachPublicDns(iface);
}

QString gateway(const QString &iface)
{
    QFile f(QStringLiteral("/proc/net/route"));
    return f.open(QIODevice::ReadOnly) ? ReachMonitor::parseGateway(QString::fromLatin1(f.readAll()), iface)
                                       : QString();
}

// ---------------------------------------------------------------- ping

namespace {

class ProcessPing final : public Ping
{
public:
    ProcessPing(const QString &iface, const QString &ip, QObject *parent)
        : Ping(parent)
    {
        m_proc.setProcessChannelMode(QProcess::MergedChannels);
        connect(&m_proc, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
            const QString out = QString::fromUtf8(m_proc.readAll());
            deleteLater();
            if (code != 0 && out.contains(QLatin1String("not permitted")))
                emit failed(out.trimmed().section(QLatin1Char('\n'), 0, 0));
            else
                emit finished(status == QProcess::NormalExit && code == 0 ? qMax(0.0, ReachMonitor::parseMs(out)) : -1);
        });
        connect(&m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
            if (e != QProcess::FailedToStart)
                return;
            deleteLater();
            emit failed(m_proc.errorString());
        });

        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
        m_proc.setProcessEnvironment(env);
        m_args = { QStringLiteral("-n"), QStringLiteral("-c"), QStringLiteral("1"),
                   QStringLiteral("-W"), QStringLiteral("2") };
        if (!iface.isEmpty())
            m_args << QStringLiteral("-I") << iface;
        m_args << ip;
    }

    void start() override { m_proc.start(QStringLiteral("ping"), m_args, QIODevice::ReadOnly); }

    void cancel() override
    {
        m_proc.disconnect(this);
        m_proc.kill();
        m_proc.waitForFinished(200);
        deleteLater();
    }

private:
    QProcess m_proc;
    QStringList m_args;
};

} // namespace

Ping *Ping::create(const QString &iface, const QString &ip, QObject *parent)
{
    return new ProcessPing(iface, ip, parent);
}

// ---------------------------------------------------------------- 权限

bool canCapture(const QString &backend)
{
    // root，或后端文件具有 cap_net_raw+ep
    return ::geteuid() == 0 || Capability::readFileCaps(backend).grants(Capability::CapNetRaw);
}

QString permissionProblem()
{
    return QStringLiteral("权限不足：后端需要 CAP_NET_RAW 权限才能收发认证报文");
}

GrantCommand grantCommand(const QString &backend)
{
    QString quoted = backend;
    quoted.replace(QLatin1Char('\''), QLatin1String("'\\''"));
    GrantCommand cmd;
    cmd.manual = QStringLiteral("setcap cap_net_raw,cap_net_admin=ep '%1'").arg(quoted);
    cmd.program = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
    const QStringList sbin = { QStringLiteral("/usr/sbin"), QStringLiteral("/sbin"),
                               QStringLiteral("/usr/bin"), QStringLiteral("/bin") };
    const QString setcap = QStandardPaths::findExecutable(QStringLiteral("setcap"), sbin);
    if (cmd.program.isEmpty() || setcap.isEmpty())
        cmd.problem = QStringLiteral("未找到 %1，请在终端手动执行：sudo %2")
                          .arg(cmd.program.isEmpty() ? QStringLiteral("pkexec") : QStringLiteral("setcap"), cmd.manual);
    cmd.arguments = { setcap, QStringLiteral("cap_net_raw,cap_net_admin=ep"), backend };
    return cmd;
}

QString conflictingClient()
{
    return {};
}

// ---------------------------------------------------------------- 进程

QString executableName(const QString &base)
{
    return base;
}

void prepareBackend(QProcess *proc, QProcessEnvironment &)
{
    // GUI 意外退出时让后端收到 SIGTERM 从而发送 Logoff。带文件 capability 的后端 exec 时内核会清掉
    // 这里设置的 PDEATHSIG，所以后端会根据 SCUTCLIENT_PARENT_PID 自行重新设置。
    proc->setChildProcessModifier([] {
        ::prctl(PR_SET_PDEATHSIG, SIGTERM);
        // 独立进程组：终端的 SIGHUP/SIGINT 只发给 GUI，由 GUI 有序地停止后端并下线
        ::setpgid(0, 0);
    });
}

void requestStop(QProcess *proc)
{
    proc->terminate(); // SIGTERM → 后端打印 Exiting... 并发送 Logoff
}

bool runShellDetached(const QString &command)
{
    return QProcess::startDetached(QStringLiteral("/bin/sh"), { QStringLiteral("-c"), command });
}

// ---------------------------------------------------------------- 程序自身

namespace {

// 单实例的 socket 与锁文件放在用户私有的运行时目录（$XDG_RUNTIME_DIR，0700），而非共享的 /tmp
QString runtimeDir()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    return dir.isEmpty() ? QDir::tempPath() : dir;
}

// SIGINT/SIGTERM → 通过 socketpair 通知事件循环，正常退出（从而让后端发送 Logoff）
int g_signalFds[2] = { -1, -1 };

void unixSignalHandler(int)
{
    const char c = 1;
    [[maybe_unused]] ssize_t n = ::write(g_signalFds[0], &c, 1);
}

} // namespace

QString instanceServerName()
{
    return runtimeDir() + QStringLiteral("/scutclient-gui-%1.sock").arg(::getuid());
}

QString instanceLockPath()
{
    return runtimeDir() + QStringLiteral("/scutclient-gui-%1.lock").arg(::getuid());
}

void installQuitHandlers(QCoreApplication *app)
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

QSettings::Format settingsFormat()
{
    return QSettings::NativeFormat;
}

} // namespace Platform
