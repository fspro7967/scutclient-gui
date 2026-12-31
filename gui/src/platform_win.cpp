// SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <icmpapi.h>
#include <tlhelp32.h>

#include <QCryptographicHash>
#include <QDir>
#include <QGuiApplication>
#include <QHash>
#include <QHostAddress>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QWinEventNotifier>

#include <algorithm>
#include <cstring>
#include <vector>

namespace Platform {

namespace {

struct Adapter
{
    Iface iface;
    QString description;
    QStringList dns;
    QString gateway;
    DWORD index = 0;
};

QString ipv4Of(const SOCKET_ADDRESS &a)
{
    if (!a.lpSockaddr || a.lpSockaddr->sa_family != AF_INET)
        return {};
    const auto *sin = reinterpret_cast<const sockaddr_in *>(a.lpSockaddr);
    return QHostAddress(ntohl(sin->sin_addr.s_addr)).toString();
}

QList<Adapter> adapters()
{
    // 虚拟网卡多数会如实报告自己不是硬件，这里补上报告不准的
    static const QRegularExpression virtualName(
        QStringLiteral("VMware Virtual|VirtualBox Host|Hyper-V Virtual|TAP-|Wintun|WireGuard|Radmin|Npcap|Bluetooth"),
        QRegularExpression::CaseInsensitiveOption);

    std::vector<BYTE> buf(32 * 1024);
    ULONG size = ULONG(buf.size());
    ULONG rc = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 4 && rc == ERROR_BUFFER_OVERFLOW; ++i) {
        buf.resize(size);
        rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_INCLUDE_GATEWAYS,
                                  nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data()), &size);
    }
    QList<Adapter> list;
    if (rc != NO_ERROR)
        return list;

    for (auto *a = reinterpret_cast<const IP_ADAPTER_ADDRESSES *>(buf.data()); a; a = a->Next) {
        if (a->IfType != IF_TYPE_ETHERNET_CSMACD && a->IfType != IF_TYPE_IEEE80211)
            continue; // 回环、隧道、拨号等

        Adapter it;
        it.index = a->IfIndex;
        it.description = QString::fromWCharArray(a->Description);
        it.iface.name = QString::fromLatin1(a->AdapterName);
        it.iface.displayName = QString::fromWCharArray(a->FriendlyName);
        QStringList mac;
        for (ULONG i = 0; i < a->PhysicalAddressLength; ++i)
            mac << QStringLiteral("%1").arg(a->PhysicalAddress[i], 2, 16, QLatin1Char('0'));
        it.iface.mac = mac.join(QLatin1Char(':'));
        for (auto *u = a->FirstUnicastAddress; u && it.iface.ipv4.isEmpty(); u = u->Next)
            it.iface.ipv4 = ipv4Of(u->Address);
        for (auto *d = a->FirstDnsServerAddress; d; d = d->Next) {
            if (const QString ip = ipv4Of(d->Address); !ip.isEmpty())
                it.dns << ip;
        }
        for (auto *g = a->FirstGatewayAddress; g && it.gateway.isEmpty(); g = g->Next)
            it.gateway = ipv4Of(g->Address);

        it.iface.isUp = true;
        it.iface.isRunning = a->OperStatus == IfOperStatusUp;
        it.iface.isWireless = a->IfType == IF_TYPE_IEEE80211;
        MIB_IF_ROW2 row = {};
        row.InterfaceLuid = a->Luid;
        if (GetIfEntry2(&row) == NO_ERROR) {
            it.iface.isUp = row.AdminStatus == NET_IF_ADMIN_STATUS_UP;
            it.iface.isVirtual = !row.InterfaceAndOperStatusFlags.HardwareInterface;
        }
        if (virtualName.match(it.description).hasMatch())
            it.iface.isVirtual = true;
        list << it;
    }
    return list;
}

Adapter findAdapter(const QString &iface)
{
    for (const Adapter &a : adapters()) {
        if (a.iface.name.compare(iface, Qt::CaseInsensitive) == 0)
            return a;
    }
    return {};
}

void initWinsock()
{
    static const int rc = [] {
        WSADATA wsa;
        return WSAStartup(MAKEWORD(2, 2), &wsa);
    }();
    Q_UNUSED(rc)
}

bool parseIPv4(const QString &s, IN_ADDR *out)
{
    return InetPtonW(AF_INET, reinterpret_cast<const wchar_t *>(s.utf16()), out) == 1;
}

