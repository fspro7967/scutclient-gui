// SPDX-License-Identifier: AGPL-3.0-or-later
#include "reachmonitor.h"

#include <QFile>
#include <QHostAddress>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QtEndian>

namespace {

constexpr int IntervalMs = 10000; // 检测间隔
constexpr int RetryMs = 2000;     // 有目标刚开始无响应时，加快复查
constexpr int MissLimit = 3;      // 连续这么多次无响应才算不可达，容忍偶尔丢包

} // namespace

ReachMonitor::ReachMonitor(QObject *parent)
    : QObject(parent)
    , m_readGateway([](const QString &iface) {
        QFile f(QStringLiteral("/proc/net/route"));
        return f.open(QIODevice::ReadOnly) ? parseGateway(QString::fromLatin1(f.readAll()), iface) : QString();
    })
    , m_intervalMs(IntervalMs)
    , m_retryMs(RetryMs)
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &ReachMonitor::round);
}

ReachMonitor::~ReachMonitor()
{
    clear();
}

void ReachMonitor::setProbe(std::function<QString(const QString &)> gateway, int intervalMs, int retryMs)
{
    m_readGateway = std::move(gateway);
    m_intervalMs = intervalMs;
    m_retryMs = retryMs;
}

void ReachMonitor::preset(const Target &gateway, const Target &internet, Reach reach)
{
    clear();
    m_gateway = gateway;
    m_internet = internet;
    m_reach = reach;
    emit updated();
}

void ReachMonitor::start(const QString &iface)
{
    clear();
    if (m_intervalMs <= 0)
        return;
    m_iface = iface;
    m_internet.ip = QLatin1String(PrimaryIp);
    m_timer.start(qMin(1000, m_intervalMs)); // 刚上线，稍等网络就绪
    emit updated();
}

void ReachMonitor::stop()
{
    clear();
    emit updated();
}

void ReachMonitor::clear()
{
    m_timer.stop();
    for (QProcess *p : std::as_const(m_processes)) {
        p->disconnect(this);
        p->kill();
        p->waitForFinished(200);
        p->deleteLater();
    }
    m_processes.clear();
    m_outstanding = 0;
    m_gateway = {};
    m_internet = {};
    m_reach = Pending;
}

void ReachMonitor::round()
{
    // 每次重新读取：DHCP 可能稍后才有结果。路由消失（失去 IP）时继续 ping 原来的网关
    if (const QString gw = m_readGateway(m_iface); !gw.isEmpty() && gw != m_gateway.ip) {
        m_gateway = {};
        m_gateway.ip = gw;
    }

    const bool hasGateway = !m_gateway.ip.isEmpty();
    m_outstanding = hasGateway ? 2 : 1;
    if (hasGateway)
        ping(m_gateway.ip, [this](double ms) {
            record(m_gateway, ms);
            finishOne();
        });
    ping(QLatin1String(PrimaryIp), [this](double ms) {
        if (ms >= 0) {
            m_internet.ip = QLatin1String(PrimaryIp);
            record(m_internet, ms);
            finishOne();
            return;
        }
        ping(QLatin1String(BackupIp), [this](double backupMs) {
            m_internet.ip = QLatin1String(backupMs >= 0 ? BackupIp : PrimaryIp);
            record(m_internet, backupMs);
            finishOne();
        });
    });
}

void ReachMonitor::record(Target &t, double ms)
{
    t.ms = ms;
    if (ms >= 0) {
        t.status = Ok;
        t.misses = 0;
        t.replied = true;
    } else if (++t.misses >= MissLimit) {
        t.status = Fail;
    }
}

void ReachMonitor::finishOne()
{
    if (--m_outstanding > 0)
        return;

    const auto suspect = [](const Target &t) { return t.misses > 0 && t.misses < MissLimit; };
    const bool gatewaySuspect = m_gateway.replied && suspect(m_gateway);
    if (m_internet.status == Ok)
        m_reach = Reachable;
    else if (m_internet.status == Fail && !gatewaySuspect) // 网关也刚开始无响应时，等它有结论再报
        m_reach = m_gateway.replied && m_gateway.status == Fail ? NoIntranet : NoInternet;

    m_timer.start(suspect(m_internet) || gatewaySuspect ? m_retryMs : m_intervalMs);
    emit updated();
}

void ReachMonitor::ping(const QString &ip, std::function<void(double)> done)
{
    auto *proc = new QProcess(this);
    m_processes << proc;
    proc->setProcessChannelMode(QProcess::MergedChannels);
    connect(proc, &QProcess::finished, this, [this, proc, done](int code, QProcess::ExitStatus status) {
        const QString out = QString::fromUtf8(proc->readAll());
        m_processes.removeOne(proc);
        proc->deleteLater();
        if (code != 0 && out.contains(QLatin1String("not permitted"))) {
            giveUp(out.trimmed().section(QLatin1Char('\n'), 0, 0));
            return;
        }
        done(status == QProcess::NormalExit && code == 0 ? qMax(0.0, parseMs(out)) : -1);
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        const QString reason = proc->errorString();
        m_processes.removeOne(proc);
        proc->deleteLater();
        giveUp(reason);
    });

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    proc->setProcessEnvironment(env);
    QStringList args = { QStringLiteral("-n"), QStringLiteral("-c"), QStringLiteral("1"),
                         QStringLiteral("-W"), QStringLiteral("2") };
    if (!m_iface.isEmpty())
        args << QStringLiteral("-I") << m_iface;
    proc->start(QStringLiteral("ping"), args << ip, QIODevice::ReadOnly);
}

void ReachMonitor::giveUp(const QString &reason)
{
    stop();
    emit unavailable(reason);
}

QString ReachMonitor::parseGateway(const QString &routes, const QString &iface)
{
    // Iface Destination Gateway Flags RefCnt Use Metric Mask ...（地址为网络字节序的十六进制）
    QString best;
    uint bestMetric = 0;
    for (const QString &line : routes.split(QLatin1Char('\n'))) {
        const QStringList f = line.simplified().split(QLatin1Char(' '));
        if (f.size() < 8 || f.at(0) != iface || f.at(1) != QLatin1String("00000000")
            || f.at(7) != QLatin1String("00000000"))
            continue;
        const quint32 gw = f.at(2).toUInt(nullptr, 16);
        const uint metric = f.at(6).toUInt();
        if (gw == 0 || (!best.isEmpty() && metric >= bestMetric))
            continue;
        best = QHostAddress(qFromBigEndian(gw)).toString();
        bestMetric = metric;
    }
    return best;
}

double ReachMonitor::parseMs(const QString &output)
{
    static const QRegularExpression re(QStringLiteral("time[=<]([0-9.]+) ?ms"));
    const auto m = re.match(output);
    return m.hasMatch() ? m.captured(1).toDouble() : -1;
}
