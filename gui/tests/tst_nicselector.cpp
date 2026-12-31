// SPDX-License-Identifier: AGPL-3.0-or-later
// 网卡自动识别的单元测试：候选筛选、排序与 DNS 查询输出解析。
#include "netprofile.h"
#include "nicselector.h"

#include <QtTest>

using namespace NicSelector;

namespace {

const Hints campus{ QStringLiteral("222.201.130.30"), QStringLiteral("202.38.210.131"), QString() };

Nic wired(const QString &name, const QString &ip = QStringLiteral("10.0.0.2"), const QStringList &dns = {})
{
    Nic n;
    n.name = name;
    n.mac = QStringLiteral("00:16:3e:00:00:01");
    n.ipv4 = ip;
    n.dns = dns;
    n.isRunning = true;
    return n;
}

Nic virt(const QString &name)
{
    Nic n = wired(name);
    n.isVirtual = true;
    return n;
}

QStringList names(const QList<Nic> &nics, const Hints &h = campus)
{
    QStringList out;
    for (const Candidate &c : rank(nics, h))
        out << c.name;
    return out;
}

} // namespace

class TestNicSelector : public QObject
{
    Q_OBJECT

private slots:
    void excludesUnsuitable()
    {
        Nic unplugged = wired(QStringLiteral("eth0"));
        unplugged.isRunning = false;
        Nic wifi = wired(QStringLiteral("wlp0s20f3"));
        wifi.isWireless = true;
        Nic tun = virt(QStringLiteral("Mihomo"));
        tun.mac.clear();
        Nic phone = wired(QStringLiteral("enx0a1b2c3d4e5f"));
        phone.driver = QStringLiteral("rndis_host");
        QVERIFY(names({ unplugged, wifi, tun, phone, wired(QStringLiteral("usb0")), virt(QStringLiteral("docker0")),
                        virt(QStringLiteral("br-ec3df7b5c422")), virt(QStringLiteral("virbr0")),
                        virt(QStringLiteral("vethab12")), virt(QStringLiteral("tailscale0")) }).isEmpty());

        // Windows：名称是 GUID，看不出类型，由平台层判定
        Nic vmnet = wired(QStringLiteral("{0A1B2C3D-0000-0000-0000-000000000001}"));
        const Nic cable = wired(QStringLiteral("{0A1B2C3D-0000-0000-0000-000000000002}"));
        vmnet.isExcluded = true;
        QCOMPARE(names({ vmnet, cable }), QStringList{ cable.name });
    }

    void keepsBridgeAsLastResort()
    {
        QCOMPARE(names({ virt(QStringLiteral("br0")), wired(QStringLiteral("enp3s0"), QString()) }),
                 QStringList({ "enp3s0", "br0" }));
    }

    void ranking_data()
    {
        QTest::addColumn<QString>("otherIp");
        QTest::addColumn<QStringList>("otherDns");
        QTest::addColumn<QString>("campusIp");
        QTest::addColumn<QStringList>("campusDns");
        const QString lan = QStringLiteral("192.168.1.5");
        const QString ten = QStringLiteral("10.0.0.2");
        const QStringList dns{ QStringLiteral("222.201.130.30") };
        QTest::newRow("dns match") << ten << QStringList{ "8.8.8.8" } << ten << dns;
        QTest::newRow("dns same network") << ten << QStringList{ "8.8.8.8" } << ten << QStringList{ "222.201.130.33" };
        QTest::newRow("campus ip") << ten << QStringList() << QStringLiteral("222.201.5.6") << QStringList();
        QTest::newRow("has ip") << QString() << QStringList() << ten << QStringList();
        QTest::newRow("link-local ip") << QStringLiteral("169.254.3.4") << QStringList() << ten << QStringList();
        QTest::newRow("home router") << lan << QStringList() << ten << QStringList();
    }
    void ranking()
    {
        QFETCH(QString, otherIp);
        QFETCH(QStringList, otherDns);
        QFETCH(QString, campusIp);
        QFETCH(QStringList, campusDns);
        // 正确的网卡枚举在后面，只能靠特征胜出
        QCOMPARE(names({ wired(QStringLiteral("enp1s0"), otherIp, otherDns),
                         wired(QStringLiteral("enp2s0"), campusIp, campusDns) }).constFirst(),
                 QStringLiteral("enp2s0"));
    }

    void preferredAndRoute()
    {
        const Nic a = wired(QStringLiteral("enp1s0"));
        Nic b = wired(QStringLiteral("enp2s0"));
        QCOMPARE(names({ a, b }), QStringList({ "enp1s0", "enp2s0" })); // 同分保持原顺序
        Hints h = campus;
        h.preferred = b.name;
        QCOMPARE(names({ a, b }, h).constFirst(), b.name);
        // 现在的 DNS 特征比“上次使用”更可信
        QCOMPARE(names({ wired(a.name, a.ipv4, { campus.dns }), b }, h).constFirst(), a.name);
        b.routesToServer = true;
        QCOMPARE(names({ a, b }).constFirst(), b.name);
    }

    void emptyHints()
    {
        QCOMPARE(names({ wired(QStringLiteral("enp1s0")) }, {}), QStringList({ "enp1s0" }));
    }

