// SPDX-License-Identifier: AGPL-3.0-or-later
// ReachMonitor 测试：PATH 最前面放一个假 ping，不产生真实流量。
#include "reachmonitor.h"

#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using R = ReachMonitor;

class TestReachMonitor : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup() { qputenv("PATH", m_path); }

    void parseGateway();
    void parseMs();
    void bothReachable();
    void internetDown();
    void intranetDown();
    void silentGatewayIsNotAnOutage();
    void backupTarget();
    void occasionalLossIgnored();
    void noGateway();
    void pingMissing();
    void stopCancels();

private:
    void block(const QString &ip, bool on = true)
    {
        const QString path = m_tmp.filePath(QStringLiteral("no-") + ip);
        if (on)
            QVERIFY(QFile(path).open(QIODevice::WriteOnly));
        else
            QFile::remove(path);
    }
    void blockInternet(bool on = true)
    {
        block(QLatin1String(R::PrimaryIp), on);
        block(QLatin1String(R::BackupIp), on);
    }
    QStringList calls() const
    {
        QFile f(m_tmp.filePath(QStringLiteral("calls")));
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts)
                                           : QStringList();
    }

    QTemporaryDir m_tmp;
    QByteArray m_path = qgetenv("PATH");
    std::unique_ptr<ReachMonitor> m_monitor;
    const QString m_gw = QStringLiteral("10.0.0.1");
};

void TestReachMonitor::init()
{
#ifdef Q_OS_WIN
    // 其余用例靠 PATH 里的假 ping 脚本；Windows 直接调用系统的 ICMP 接口
    if (!QByteArray(QTest::currentTestFunction()).startsWith("parse"))
        QSKIP("needs a fake ping script");
#endif
    for (const QString &f : QDir(m_tmp.path()).entryList(QDir::Files))
        QFile::remove(m_tmp.filePath(f));
    QFile f(m_tmp.filePath(QStringLiteral("ping")));
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("#!/bin/sh\nD='" + m_tmp.path().toUtf8() + R"('
echo "$*" >> "$D/calls"
for ip; do :; done
[ -e "$D/no-$ip" ] && { echo "1 packets transmitted, 0 received, 100% packet loss"; exit 1; }
echo "64 bytes from $ip: icmp_seq=1 ttl=64 time=1.25 ms"
)");
    f.close();
    f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    qputenv("PATH", m_tmp.path().toLocal8Bit() + ':' + m_path);
    m_monitor = std::make_unique<ReachMonitor>();
    m_monitor->setProbe([this](const QString &) { return m_gw; }, 50, 20);
}

void TestReachMonitor::parseGateway()
{
    const QString routes = QStringLiteral(
        "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n"
        "eth0\t00000000\t01000A0A\t0003\t0\t0\t200\t00000000\t0\t0\t0\n"
        "eth0\t00000000\tFE12280A\t0003\t0\t0\t100\t00000000\t0\t0\t0\n"
        "usb0\t00000000\tD435A8C0\t0003\t0\t0\t50\t00000000\t0\t0\t0\n"
        "tun0\t00000000\t00000000\t0001\t0\t0\t0\t00000000\t0\t0\t0\n"
        "eth0\t0012280A\t00000000\t0001\t0\t0\t100\t00FEFFFF\t0\t0\t0\n");
    QCOMPARE(R::parseGateway(routes, QStringLiteral("eth0")), QStringLiteral("10.40.18.254")); // 跃点数小的
    QCOMPARE(R::parseGateway(routes, QStringLiteral("usb0")), QStringLiteral("192.168.53.212"));
    QCOMPARE(R::parseGateway(routes, QStringLiteral("tun0")), QString());
    QCOMPARE(R::parseGateway(routes, QStringLiteral("eth1")), QString());
    QCOMPARE(R::parseGateway(QString(), QStringLiteral("eth0")), QString());
}

void TestReachMonitor::parseMs()
{
    QCOMPARE(R::parseMs(QStringLiteral("64 bytes from 1.1.1.1: icmp_seq=1 ttl=64 time=0.587 ms")), 0.587);
    QCOMPARE(R::parseMs(QStringLiteral("1 packets transmitted, 0 received, 100% packet loss, time 0ms")), -1.0);
}

