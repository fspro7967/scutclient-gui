// SPDX-License-Identifier: AGPL-3.0-or-later
#include "interfacemodel.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QJSEngine>
#include <QNetworkInterface>
#include <QProcess>
#include <QProcessEnvironment>
#include <QQmlEngine>

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

// 运行只读查询命令；命令不存在、失败或超时返回空串
QString runQuery(const QString &program, const QStringList &args)
{
    QProcess p;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    p.setProcessEnvironment(env);
    p.start(program, args, QIODevice::ReadOnly);
    if (!p.waitForFinished(800)) {
        p.kill();
        p.waitForFinished(200);
        return {};
    }
    return p.exitCode() == 0 ? QString::fromUtf8(p.readAllStandardOutput()) : QString();
}

// 绑定到网卡后能否与公共 DNS 建立 TCP 连接（只握手，不发送数据）
bool canReachPublicDns(const QString &iface)
{
    const QByteArray dev = iface.toLocal8Bit();
    pollfd fds[2];
    nfds_t n = 0;
    bool ok = false;
    for (const char *ip : { "223.5.5.5", "119.29.29.29" }) {
        const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0)
            continue;
        sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(53);
        ::inet_pton(AF_INET, ip, &addr.sin_addr);
        if (::setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, dev.constData(), socklen_t(dev.size())) != 0
            || (::connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0 && errno != EINPROGRESS)) {
            ::close(fd);
            continue;
        }
        fds[n++] = { fd, POLLOUT, 0 };
    }
    QElapsedTimer timer;
    timer.start();
    for (nfds_t pending = n; pending > 0 && !ok;) {
        const int left = 700 - int(timer.elapsed());
        if (left <= 0 || ::poll(fds, n, left) <= 0)
            break;
        for (nfds_t i = 0; i < n; ++i) {
            if (fds[i].fd < 0 || !fds[i].revents)
                continue;
            int err = 0;
            socklen_t len = sizeof err;
            ok |= ::getsockopt(fds[i].fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0;
            ::close(fds[i].fd);
            fds[i].fd = -1; // poll 忽略负数
            --pending;
        }
    }
    for (nfds_t i = 0; i < n; ++i) {
        if (fds[i].fd >= 0)
            ::close(fds[i].fd);
    }
    return ok;
}

// 访问 server 时系统会选用的本机地址。UDP connect 只查路由表，不发送任何报文
QString localAddressTowards(const QString &server)
{
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(61440);
    if (::inet_pton(AF_INET, server.toLatin1().constData(), &addr.sin_addr) != 1)
        return {};
    const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return {};
    QString result;
    socklen_t len = sizeof addr;
    char buf[INET_ADDRSTRLEN];
    if (::connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof addr) == 0
        && ::getsockname(fd, reinterpret_cast<sockaddr *>(&addr), &len) == 0
        && ::inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof buf))
        result = QString::fromLatin1(buf);
    ::close(fd);
    return result;
}

} // namespace

InterfaceModel::InterfaceModel(QObject *parent)
    : QAbstractListModel(parent)
{
    if (!s_instance)
        s_instance = this;
    m_items = scan();
}

InterfaceModel::~InterfaceModel()
{
    if (s_instance == this)
        s_instance = nullptr;
}

InterfaceModel *InterfaceModel::create(QQmlEngine *, QJSEngine *)
{
    Q_ASSERT_X(s_instance, "InterfaceModel::create", "InterfaceModel must be created in main() first");
    QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
    return s_instance;
}

QList<InterfaceModel::Iface> InterfaceModel::scan()
{
    QList<Iface> list;
    const auto all = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &ni : all) {
        const auto flags = ni.flags();
        if (flags.testFlag(QNetworkInterface::IsLoopBack) || ni.name() == QLatin1String("lo"))
            continue;

        Iface it;
        it.name = ni.name();
        it.mac = ni.hardwareAddress().toLower();
        for (const QNetworkAddressEntry &a : ni.addressEntries()) {
            if (a.ip().protocol() == QAbstractSocket::IPv4Protocol) {
                it.ipv4 = a.ip().toString();
                break;
            }
        }
        it.isUp = flags.testFlag(QNetworkInterface::IsUp);
        it.isRunning = flags.testFlag(QNetworkInterface::IsRunning);
        it.isWireless = QFileInfo::exists(QStringLiteral("/sys/class/net/%1/wireless").arg(it.name))
            || ni.type() == QNetworkInterface::Wifi;
        it.isVirtual = QFileInfo::exists(QStringLiteral("/sys/devices/virtual/net/%1").arg(it.name));

        const QString kind = it.isWireless ? QStringLiteral("无线")
                           : it.isVirtual  ? QStringLiteral("虚拟")
                                           : QStringLiteral("有线");
        const QString status = it.isRunning ? QStringLiteral("已连接")
                             : it.isUp      ? QStringLiteral("未插网线")
                                            : QStringLiteral("已禁用");
        it.label = QStringLiteral("%1 · %2 · %3").arg(it.name, kind, status);
        list.append(it);
    }
    return list;
}