// 经由网卡能否与公共 DNS 建立 TCP 连接（只握手，不发送数据）
bool canReachPublicDns(const Adapter &nic)
{
    sockaddr_in local = {};
    local.sin_family = AF_INET;
    if (!parseIPv4(nic.iface.ipv4, &local.sin_addr))
        return false;
    initWinsock();

    std::vector<SOCKET> socks;
    for (const char *ip : { "223.5.5.5", "119.29.29.29" }) {
        const SOCKET s = ::socket(AF_INET, SOCK_STREAM, 0);
        if (s == INVALID_SOCKET)
            continue;
        u_long nonBlocking = 1;
        const DWORD index = htonl(nic.index); // 该选项要求网络字节序
        sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(53);
        ::inet_pton(AF_INET, ip, &addr.sin_addr);
        if (::ioctlsocket(s, FIONBIO, &nonBlocking) != 0
            || ::setsockopt(s, IPPROTO_IP, IP_UNICAST_IF, reinterpret_cast<const char *>(&index), sizeof index) != 0
            || ::bind(s, reinterpret_cast<const sockaddr *>(&local), sizeof local) != 0
            || (::connect(s, reinterpret_cast<const sockaddr *>(&addr), sizeof addr) != 0
                && WSAGetLastError() != WSAEWOULDBLOCK)) {
            ::closesocket(s);
            continue;
        }
        socks.push_back(s);
    }

    bool ok = false;
    if (!socks.empty()) {
        // 连接失败会出现在 exceptfds；只关心有没有一个成功
        fd_set writable;
        FD_ZERO(&writable);
        for (SOCKET s : socks)
            FD_SET(s, &writable);
        const timeval timeout = { 0, 700 * 1000 };
        ok = ::select(0, nullptr, &writable, nullptr, &timeout) > 0;
    }
    for (SOCKET s : socks)
        ::closesocket(s);
    return ok;
}

// 访问 server 时系统会选用的网卡序号；失败为 0
DWORD bestInterface(const QString &server)
{
    IN_ADDR addr;
    DWORD index = 0;
    if (!parseIPv4(server, &addr) || GetBestInterface(addr.s_addr, &index) != NO_ERROR)
        return 0;
    return index;
}

} // namespace

// ---------------------------------------------------------------- 网卡

QList<Iface> interfaces()
{
    QList<Iface> list;
    for (const Adapter &a : adapters())
        list << a.iface;
    return list;
}

QString displayName(const QString &iface)
{
    // 网卡被禁用、拔出或重置期间查不到，沿用上次的名称，不把 GUID 显示给用户
    static QHash<QString, QString> known; // 只在主线程使用
    const QString name = findAdapter(iface).iface.displayName;
    if (!name.isEmpty())
        known.insert(iface, name);
    return known.value(iface, iface);
}

bool hasLink(const QString &iface)
{
    return findAdapter(iface).iface.isRunning;
}

void probeDetails(QList<NicSelector::Nic> &nics, const QString &udpServer)
{
    // 手机 USB 共享网络也显示为“已连接的有线网卡”，但不会通向校园网交换机
    static const QRegularExpression tether(QStringLiteral("Remote NDIS|Apple Mobile Device|Android"),
                                           QRegularExpression::CaseInsensitiveOption);
    QHash<QString, Adapter> byName;
    for (const Adapter &a : adapters())
        byName.insert(a.iface.name, a);
    const DWORD best = bestInterface(udpServer);
    for (NicSelector::Nic &n : nics) {
        const Adapter a = byName.value(n.name);
        n.dns = a.dns;
        n.routesToServer = best != 0 && a.index == best;
        n.isExcluded = n.isVirtual || tether.match(a.description).hasMatch();
    }
}

NetProfile::Snapshot networkProfiles(const QStringList &)
{
    return {}; // Windows 每块网卡只有一套 IP 配置，沿用当前设置
}

bool hasInternet(const QString &iface)
{
    return canReachPublicDns(findAdapter(iface));
}

QString gateway(const QString &iface)
{
    return findAdapter(iface).gateway;
}

// ---------------------------------------------------------------- ping

namespace {

// 用系统的 ICMP 接口而不是 ping.exe：后者的输出随系统语言变化，也不能指定网卡
class IcmpPing final : public Ping
{
public:
    IcmpPing(const QString &iface, const QString &ip, QObject *parent)
        : Ping(parent)
        , m_event(CreateEventW(nullptr, TRUE, FALSE, nullptr))
        , m_notifier(m_event)
        , m_reply(sizeof(ICMP_ECHO_REPLY) + sizeof(m_payload) + 64)
    {
        m_target.s_addr = INADDR_ANY;
        m_source.s_addr = INADDR_ANY;
        parseIPv4(ip, &m_target);
        if (!iface.isEmpty())
            parseIPv4(findAdapter(iface).iface.ipv4, &m_source);
        connect(&m_notifier, &QWinEventNotifier::activated, this, [this] { complete(); });
    }

    ~IcmpPing() override
    {
        if (m_icmp != INVALID_HANDLE_VALUE)
            IcmpCloseHandle(m_icmp);
        CloseHandle(m_event);
    }