void TestReachMonitor::bothReachable()
{
    m_monitor->start(QStringLiteral("nic0"));
    QTRY_COMPARE(m_monitor->reach(), R::Reachable);
    QCOMPARE(m_monitor->gateway().ip, m_gw);
    QCOMPARE(m_monitor->gateway().status, R::Ok);
    QCOMPARE(m_monitor->internet().ip, QString::fromLatin1(R::PrimaryIp));
    QCOMPARE(m_monitor->internet().ms, 1.25);
    QVERIFY(calls().contains(QStringLiteral("-n -c 1 -W 2 -I nic0 10.0.0.1")));
    QVERIFY(calls().contains(QStringLiteral("-n -c 1 -W 2 -I nic0 114.114.114.114")));
    QVERIFY(!calls().join(QLatin1Char(' ')).contains(QLatin1String(R::BackupIp))); // 114 正常时不用备用地址
}

void TestReachMonitor::internetDown()
{
    m_monitor->start(QStringLiteral("nic0"));
    QTRY_COMPARE(m_monitor->reach(), R::Reachable);
    blockInternet();
    QTRY_COMPARE(m_monitor->reach(), R::NoInternet);
    QCOMPARE(m_monitor->gateway().status, R::Ok);
    blockInternet(false);
    QTRY_COMPARE(m_monitor->reach(), R::Reachable);
}

void TestReachMonitor::intranetDown()
{
    m_monitor->start(QStringLiteral("nic0"));
    QTRY_COMPARE(m_monitor->reach(), R::Reachable);
    // 外网先断、网关晚一轮断：不能先误报成“外网不通”
    QList<R::Reach> seen;
    connect(m_monitor.get(), &R::updated, this, [&] {
        seen << m_monitor->reach();
        if (m_monitor->internet().misses == 1)
            block(m_gw);
    });
    blockInternet();
    QTRY_COMPARE(m_monitor->reach(), R::NoIntranet);
    QVERIFY(!seen.contains(R::NoInternet));
    block(m_gw, false); // 网关先恢复
    QTRY_COMPARE(m_monitor->reach(), R::NoInternet);
    m_monitor->disconnect(this);
}

void TestReachMonitor::silentGatewayIsNotAnOutage()
{
    block(m_gw);
    m_monitor->start(QStringLiteral("nic0"));
    QTRY_COMPARE(m_monitor->gateway().status, R::Fail);
    QCOMPARE(m_monitor->reach(), R::Reachable);
    QVERIFY(!m_monitor->gateway().replied);
    blockInternet();
    QTRY_COMPARE(m_monitor->reach(), R::NoInternet); // 网关从未回应过，不能断言内网不通
}

void TestReachMonitor::backupTarget()
{
    block(QLatin1String(R::PrimaryIp));
    m_monitor->start(QStringLiteral("nic0"));
    QTRY_COMPARE(m_monitor->reach(), R::Reachable);
    QCOMPARE(m_monitor->internet().ip, QString::fromLatin1(R::BackupIp));
}

void TestReachMonitor::occasionalLossIgnored()
{
    m_monitor->start(QStringLiteral("nic0"));
    QTRY_COMPARE(m_monitor->reach(), R::Reachable);
    int worst = 0;
    connect(m_monitor.get(), &R::updated, this, [&] {
        worst = qMax(worst, m_monitor->internet().misses);
        blockInternet(m_monitor->internet().misses < 2); // 连续丢两次就恢复
        QCOMPARE(m_monitor->reach(), R::Reachable);
    });
    QTRY_COMPARE(worst, 2);
    QTest::qWait(500);
    QCOMPARE(worst, 2);
    m_monitor->disconnect(this);
}

void TestReachMonitor::noGateway()
{
    m_monitor->setProbe([](const QString &) { return QString(); }, 50, 20);
    m_monitor->start(QString());
    QTRY_COMPARE(m_monitor->reach(), R::Reachable);
    QVERIFY(m_monitor->gateway().ip.isEmpty());
    QVERIFY(calls().contains(QStringLiteral("-n -c 1 -W 2 114.114.114.114"))); // 不绑定网卡
}

void TestReachMonitor::pingMissing()
{
    qputenv("PATH", "/nonexistent");
    QSignalSpy spy(m_monitor.get(), &R::unavailable);
    m_monitor->start(QStringLiteral("nic0"));
    QTRY_COMPARE(spy.count(), 1);
    QTest::qWait(200);
    QCOMPARE(spy.count(), 1); // 不再反复尝试
    QCOMPARE(m_monitor->reach(), R::Pending);
}

void TestReachMonitor::stopCancels()
{
    m_monitor->start(QStringLiteral("nic0"));
    QTRY_COMPARE(m_monitor->reach(), R::Reachable);
    m_monitor->stop();
    QCOMPARE(m_monitor->reach(), R::Pending);
    QVERIFY(m_monitor->internet().ip.isEmpty());
    const auto n = calls().size();
    QTest::qWait(200);
    QCOMPARE(calls().size(), n);
}

QTEST_GUILESS_MAIN(TestReachMonitor)
#include "tst_reachmonitor.moc"