QString InterfaceModel::defaultInterfaceName()
{
    const QList<Iface> list = scan();
    const Iface *firstWired = nullptr;
    for (const Iface &it : list) {
        if (it.isWireless || it.isVirtual)
            continue;
        if (it.isRunning)
            return it.name;
        if (!firstWired)
            firstWired = &it;
    }
    return firstWired ? firstWired->name : QStringLiteral("eth0");
}

bool InterfaceModel::hasLink(const QString &iface)
{
    return QNetworkInterface::interfaceFromName(iface).flags().testFlag(QNetworkInterface::IsRunning);
}

QList<NicSelector::Nic> InterfaceModel::probe(const QString &udpServer)
{
    QList<NicSelector::Nic> nics;
    for (const Iface &it : scan()) {
        NicSelector::Nic n;
        n.name = it.name;
        n.mac = it.mac;
        n.ipv4 = it.ipv4;
        n.isRunning = it.isRunning;
        n.isWireless = it.isWireless;
        n.isVirtual = it.isVirtual;
        const QFileInfo driver(QStringLiteral("/sys/class/net/%1/device/driver").arg(it.name));
        if (driver.exists())
            n.driver = QFileInfo(driver.canonicalFilePath()).fileName();
        nics << n;
    }
    // 只有一个候选时无需比较，省去外部命令
    if (std::count_if(nics.cbegin(), nics.cend(), NicSelector::isEligible) < 2)
        return nics;

    auto dns = NicSelector::parseResolvectlDns(runQuery(QStringLiteral("resolvectl"), { QStringLiteral("dns") }));
    if (dns.isEmpty())
        dns = NicSelector::parseNmcliDns(runQuery(QStringLiteral("nmcli"),
                                                  { QStringLiteral("-t"), QStringLiteral("-f"),
                                                    QStringLiteral("GENERAL.DEVICE,IP4.DNS"),
                                                    QStringLiteral("device"), QStringLiteral("show") }));
    const QString local = localAddressTowards(udpServer);
    for (NicSelector::Nic &n : nics) {
        n.dns = dns.value(n.name);
        n.routesToServer = !local.isEmpty() && n.ipv4 == local;
    }
    return nics;
}

NetProfile::Snapshot InterfaceModel::probeProfiles(const QStringList &ifaces)
{
    const QString nmcli = QStringLiteral("nmcli");
    NetProfile::Snapshot s;
    s.devices = NetProfile::parseDevices(
        runQuery(nmcli, { QStringLiteral("-t"), QStringLiteral("-f"), QLatin1String(NetProfile::DeviceFields),
                          QStringLiteral("device"), QStringLiteral("show") }));
    QStringList uuids;
    for (const QString &iface : ifaces)
        uuids << s.devices.value(iface).available;
    uuids.removeDuplicates();
    if (!uuids.isEmpty())
        s.profiles = NetProfile::parseProfiles(
            runQuery(nmcli, QStringList{ QStringLiteral("-t"), QStringLiteral("-f"),
                                         QLatin1String(NetProfile::ProfileFields), QStringLiteral("connection"),
                                         QStringLiteral("show") } + uuids));
    return s;
}

bool InterfaceModel::hasInternet(const QString &iface)
{
    // NetworkManager 的检测会被代理软件（TUN/fake-ip）干扰而误报 limited，所以不通过时再直连一次
    return runQuery(QStringLiteral("nmcli"),
                    { QStringLiteral("-t"), QStringLiteral("-f"), QStringLiteral("GENERAL.IP4-CONNECTIVITY"),
                      QStringLiteral("device"), QStringLiteral("show"), iface })
               .contains(QLatin1String("(full)"))
        || canReachPublicDns(iface);
}

int InterfaceModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_items.size());
}

QVariant InterfaceModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_items.size())
        return {};
    const Iface &it = m_items.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
    case NameRole:       return it.name;
    case MacRole:        return it.mac;
    case Ipv4Role:       return it.ipv4;
    case IsUpRole:       return it.isUp;
    case IsRunningRole:  return it.isRunning;
    case IsWirelessRole: return it.isWireless;
    case IsVirtualRole:  return it.isVirtual;
    case LabelRole:      return it.label;
    }
    return {};
}

QHash<int, QByteArray> InterfaceModel::roleNames() const
{
    return {
        { NameRole, "name" },
        { MacRole, "mac" },
        { Ipv4Role, "ipv4" },
        { IsUpRole, "isUp" },
        { IsRunningRole, "isRunning" },
        { IsWirelessRole, "isWireless" },
        { IsVirtualRole, "isVirtual" },
        { LabelRole, "label" },
    };
}

void InterfaceModel::refresh()
{
    const int old = count();
    beginResetModel();
    m_items = scan();
    endResetModel();
    Q_UNUSED(old)
    // 数量不变也要通知：QML 中依赖 count 的绑定（如网卡连接状态）需要在每次扫描后重新求值
    emit countChanged();
}

int InterfaceModel::indexOf(const QString &name) const
{
    for (qsizetype i = 0; i < m_items.size(); ++i) {
        if (m_items.at(i).name == name)
            return int(i);
    }
    return -1;
}