    void start() override
    {
        m_icmp = IcmpCreateFile();
        if (m_icmp == INVALID_HANDLE_VALUE) {
            const QString reason = qt_error_string(int(GetLastError()));
            QTimer::singleShot(0, this, [this, reason] {
                deleteLater();
                emit failed(reason);
            });
            return;
        }
        const DWORD n = IcmpSendEcho2Ex(m_icmp, m_event, nullptr, nullptr, m_source.s_addr, m_target.s_addr,
                                        m_payload, WORD(sizeof m_payload), nullptr, m_reply.data(),
                                        DWORD(m_reply.size()), 2000);
        m_pending = n == 0 && GetLastError() == ERROR_IO_PENDING;
        if (!m_pending) {
            m_notifier.setEnabled(false);
            QTimer::singleShot(0, this, [this] { // 例如网卡没有 IP
                deleteLater();
                emit finished(-1);
            });
        }
    }

    void cancel() override
    {
        disconnect(this, nullptr, nullptr, nullptr);
        if (!m_pending) {
            deleteLater();
            return;
        }
        // 系统完成之前会写入 m_reply，不能提前销毁；最多 2 秒后由 complete() 清理
        setParent(nullptr);
    }

private:
    void complete()
    {
        m_notifier.setEnabled(false);
        m_pending = false;
        double ms = -1;
        if (IcmpParseReplies(m_reply.data(), DWORD(m_reply.size())) > 0) {
            const auto *r = reinterpret_cast<const ICMP_ECHO_REPLY *>(m_reply.data());
            if (r->Status == IP_SUCCESS)
                ms = r->RoundTripTime;
        }
        deleteLater();
        emit finished(ms);
    }

    HANDLE m_icmp = INVALID_HANDLE_VALUE;
    HANDLE m_event;
    QWinEventNotifier m_notifier;
    IN_ADDR m_target;
    IN_ADDR m_source;
    char m_payload[32] = {};
    std::vector<BYTE> m_reply;
    bool m_pending = false;
};

} // namespace

Ping *Ping::create(const QString &iface, const QString &ip, QObject *parent)
{
    return new IcmpPing(iface, ip, parent);
}

// ---------------------------------------------------------------- 权限

bool canCapture(const QString &)
{
    // Ndisuio 驱动只对管理员开放；后端继承 GUI 的权限
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION elevation = {};
    DWORD size = 0;
    const bool ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof elevation, &size)
        && elevation.TokenIsElevated;
    CloseHandle(token);
    return ok;
}

QString permissionProblem()
{
    return QStringLiteral("权限不足：请退出本程序，再右键选择“以管理员身份运行”");
}

GrantCommand grantCommand(const QString &)
{
    GrantCommand cmd;
    cmd.problem = permissionProblem(); // 已在运行的进程无法提升权限
    return cmd;
}

QString conflictingClient()
{
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return {};
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof entry;
    bool found = false;
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry))
        found = _wcsicmp(entry.szExeFile, L"DrClient.exe") == 0 || _wcsicmp(entry.szExeFile, L"DrMain.exe") == 0;
    CloseHandle(snapshot);
    return found ? QStringLiteral("官方 Dr.com 客户端") : QString();
}

// ---------------------------------------------------------------- 进程

QString executableName(const QString &base)
{
    return base + QStringLiteral(".exe");
}

void prepareBackend(QProcess *, QProcessEnvironment &env)
{
    // 控制台程序收不到 QProcess::terminate() 发出的 WM_CLOSE，改为关闭 stdin 通知退出。
    // GUI 意外退出时管道同样会关闭，后端仍会发送 Logoff
    env.insert(QStringLiteral("SCUTCLIENT_STDIN_STOP"), QStringLiteral("1"));
}

void requestStop(QProcess *proc)
{
    proc->closeWriteChannel();
}

bool runShellDetached(const QString &command)
{
    wchar_t dir[MAX_PATH];
    const UINT n = GetSystemDirectoryW(dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return false;
    QProcess p;
    p.setProgram(QString::fromWCharArray(dir) + QStringLiteral("\\cmd.exe"));
    // cmd 的引号规则与普通程序不同，不能让 QProcess 转义
    p.setNativeArguments(QStringLiteral("/d /s /c \"%1\"").arg(command));
    p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) {
        a->flags = (a->flags & ~DWORD(CREATE_NEW_CONSOLE)) | CREATE_NO_WINDOW;
    });
    return p.startDetached();
}

// ---------------------------------------------------------------- 程序自身

QString instanceServerName()
{
    // 命名管道全机共享，按用户区分
    const QByteArray user = QDir::homePath().toUtf8();
    const QByteArray hash = QCryptographicHash::hash(user, QCryptographicHash::Sha256).toHex().left(16);
    return QStringLiteral("scutclient-gui-") + QString::fromLatin1(hash);
}

QString instanceLockPath()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(dir);
    return dir + QStringLiteral("/scutclient-gui.lock");
}

void installQuitHandlers(QCoreApplication *app)
{
    // 注销或关机：系统只给几秒，立即开始退出
    if (auto *gui = qobject_cast<QGuiApplication *>(app))
        QObject::connect(gui, &QGuiApplication::commitDataRequest, app, [] { QCoreApplication::quit(); });
}

QSettings::Format settingsFormat()
{
    return QSettings::IniFormat; // %APPDATA%\scutclient\scutclient-gui.ini，而不是注册表
}

} // namespace Platform
