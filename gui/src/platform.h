// SPDX-License-Identifier: AGPL-3.0-or-later
// 与操作系统有关的部分：网卡与网络状态、权限、后端进程的启停、单实例等。
// 实现见 platform_linux.cpp 与 platform_win.cpp，其余源文件不直接调用系统接口。
#pragma once

#include "netprofile.h"
#include "nicselector.h"

#include <QList>
#include <QObject>
#include <QSettings>
#include <QString>
#include <QStringList>

class QCoreApplication;
class QProcess;
class QProcessEnvironment;

namespace Platform {

// ---------------------------------------------------------------- 网卡

struct Iface
{
    QString name;        // 标识，即传给后端的 --iface：Linux 为网卡名，Windows 为适配器 GUID
    QString displayName; // 显示给用户的名称：Windows 为“以太网”之类，Linux 与 name 相同
    QString mac;
    QString ipv4;
    bool isUp = false;      // 已启用
    bool isRunning = false; // 已插网线
    bool isWireless = false;
    bool isVirtual = false;
    QString label;          // 设置页列表里的一行文字，由 InterfaceModel 填写
};

// 枚举本机网卡（不含回环）
QList<Iface> interfaces();
// 网卡标识 → 显示名称；找不到时原样返回
QString displayName(const QString &iface);
// 网卡是否已插好网线；网卡不存在时为 false
bool hasLink(const QString &iface);
// 补全自动识别所需的特征（驱动、DNS、路由等）。Linux 上会短暂运行 resolvectl/nmcli
void probeDetails(QList<NicSelector::Nic> &nics, const QString &udpServer);
// 这些网卡上可用的系统网络配置；系统不支持多套配置时为空
NetProfile::Snapshot networkProfiles(const QStringList &ifaces);
// 能否经由该网卡访问互联网。最多阻塞约 1.5 秒
bool hasInternet(const QString &iface);
// 网卡默认路由的网关；没有则为空
QString gateway(const QString &iface);

// 一次 ping。finished 与 failed 至多发出其中一个、一次，之后对象自行销毁
class Ping : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;
    // iface 为空表示不绑定网卡
    static Ping *create(const QString &iface, const QString &ip, QObject *parent);
    virtual void start() = 0;
    virtual void cancel() = 0; // 放弃结果，对象随后自行销毁

signals:
    void finished(double ms);            // 往返时间，无响应时为 -1
    void failed(const QString &reason);  // 无法 ping（缺少程序或权限），不必再试
};

// ---------------------------------------------------------------- 权限

// 运行这个后端时能否收发 802.1X 报文
bool canCapture(const QString &backend);
// 没有权限时给用户看的说明
QString permissionProblem();

struct GrantCommand
{
    QString program;
    QStringList arguments;
    QString manual;  // 供用户在终端手动执行的等效命令
    QString problem; // 非空表示无法在程序内授权，内容是给用户看的原因
};
// 为后端授予权限要执行的命令
GrantCommand grantCommand(const QString &backend);

// 正在运行的、会与本程序冲突的客户端名称；没有则为空
QString conflictingClient();

// ---------------------------------------------------------------- 进程

// 可执行文件名：Windows 上加 .exe
QString executableName(const QString &base);
// 启动后端之前调用：保证 GUI 意外退出时后端也会发送 Logoff
void prepareBackend(QProcess *proc, QProcessEnvironment &env);
// 请后端发送 Logoff 并退出（不等待）
void requestStop(QProcess *proc);
// 用系统的 shell 在后台执行一条命令
bool runShellDetached(const QString &command);

// ---------------------------------------------------------------- 程序自身

QString instanceServerName(); // 单实例通信用的 QLocalServer 名称
QString instanceLockPath();
// 系统要求退出时（SIGTERM、注销、关机）正常结束事件循环，从而让后端发送 Logoff
void installQuitHandlers(QCoreApplication *app);
QSettings::Format settingsFormat();

} // namespace Platform