    void parseDns()
    {
        const auto r = parseResolvectlDns(QStringLiteral(
            "Global:\nLink 2 (enp3s0): 222.201.130.30 2001:db8::1 1.1.1.1#one.one.one.one\nLink 3 (wlp2s0):\n"));
        QCOMPARE(r.size(), 1);
        QCOMPARE(r.value(QStringLiteral("enp3s0")), QStringList({ "222.201.130.30", "1.1.1.1" }));

        const auto n = parseNmcliDns(QStringLiteral(
            "GENERAL.DEVICE:enp3s0\nIP4.DNS[1]:222.201.130.30\nIP4.DNS[2]:222.201.130.33\n\nGENERAL.DEVICE:lo\n"));
        QCOMPARE(n.size(), 1);
        QCOMPARE(n.value(QStringLiteral("enp3s0")), QStringList({ "222.201.130.30", "222.201.130.33" }));
    }

    // 输出格式取自 nmcli 1.54 的真实输出
    void parseProfilesAndPlan()
    {
        NetProfile::Snapshot s;
        s.devices = NetProfile::parseDevices(QStringLiteral(
            "GENERAL.DEVICE:eth0\nGENERAL.CON-UUID:\n"
            "CONNECTIONS.AVAILABLE-CONNECTIONS[1]:u1 | GeneralDHCP\nCONNECTIONS.AVAILABLE-CONNECTIONS[2]:u2 | SCUT_STU_DORM\n"
            "CONNECTIONS.AVAILABLE-CONNECTIONS[3]:u3 | 星英宽带拨号\nCONNECTIONS.AVAILABLE-CONNECTIONS[4]:u4 | Office\n\n"
            "GENERAL.DEVICE:wlan0\nGENERAL.CON-UUID:w1\n"));
        QCOMPARE(s.devices.value(QStringLiteral("eth0")).available, QStringList({ "u1", "u2", "u3", "u4" }));
        QVERIFY(s.devices.value(QStringLiteral("eth0")).activeUuid.isEmpty());
        QCOMPARE(s.devices.value(QStringLiteral("wlan0")).activeUuid, QStringLiteral("w1"));

        s.profiles = NetProfile::parseProfiles(QStringLiteral(
            "connection.id:GeneralDHCP\nconnection.uuid:u1\nconnection.type:802-3-ethernet\nconnection.timestamp:1798532521\n"
            "802-3-ethernet.mac-address:\nipv4.method:auto\nipv4.addresses:\nipv4.dns:\n\n"
            "connection.id:SCUT_STU_DORM\nconnection.uuid:u2\nconnection.type:802-3-ethernet\nconnection.timestamp:0\n"
            "802-3-ethernet.mac-address:00:16:3E:00:00:01\nipv4.method:manual\nipv4.addresses:10.0.0.8/23\n"
            "ipv4.dns:202.38.193.33,202.112.17.33\n\n"
            "connection.id:星英宽带拨号\nconnection.uuid:u3\nconnection.type:pppoe\nipv4.method:auto\n\n"
            "connection.id:Office\nconnection.uuid:u4\nconnection.type:802-3-ethernet\nipv4.method:manual\n"
            "ipv4.addresses:192.168.9.9/24\nipv4.dns:8.8.8.8\n\n"
            "connection.id:wifi\nconnection.uuid:u5\nconnection.type:802-11-wireless\n"));
        QCOMPARE(s.profiles.size(), 4);
        const NetProfile::Profile dorm = s.profiles.value(QStringLiteral("u2"));
        QVERIFY(dorm.manual && dorm.boundToMac && !dorm.usedBefore && !dorm.pppoe);
        QCOMPARE(dorm.address, QStringLiteral("10.0.0.8"));
        QCOMPARE(dorm.dns, QStringList({ "202.38.193.33", "202.112.17.33" }));

        auto uuids = [&s](const Hints &h) {
            QStringList out;
            for (const auto &a : NetProfile::plan({ { QStringLiteral("eth0"), 100, {} } }, s, h))
                out << a.uuid;
            return out;
        };
        QCOMPARE(uuids(campus), QStringList({ "u2", "u1", "u3" })); // 无关的静态 IP 被排除，拨号最后
        Hints h = campus;
        h.profile = QStringLiteral("u1"); // 上次认证成功的优先
        QCOMPARE(uuids(h), QStringList({ "u1", "u2", "u3" }));
        s.devices[QStringLiteral("eth0")].activeUuid = QStringLiteral("u4"); // 用户自己启用的不排除
        QVERIFY(uuids(campus).contains(QStringLiteral("u4")));
    }

    void planWithoutNetworkManager()
    {
        const auto plan = NetProfile::plan({ { QStringLiteral("eth0"), 100, {} }, { QStringLiteral("eth1"), 90, {} } }, {}, campus);
        QCOMPARE(plan.size(), 2);
        QCOMPARE(plan.at(0).iface, QStringLiteral("eth0"));
        QCOMPARE(plan.at(0).kind, NetProfile::Keep);
    }
};

QTEST_GUILESS_MAIN(TestNicSelector)
#include "tst_nicselector.moc"
