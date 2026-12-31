// SPDX-License-Identifier: AGPL-3.0-or-later
// 自动识别用于校园网认证的网卡：按连接状态、类型、IP、DNS、路由和名称打分排序。
// 纯逻辑，不读取系统状态（采集见 InterfaceModel::probe），便于单元测试。
#pragma once

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

namespace NicSelector {

struct Nic
{
    QString name;
    QString mac;
    QString ipv4;
    QString driver;              // 内核驱动名，未知为空
    QStringList dns;             // 该网卡上配置的 IPv4 DNS
    bool isRunning = false;      // 已插网线（IFF_RUNNING）
    bool isWireless = false;
    bool isVirtual = false;
    bool routesToServer = false; // 系统会经由它访问认证服务器
    bool isExcluded = false;     // 系统已判定不可能是校园网口（虚拟网卡、手机共享网络等，用于 Windows）
};

struct Hints
{
    QString dns;       // 设置里的校园网 DNS
    QString udpServer; // 设置里的认证服务器
    QString preferred; // 上次使用的网卡
    QString profile = {}; // 上次认证成功的网络配置 UUID（见 NetProfile）
};

struct Candidate
{
    QString name;
    int score = 0;
    QStringList reasons; // 中文，用于日志
};

// 与设置里的校园网 DNS 或认证服务器在同一个 /16
bool nearCampus(const QString &ip, const Hints &hints);

// 能否作为候选：已插网线的以太网口；排除无线、手机共享网络、容器/虚拟机/VPN 网卡
bool isEligible(const Nic &nic);

// 候选网卡，最可能的在前；同分时保持系统枚举顺序
QList<Candidate> rank(const QList<Nic> &nics, const Hints &hints);

// 解析 `resolvectl dns` / `nmcli -t -f GENERAL.DEVICE,IP4.DNS device show` 的输出：网卡名 → IPv4 DNS
QHash<QString, QStringList> parseResolvectlDns(const QString &output);
QHash<QString, QStringList> parseNmcliDns(const QString &output);

} // namespace NicSelector
