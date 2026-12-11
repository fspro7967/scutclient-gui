// SPDX-License-Identifier: AGPL-3.0-or-later
// 读取文件能力（security.capability 扩展属性），判断后端是否具备 CAP_NET_RAW。
// 直接解析内核的 vfs_cap_data 结构，不依赖 libcap。
#pragma once

#include <QByteArray>
#include <QString>

namespace Capability {

constexpr int CapNetAdmin = 12;
constexpr int CapNetRaw = 13;

struct FileCaps
{
    bool valid = false;      // 是否成功解析出能力集
    int revision = 0;        // 1 / 2 / 3
    bool effective = false;  // VFS_CAP_FLAGS_EFFECTIVE（setcap 的 "e"）
    quint64 permitted = 0;
    quint64 inheritable = 0;
    quint32 rootId = 0;      // 仅 v3（命名空间文件能力）

    bool hasPermitted(int cap) const { return cap >= 0 && cap < 64 && (permitted >> cap) & 1u; }
    // 进程 exec 后是否真正获得该能力：permitted 中有，且设置了 effective 标志，
    // 且不是绑定到其它用户命名空间 root 的 v3 能力
    bool grants(int cap) const { return valid && effective && rootId == 0 && hasPermitted(cap); }
};

// 解析 vfs_cap_data 原始字节（小端）。格式非法时 valid=false。
FileCaps parseVfsCapData(const QByteArray &data);

// 读取文件的 security.capability；没有该属性或读取失败时 valid=false。
FileCaps readFileCaps(const QString &path);

// 当前进程是否以 root（euid 0）运行
bool isRoot();

// 以给定路径运行后端时能否打开 raw socket：root，或文件具有 cap_net_raw+ep
bool canUseRawSocket(const QString &binaryPath);

} // namespace Capability
