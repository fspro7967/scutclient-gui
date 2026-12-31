// SPDX-License-Identifier: AGPL-3.0-or-later
// 内网 / 外网可达性检测：上线后定时 ping 网关和公共 DNS。
// 网线检测只能说明网卡到对端设备是通的，这里用来发现上游断开。
#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>

namespace Platform {
class Ping;
}

class ReachMonitor : public QObject
{
    Q_OBJECT

public:
    enum Status { Unknown, Ok, Fail };
    enum Reach {
        Pending,    // 尚无结论
        Reachable,
        NoInternet, // 外网无响应；网关正常，或网关从不回应 ping 而无法判断
        NoIntranet, // 网关和外网都无响应
    };

    struct Target
    {
        QString ip;
        Status status = Unknown;
        double ms = -1;       // 最近一次的往返时间
        int misses = 0;       // 连续无响应次数
        bool replied = false; // 本次上线后回应过：不少网关从不回应 ping，不能据此判断断网
    };

    static constexpr const char *PrimaryIp = "114.114.114.114";
    static constexpr const char *BackupIp = "223.5.5.5"; // 有的网络里 114 不回应 ping，用它复核

    explicit ReachMonitor(QObject *parent = nullptr);
    ~ReachMonitor() override;

    // iface 为空表示不绑定网卡。绑定后不受代理软件（TUN）影响
    void start(const QString &iface);
    void stop();

    const Target &gateway() const { return m_gateway; }
    const Target &internet() const { return m_internet; }
    Reach reach() const { return m_reach; }

    // 替换网关读取与间隔（测试用）；intervalMs 为 0 时不检测
    void setProbe(std::function<QString(const QString &)> gateway, int intervalMs, int retryMs);
    // 演示状态（截图）：直接给出结果，不检测
    void preset(const Target &gateway, const Target &internet, Reach reach);

    // 从 /proc/net/route 的内容取某网卡默认路由的网关；没有则为空
    static QString parseGateway(const QString &routes, const QString &iface);
    // ping 输出里的往返时间（毫秒）；没有则为 -1
    static double parseMs(const QString &output);

signals:
    void updated();
    void unavailable(const QString &reason); // 无法运行 ping，已停止检测

private:
    void round();
    void finishOne();
    void ping(const QString &ip, std::function<void(double ms)> done); // 无响应时 ms 为 -1
    void giveUp(const QString &reason);
    void clear();
    static void record(Target &target, double ms);

    std::function<QString(const QString &)> m_readGateway;
    int m_intervalMs;
    int m_retryMs;
    QTimer m_timer;
    QList<Platform::Ping *> m_pings;
    QString m_iface;
    int m_outstanding = 0;
    Target m_gateway;
    Target m_internet;
    Reach m_reach = Pending;
};
