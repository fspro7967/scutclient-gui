// SPDX-License-Identifier: AGPL-3.0-or-later
// 系统（NetworkManager）里已保存的有线与拨号配置：识别哪个适合校园网，并与网卡组合成尝试顺序。
// 纯逻辑，不运行命令（采集见 InterfaceModel::probeProfiles），便于单元测试。
#pragma once

#include "nicselector.h"

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

namespace NetProfile {

struct Profile
{
    QString uuid;
    QString name;
    bool pppoe = false;
    bool manual = false;     // 静态 IP
    bool boundToMac = false; // 限定了网卡 MAC
    bool usedBefore = false;
    QString address;         // 第一个静态地址，不含前缀长度
    QStringList dns;
};

struct Device
{
    QString activeUuid;    // 当前启用的配置，没有则为空
    QStringList available; // NetworkManager 认为可在该网卡上启用的配置
};

struct Snapshot
{
    QHash<QString, Device> devices;   // 网卡名 → 状态
    QHash<QString, Profile> profiles; // uuid → 配置
};

enum Kind {
    Keep,   // 不改动网络配置（没有可用配置、未使用 NetworkManager，或关闭了自动切换）
    Static,
    Dhcp,
    Pppoe,
};

// 一次尝试：在 iface 上启用 uuid，然后认证（拨号则启用后即联网）
struct Attempt
{
    QString iface;
    Kind kind = Keep;
    QString uuid;
    QString name;
    int score = 0;
    QStringList reasons; // 中文，用于日志
};

// 网卡与配置的组合，最可能的在前；拨号总在最后
QList<Attempt> plan(const QList<NicSelector::Candidate> &nics, const Snapshot &snapshot,
                    const NicSelector::Hints &hints);

// 解析 `nmcli -t -f <字段> device show` / `nmcli -t -f <字段> connection show <uuid>...`
extern const char *const DeviceFields;
extern const char *const ProfileFields;
QHash<QString, Device> parseDevices(const QString &output);
QHash<QString, Profile> parseProfiles(const QString &output);

} // namespace NetProfile
