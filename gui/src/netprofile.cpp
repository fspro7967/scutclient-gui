// SPDX-License-Identifier: AGPL-3.0-or-later
#include "netprofile.h"

#include <QRegularExpression>

#include <algorithm>
#include <optional>
#include <utility>

namespace NetProfile {

const char *const DeviceFields = "GENERAL.DEVICE,GENERAL.CON-UUID,CONNECTIONS.AVAILABLE-CONNECTIONS";
const char *const ProfileFields = "connection.id,connection.uuid,connection.type,connection.timestamp,"
                                  "802-3-ethernet.mac-address,ipv4.method,ipv4.addresses,ipv4.dns";

namespace {

// 评估一个配置；不应自动启用时返回空
std::optional<Attempt> evaluate(const Profile &p, bool active, const NicSelector::Hints &hints)
{
    static const QRegularExpression campusName(QStringLiteral("scut|华工|华南理工|校园|宿舍|dorm|campus"),
                                               QRegularExpression::CaseInsensitiveOption);
    Attempt a;
    a.uuid = p.uuid;
    a.name = p.name;
    a.kind = p.pppoe ? Pppoe : p.manual ? Static : Dhcp;
    auto add = [&a](int score, const QString &reason) {
        a.score += score;
        a.reasons << reason;
    };

    bool campus = false;
    if (!hints.dns.isEmpty() && p.dns.contains(hints.dns)) {
        add(60, QStringLiteral("DNS 与设置一致"));
        campus = true;
    } else if (std::any_of(p.dns.begin(), p.dns.end(),
                           [&](const QString &d) { return NicSelector::nearCampus(d, hints); })) {
        add(30, QStringLiteral("DNS 属于校园网段"));
        campus = true;
    }
    if (NicSelector::nearCampus(p.address, hints)) {
        add(30, QStringLiteral("静态 IP 属于校园网段"));
        campus = true;
    }
    if (campusName.match(p.name).hasMatch()) {
        add(30, QStringLiteral("名称像校园网"));
        campus = true;
    }
    if (p.uuid == hints.profile) {
        add(100, QStringLiteral("上次认证成功"));
        campus = true;
    }
    // 看不出与校园网有关的静态 IP 可能属于别的网络，擅自启用会造成地址冲突
    if (p.manual && !campus && !active)
        return std::nullopt;

    if (p.manual)
        add(20, QStringLiteral("静态 IP %1").arg(p.address));
    if (p.boundToMac)
        add(10, QStringLiteral("绑定了这块网卡"));
    if (active)
        add(15, QStringLiteral("正在使用"));
    if (p.usedBefore)
        add(5, QStringLiteral("曾经使用过"));
    return a;
}

} // namespace

QList<Attempt> plan(const QList<NicSelector::Candidate> &nics, const Snapshot &snapshot,
                    const NicSelector::Hints &hints)
{
    QList<Attempt> all;
    for (const NicSelector::Candidate &nic : nics) {
        const Device dev = snapshot.devices.value(nic.name);
        QList<Attempt> own;
        for (const QString &uuid : dev.available) {
            const auto it = snapshot.profiles.constFind(uuid);
            if (it == snapshot.profiles.cend())
                continue;
            if (auto a = evaluate(*it, uuid == dev.activeUuid, hints))
                own << *a;
        }
        std::stable_sort(own.begin(), own.end(), [](const Attempt &a, const Attempt &b) { return a.score > b.score; });

        // 多个 DHCP 配置拿到的结果相同，每块网卡只试最可能的一个
        bool haveDhcp = false;
        bool haveEthernet = false;
        for (Attempt a : std::as_const(own)) {
            if (a.kind == Dhcp && std::exchange(haveDhcp, true))
                continue;
            haveEthernet |= a.kind != Pppoe;
            a.iface = nic.name;
            a.score += nic.score;
            a.reasons = nic.reasons + a.reasons;
            all << a;
        }
        if (!haveEthernet) {
            Attempt keep;
            keep.iface = nic.name;
            keep.score = nic.score;
            keep.reasons = nic.reasons;
            all << keep;
        }
    }
    std::stable_sort(all.begin(), all.end(), [](const Attempt &a, const Attempt &b) {
        if ((a.kind == Pppoe) != (b.kind == Pppoe))
            return b.kind == Pppoe;
        return a.score > b.score;
    });
    return all;
}

QHash<QString, Device> parseDevices(const QString &output)
{
    QHash<QString, Device> map;
    QString name;
    for (const QString &line : output.split(QLatin1Char('\n'))) {
        const QString key = line.section(QLatin1Char(':'), 0, 0);
        const QString value = line.section(QLatin1Char(':'), 1).trimmed();
        if (key == QLatin1String("GENERAL.DEVICE")) {
            name = value;
            map.insert(name, {});
        } else if (name.isEmpty() || value.isEmpty()) {
            continue;
        } else if (key == QLatin1String("GENERAL.CON-UUID")) {
            map[name].activeUuid = value;
        } else if (key.startsWith(QLatin1String("CONNECTIONS.AVAILABLE-CONNECTIONS"))) {
            // <uuid> | <名称>
            map[name].available << value.section(QLatin1Char('|'), 0, 0).trimmed();
        }
    }
    return map;
}

QHash<QString, Profile> parseProfiles(const QString &output)
{
    QHash<QString, Profile> map;
    Profile p;
    QString type;
    auto commit = [&] {
        p.pppoe = type == QLatin1String("pppoe");
        if (!p.uuid.isEmpty() && (p.pppoe || type == QLatin1String("802-3-ethernet")))
            map.insert(p.uuid, p);
        p = {};
        type.clear();
    };
    for (const QString &line : output.split(QLatin1Char('\n'))) {
        if (line.trimmed().isEmpty()) { // 各配置之间以空行分隔
            commit();
            continue;
        }
        const QString key = line.section(QLatin1Char(':'), 0, 0);
        const QString value = line.section(QLatin1Char(':'), 1).trimmed();
        if (key == QLatin1String("connection.id"))
            p.name = value;
        else if (key == QLatin1String("connection.uuid"))
            p.uuid = value;
        else if (key == QLatin1String("connection.type"))
            type = value;
        else if (key == QLatin1String("connection.timestamp"))
            p.usedBefore = value.toLongLong() > 0;
        else if (key == QLatin1String("802-3-ethernet.mac-address"))
            p.boundToMac = !value.isEmpty();
        else if (key == QLatin1String("ipv4.method"))
            p.manual = value == QLatin1String("manual");
        else if (key == QLatin1String("ipv4.addresses"))
            p.address = value.section(QLatin1Char(','), 0, 0).section(QLatin1Char('/'), 0, 0).trimmed();
        else if (key == QLatin1String("ipv4.dns"))
            for (const QString &d : value.split(QLatin1Char(','), Qt::SkipEmptyParts))
                p.dns << d.trimmed();
    }
    commit();
    return map;
}

} // namespace NetProfile
