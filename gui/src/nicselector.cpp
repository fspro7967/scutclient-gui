// SPDX-License-Identifier: AGPL-3.0-or-later
#include "nicselector.h"

#include <QHostAddress>
#include <QRegularExpression>

#include <algorithm>

namespace NicSelector {

namespace {

bool isIPv4(const QString &s)
{
    return QHostAddress(s).protocol() == QAbstractSocket::IPv4Protocol;
}

bool inSubnet(const QString &ip, const QString &net, int prefix)
{
    const QHostAddress a(ip);
    const QHostAddress n(net);
    return a.protocol() == QAbstractSocket::IPv4Protocol && n.protocol() == QAbstractSocket::IPv4Protocol
        && a.isInSubnet(n, prefix);
}

} // namespace

bool nearCampus(const QString &ip, const Hints &h)
{
    return inSubnet(ip, h.dns, 16) || inSubnet(ip, h.udpServer, 16);
}

bool isEligible(const Nic &nic)
{
    // 容器、虚拟机、VPN/代理创建的网卡。网桥 br0、VLAN、bond 等可能承载真实网线，不在此列
    static const QRegularExpression virtualName(QStringLiteral(
        "^(docker|br-|veth|virbr|vnet|vmnet|vboxnet|lxc|lxd|cni|flannel|cali|podman|tun|tap|wg|tailscale|zt|ppp)"));
    // 手机 USB 共享网络也显示为“已连接的有线网卡”，但不会通向校园网交换机
    static const QRegularExpression tetherName(QStringLiteral("^usb\\d+$"));
    static const QStringList tetherDrivers = { QStringLiteral("rndis_host"), QStringLiteral("ipheth") };

    return nic.isRunning && !nic.isWireless && !nic.isExcluded && !nic.mac.isEmpty()
        && !(nic.isVirtual && virtualName.match(nic.name).hasMatch())
        && !tetherName.match(nic.name).hasMatch() && !tetherDrivers.contains(nic.driver);
}

QList<Candidate> rank(const QList<Nic> &nics, const Hints &hints)
{
    QList<Candidate> list;
    for (const Nic &nic : nics) {
        if (!isEligible(nic))
            continue;
        Candidate c;
        c.name = nic.name;
        auto add = [&c](int score, const QString &reason) {
            c.score += score;
            c.reasons << reason;
        };

        if (!nic.isVirtual)
            add(100, QStringLiteral("物理网卡"));

        // 后端必须有 IPv4 地址才能建立 Dr.com 会话；169.254.x.x 说明没有拿到有效地址
        if (inSubnet(nic.ipv4, QStringLiteral("169.254.0.0"), 16)) {
            c.reasons << QStringLiteral("仅有链路本地地址");
        } else if (isIPv4(nic.ipv4)) {
            add(40, QStringLiteral("IP %1").arg(nic.ipv4));
            if (nearCampus(nic.ipv4, hints))
                add(30, QStringLiteral("IP 属于校园网段"));
            else if (inSubnet(nic.ipv4, QStringLiteral("192.168.0.0"), 16))
                add(-15, QStringLiteral("像是家用路由器网段"));
        } else {
            c.reasons << QStringLiteral("没有 IPv4 地址");
        }

        if (!hints.dns.isEmpty() && nic.dns.contains(hints.dns))
            add(60, QStringLiteral("DNS 与设置一致"));
        else if (std::any_of(nic.dns.begin(), nic.dns.end(), [&](const QString &d) { return nearCampus(d, hints); }))
            add(30, QStringLiteral("DNS 属于校园网段"));

        if (nic.routesToServer)
            add(20, QStringLiteral("可路由到认证服务器"));
        if (nic.name == hints.preferred)
            add(25, QStringLiteral("上次使用"));
        if (nic.name.startsWith(QLatin1String("en")) || nic.name.startsWith(QLatin1String("eth")))
            add(10, QStringLiteral("以太网卡命名"));
        list << c;
    }
    std::stable_sort(list.begin(), list.end(),
                     [](const Candidate &a, const Candidate &b) { return a.score > b.score; });
    return list;
}

QHash<QString, QStringList> parseResolvectlDns(const QString &output)
{
    // Link 2 (enp3s0): 222.201.130.30 2001:db8::1
    static const QRegularExpression re(QStringLiteral(R"(^Link \d+ \(([^)]+)\):(.*)$)"));
    QHash<QString, QStringList> map;
    for (const QString &line : output.split(QLatin1Char('\n'))) {
        const auto m = re.match(line);
        if (!m.hasMatch())
            continue;
        for (QString addr : m.captured(2).split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
            addr = addr.section(QLatin1Char('#'), 0, 0); // 地址后可能带 #DoT 主机名
            if (isIPv4(addr))
                map[m.captured(1)] << addr;
        }
    }
    return map;
}

QHash<QString, QStringList> parseNmcliDns(const QString &output)
{
    // GENERAL.DEVICE:enp3s0
    // IP4.DNS[1]:222.201.130.30
    QHash<QString, QStringList> map;
    QString device;
    for (const QString &line : output.split(QLatin1Char('\n'))) {
        const QString value = line.section(QLatin1Char(':'), 1).trimmed();
        if (line.startsWith(QLatin1String("GENERAL.DEVICE:")))
            device = value;
        else if (line.startsWith(QLatin1String("IP4.DNS")) && !device.isEmpty() && isIPv4(value))
            map[device] << value;
    }
    return map;
}

} // namespace NicSelector
