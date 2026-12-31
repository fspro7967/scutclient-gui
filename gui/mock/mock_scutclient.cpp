/*
 * mock_scutclient — 假的 scutclient 后端，供 GUI 开发与自动化测试使用。
 *
 * 纯 C++17，不依赖 Qt，可在 Linux 和 Windows 上编译。命令行选项与真实后端 (src/main.c) 完全一致
 * (同一套 getopt_long 定义)，stdout 日志格式与 src/tracelog.c 逐字节一致：
 *   [YYYY-MM-DD HH:MM:SS][TYPE ][LVL]:[message]
 * 与真实后端不同：不写 /tmp/scutclient.log，也不碰任何网络。
 *
 * 环境变量：
 *   SCUTCLIENT_MOCK_SCENARIO   success(默认) | bad_password | no_response | link_down |
 *                              no_permission | flaky | net_time | in_use
 *   SCUTCLIENT_MOCK_HEARTBEAT  心跳周期秒数(可为小数)，默认 12
 *   SCUTCLIENT_MOCK_FAST=1     所有协议/步骤延时缩短为 1/10（不影响心跳周期）
 *
 * 结束请求：Linux 为 SIGTERM/SIGINT，Windows 为 stdin 关闭（设置了 SCUTCLIENT_STDIN_STOP 时）。只置标志；所有等待都切成短片段并检查该标志，
 * 一旦置位即打印 "Exiting..." → "Client: Send Logoff." → "Logged off." 后 exit(0)。
 *
 * 编译：g++ -std=c++17 -Wall -Wextra -O2 -I../../src -o mock_scutclient mock_scutclient.cpp
 */

#include "platform.h" // 只用其中的系统头文件与兼容宏，不链接 src/platform_*.c

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <sys/prctl.h>
#endif

namespace {

// ---------------------------------------------------------------- logging
// 与 src/tracelog.h 相同的枚举值
enum LogLevel { NONE = 0, ERROR = 1, INF = 2, DEBUG = 3, TRACE = 4 };
enum LogType { ALL = 0, INIT = 1, DOT1X = 2, DRCOM = 3 };

const char *const kLevelText[] = {"NONE", "ERROR", "INF", "DEBUG", "TRACE"};
const char *const kTypeText[] = {"ALL", "INIT", "8021X", "DRCOM"};

int cloglev = INF;

#ifdef __GNUC__
__attribute__((format(printf, 3, 4)))
#endif
void LogWrite(LogType type, LogLevel level, const char *fmt, ...) {
    if (level > cloglev)
        return;
    char logtime[20];
    time_t timer = time(nullptr);
    strftime(logtime, sizeof(logtime), "%Y-%m-%d %H:%M:%S", localtime(&timer));
    printf("[%s][%-5s][%-3s]:[", logtime, kTypeText[type], kLevelText[level]);
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    printf("]\n");
    fflush(stdout);
}

// ---------------------------------------------------------------- packet dump (src/functions.c)
std::string GenHexStr(const uint8_t *content, size_t len) {
    char hexret[50];
    unsigned curcnt;
    hexret[0] = 0;
    for (curcnt = 0; (curcnt < len) && (curcnt < 8); curcnt++)
        snprintf(hexret + (curcnt * 3), sizeof(hexret) - curcnt * 3, "%02hhx ", content[curcnt]);
    hexret[24] = ' ';
    hexret[25] = 0;
    for (; (curcnt < len) && (curcnt < 16); curcnt++)
        snprintf(hexret + (curcnt * 3) + 1, sizeof(hexret) - curcnt * 3 - 1, "%02hhx ", content[curcnt]);
    return hexret;
}

std::string GenChrStr(const uint8_t *content, size_t len) {
    std::string s;
    for (size_t i = 0; i < len && i < 16; i++)
        s += (content[i] >= 0x20 && content[i] < 0x7f) ? char(content[i]) : '.';
    return s;
}

void PrintHex(LogType logt, const char *descr, const std::vector<uint8_t> &pkt) {
    if (cloglev < DEBUG)
        return;
    LogWrite(logt, DEBUG, "%s: Packet length: %lu bytes.", descr, (unsigned long)pkt.size());
    if (cloglev < TRACE)
        return;
    LogWrite(logt, TRACE, "******************************************************************************");
    for (size_t cptr = 0; cptr < pkt.size(); cptr += 16) {
        LogWrite(logt, TRACE, "%08zx %-49s  |%-16s|", cptr,
                 GenHexStr(pkt.data() + cptr, pkt.size() - cptr).c_str(),
                 GenChrStr(pkt.data() + cptr, pkt.size() - cptr).c_str());
    }
    LogWrite(logt, TRACE, "******************************************************************************");
}

// ---------------------------------------------------------------- options / state (src/info.c)
const char *UserName = nullptr;
const char *Password = nullptr;
const char *OnlineHookCmd = nullptr;
const char *OfflineHookCmd = nullptr;
char DeviceName[IFNAME_MAX] = "eth0";
char HostName[33];
struct in_addr udpserver_ipaddr;
struct in_addr dns_ipaddr;
unsigned int a_hour = 255, a_minute = 255;
bool timeNotAllowed = false;

const char *const kServerAddr = "202.38.210.131";
const char *const kDnsAddr = "222.201.130.30";
const char *const kFakeIp = "10.30.22.100";
const uint8_t kFakeMac[6] = {0x00, 0x16, 0x3e, 0x5c, 0x7a, 0x21};
const uint8_t kServerMac[6] = {0x00, 0x1a, 0xa9, 0x10, 0x20, 0x30};
const uint8_t kMulticast[6] = {0x01, 0x80, 0xc2, 0x00, 0x00, 0x03};
const uint8_t kBroadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

enum class Scenario { Success, BadPassword, NoResponse, LinkDown, NoPermission, Flaky, NetTime, InUse };
Scenario scenario = Scenario::Success;
double timeScale = 1.0;      // FAST 模式 0.1
double heartbeatSecs = 12.0; // 心跳周期

// ---------------------------------------------------------------- signals
std::atomic<bool> g_term{false}; // 无锁，可在信号处理函数里写

#ifndef _WIN32
void onSignal(int) { g_term = true; }
#endif

void Logoff(bool serverResponds);

[[noreturn]] void HandleTerm() {
    // 与 src/main.c handle_term 一致：Exiting... → Logoff → exit(0)
    LogWrite(ALL, INF, "Exiting...");
    Logoff(scenario != Scenario::NoResponse);
    fflush(stdout);
    exit(0);
}

void CheckTerm() {
    if (g_term)
        HandleTerm();
}

void SleepFor(double secs) {
    std::this_thread::sleep_for(std::chrono::duration<double>(secs));
}

// 可中断等待：按 timeScale 缩放（scaled=false 时不缩放），每 20ms 检查一次终止标志
void Wait(double secs, bool scaled = true) {
    if (scaled)
        secs *= timeScale;
    const auto start = std::chrono::steady_clock::now();
    for (;;) {
        CheckTerm();
        const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
        const double left = secs - elapsed.count();
        if (left <= 0)
            break;
        SleepFor(left < 0.02 ? left : 0.02);
    }
}

void RunHook(const char *cmd) {
    if (system(cmd) == -1) {
        // 与真实后端一样不影响认证
    }
}

// ---------------------------------------------------------------- fake packets
std::vector<uint8_t> EthFrame(const uint8_t *dst, const uint8_t *src, size_t len,
                              std::initializer_list<uint8_t> eapol, uint8_t fill = 0) {
    std::vector<uint8_t> p(len, fill);
    memcpy(p.data(), dst, 6);
    memcpy(p.data() + 6, src, 6);
    p[12] = 0x88;
    p[13] = 0x8e;
    size_t i = 14;
    for (uint8_t b : eapol)
        if (i < len)
            p[i++] = b;
    return p;
}

std::vector<uint8_t> UdpPkt(size_t len, std::initializer_list<uint8_t> head) {
    std::vector<uint8_t> p(len, 0);
    size_t i = 0;
    for (uint8_t b : head)
        if (i < len)
            p[i++] = b;
    return p;
}

void Sent8021x(std::vector<uint8_t> p) { PrintHex(DOT1X, "Packet sent", p); }
void Recv8021x(uint8_t code, uint8_t id, uint8_t type) {
    PrintHex(DOT1X, "Packet received",
             EthFrame(kFakeMac, kServerMac, 60, {0x01, 0x00, 0x00, 0x05, code, id, 0x00, 0x05, type}));
}
void SentUdp(size_t len, std::initializer_list<uint8_t> head) { PrintHex(DRCOM, "Packet sent", UdpPkt(len, head)); }
void RecvUdp(size_t len, std::initializer_list<uint8_t> head) { PrintHex(DRCOM, "Packet received", UdpPkt(len, head)); }

// 步骤间隔（网络往返），FAST 模式下缩短
void Step() { Wait(0.25); }

// ---------------------------------------------------------------- protocol emulation (src/auth.c)
// auth_8021x_Logoff：发送两次 Logoff；服务器每次都回 EAP Failure，于是打印两次 Logged off.
// （与真实后端对假服务端实测输出一致）
void Logoff(bool serverResponds) {
    LogWrite(DOT1X, INF, "Client: Send Logoff.");
    for (int i = 0; i < 2; i++) {
        LogWrite(DOT1X, DEBUG, "Sending logoff packet.");
        Sent8021x(EthFrame(kMulticast, kFakeMac, 96, {0x01, 0x02, 0x00, 0x00}, 0xa5));
        // 这里不用 Wait()：终止流程中也会调用本函数，不能递归处理终止标志
        SleepFor((serverResponds ? 0.05 : 0.5) * timeScale);
        if (serverResponds) {
            Recv8021x(4, 0, 0);
            LogWrite(DOT1X, INF, "Logged off.");
        }
    }
}

void PrintIfInfo() {
    LogWrite(INIT, INF, "Hostname: %s", HostName);
    LogWrite(INIT, INF, "IP: %s", kFakeIp);
    LogWrite(INIT, INF, "DNS: %s", inet_ntoa(dns_ipaddr));
    LogWrite(INIT, INF, "UDP server: %s", inet_ntoa(udpserver_ipaddr));
    LogWrite(INIT, INF, "MAC: %02hhx:%02hhx:%02hhx:%02hhx:%02hhx:%02hhx",
             kFakeMac[0], kFakeMac[1], kFakeMac[2], kFakeMac[3], kFakeMac[4], kFakeMac[5]);
}

void SendStart(bool multicast) {
    LogWrite(DRCOM, DEBUG, "Preparing Start packet...");
    Sent8021x(EthFrame(multicast ? kMulticast : kBroadcast, kFakeMac, 96, {0x01, 0x01, 0x00, 0x00}));
    LogWrite(DOT1X, INF, multicast ? "Client: Multcast Start." : "Client: Broadcast Start.");
}

// 一次完整的 Dr.com UDP 心跳往返（从收到 RESPONSE_FOR_ALIVE 开始）
void DrcomAliveExchange(uint8_t &pktId) {
    Wait(0.05);
    RecvUdp(16, {0x07, pktId, 0x10, 0x00, 0x02});
    Wait(1); // Drcom_UDP_Handler 收到 RESPONSE_FOR_ALIVE 后 sleep(1)
    LogWrite(DRCOM, INF, "Server: MISC_RESPONSE_FOR_ALIVE. Send MISC_INFO.");
    SentUdp(244, {0x07, 0x01, 0xf4, 0x00, 0x03, uint8_t(strlen(UserName))});
    Wait(0.05);
    RecvUdp(48, {0x07, 0x01, 0x30, 0x00, 0x04});
    LogWrite(DRCOM, INF, "Server: MISC_RESPONSE_INFO. Send MISC_HEART_BEAT_01.");
    SentUdp(40, {0x07, pktId++, 0x28, 0x00, 0x0b, 0x01, 0xdc, 0x02});
    Wait(0.05);
    RecvUdp(40, {0x07, pktId, 0x28, 0x00, 0x0b, 0x02});
    LogWrite(DRCOM, INF, "Server: MISC_HEART_BEAT_02. Send MISC_HEART_BEAT_03.");
    SentUdp(40, {0x07, pktId++, 0x28, 0x00, 0x0b, 0x03, 0xdc, 0x02});
    Wait(0.05);
    RecvUdp(40, {0x07, pktId, 0x28, 0x00, 0x0b, 0x04});
    LogWrite(DRCOM, INF, "Server: MISC_HEART_BEAT_04. Waiting next heart beat cycle.");
}

constexpr int kNetUnreach = -ENETUNREACH;

// 对应 src/auth.c Authentication()：返回 1=重拨，-ENETUNREACH=无响应，其它=结束
int Authentication(bool logoffOnly) {
    if (scenario == Scenario::NoPermission) {
        LogWrite(DOT1X, ERROR, "Unable to create raw socket: %s", strerror(EPERM));
        LogWrite(DOT1X, ERROR, "Unable to initialize 802.1x socket.");
        exit(EXIT_FAILURE);
    }
    if (scenario == Scenario::LinkDown) {
        LogWrite(INIT, ERROR, "%s link down. Please check it.", DeviceName);
        LogWrite(DOT1X, ERROR, "Unable to initialize 802.1x socket.");
        exit(EXIT_FAILURE);
    }
    LogWrite(INIT, INF, "%s link up.", DeviceName);
    bool responds = scenario != Scenario::NoResponse;
    Logoff(responds);
    if (logoffOnly)
        return 0;
    if (responds)
        Wait(2); // 收到 EAP Failure，等待 2 秒再发送 EAPOL Start
    PrintIfInfo();

    // loginToGetServerMAC
    SendStart(true);
    if (!responds) {
        bool multicast = true;
        for (int times = 3; times > 0; times--) {
            Wait(1);
            multicast = !multicast;
            SendStart(multicast);
        }
        Wait(1);
        LogWrite(DOT1X, ERROR, "Error! No Response");
        Logoff(false);
        return kNetUnreach;
    }

    uint8_t eapId = 1;
    Step();
    Recv8021x(1, eapId, 1);
    LogWrite(DOT1X, INF, "Received the first request.");
    LogWrite(DOT1X, INF, "Server: Request Identity.");
    LogWrite(DRCOM, DEBUG, "Preparing Dr.com identity...");
    LogWrite(DOT1X, INF, "Client: Response Identity.");
    Sent8021x(EthFrame(kServerMac, kFakeMac, 96, {0x01, 0x00, 0x00, 0x14, 0x02, eapId, 0x00, 0x14, 0x01}));
    eapId++;

    Step();
    Recv8021x(1, eapId, 4);
    LogWrite(DOT1X, INF, "Server: Request MD5-Challenge.");
    LogWrite(DRCOM, DEBUG, "Preparing Dr.com MD5 response...");
    LogWrite(DOT1X, INF, "Client: Response MD5-Challenge.");
    Sent8021x(EthFrame(kServerMac, kFakeMac, 96, {0x01, 0x00, 0x00, 0x25, 0x02, eapId, 0x00, 0x25, 0x04, 0x10}));
    eapId++;

    Step();
    switch (scenario) {
    case Scenario::BadPassword:
        Recv8021x(1, eapId, 2);
        LogWrite(DOT1X, INF, "Server: Notification: %s", "userid error3");
        LogWrite(DOT1X, ERROR, "Server: Authentication failed: %s", "Username or password invalid.");
        Logoff(true);
        return -1;
    case Scenario::InUse:
        Recv8021x(1, eapId, 2);
        LogWrite(DOT1X, ERROR, "Server: Authentication failed: %s", "This account is in use.");
        Logoff(true);
        return -1;
    case Scenario::NetTime:
        Recv8021x(1, eapId, 2);
        timeNotAllowed = true;
        LogWrite(DOT1X, ERROR, "Server: Authentication failed: %s",
                 "You are not allowed to access the internet now.");
        Logoff(true);
        return -1;
    default:
        break;
    }

    Recv8021x(3, eapId, 0);
    LogWrite(DOT1X, INF, "Server: Success.");
    Wait(1); // sleep(AUTH_8021X_RECV_DELAY)
    if (OnlineHookCmd) {
        RunHook(OnlineHookCmd);
    }
    uint8_t pktId = 0;
    SentUdp(8, {0x07, 0x00, 0x08, 0x00, 0x01});
    DrcomAliveExchange(pktId);

    Wait(0.3);
    RecvUdp(64, {0x4d, 0x38});
    LogWrite(DRCOM, INF, "%s%s", "Server: Server Information: ", "欢迎使用校园网");

    int heartbeats = 0;
    for (;;) {
        Wait(heartbeatSecs, false);
        LogWrite(DRCOM, INF, "Client: Send alive heartbeat.");
        SentUdp(38, {0xff});
        if (scenario == Scenario::Flaky && heartbeats >= 1) { // 第 2 次 alive heartbeat 无响应（同 fake_server 默认）
            Wait(3); // DRCOM_UDP_HEARTBEAT_TIMEOUT
            LogWrite(DRCOM, ERROR, "Client: No response to last heartbeat.");
            Logoff(true);
            return 1;
        }
        DrcomAliveExchange(pktId);
        heartbeats++;
    }
}

void PrintHelp(const char *argn) {
    printf("Usage: %s --username <username> --password <password> [options...]\n"
           " -i, --iface <ifname> Interface to perform authentication.\n"
           " -n, --dns <dns> DNS server address to be sent to UDP server.\n"
           " -H, --hostname <hostname>\n"
           " -s, --udp-server <server>\n"
           " -c, --cli-version <client version>\n"
           " -T, --net-time <time> The time you are allowed to access internet. e.g. 6:10\n"
           " -h, --hash <hash> DrAuthSvr.dll hash value.\n"
           " -E, --online-hook <command> Command to be execute after EAP authentication success.\n"
           " -Q, --offline-hook <command> Command to be execute when you are forced offline at nignt.\n"
           " -D, --debug\n"
           " -o, --logoff\n",
           argn);
}

const struct option long_options[] = {
    {"username", required_argument, nullptr, 'u'},
    {"password", required_argument, nullptr, 'p'},
    {"iface", required_argument, nullptr, 'i'},
    {"dns", required_argument, nullptr, 'n'},
    {"hostname", required_argument, nullptr, 'H'},
    {"udp-server", required_argument, nullptr, 's'},
    {"cli-version", required_argument, nullptr, 'c'},
    {"net-time", required_argument, nullptr, 'T'},
    {"hash", required_argument, nullptr, 'h'},
    {"online-hook", required_argument, nullptr, 'E'},
    {"offline-hook", required_argument, nullptr, 'Q'},
    {"debug", optional_argument, nullptr, 'D'},
    {"logoff", no_argument, nullptr, 'o'},
    {nullptr, no_argument, nullptr, 0},
};

Scenario ParseScenario(const char *s) {
    if (!s || !*s)
        return Scenario::Success;
    std::string v(s);
    if (v == "success") return Scenario::Success;
    if (v == "bad_password") return Scenario::BadPassword;
    if (v == "no_response") return Scenario::NoResponse;
    if (v == "link_down") return Scenario::LinkDown;
    if (v == "no_permission") return Scenario::NoPermission;
    if (v == "flaky") return Scenario::Flaky;
    if (v == "net_time") return Scenario::NetTime;
    if (v == "in_use") return Scenario::InUse;
    fprintf(stderr, "mock_scutclient: unknown SCUTCLIENT_MOCK_SCENARIO '%s', using 'success'\n", s);
    return Scenario::Success;
}

// 与 src/platform_*.c 的 plat_init / plat_install_stop 对应
void InitPlatform() {
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#else
    signal(SIGPIPE, SIG_IGN); // GUI 消失后写 stdout 不致命
#endif
}

void InstallStop() {
#ifdef _WIN32
    if (const char *v = getenv("SCUTCLIENT_STDIN_STOP"); v && v[0]) {
        const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
        SetHandleInformation(in, HANDLE_FLAG_INHERIT, 0); // hook 子进程不能碰正在读取的管道
        std::thread([in] {
            char buf[64];
            DWORD n;
            while (ReadFile(in, buf, sizeof(buf), &n, nullptr) && n > 0) {
            }
            g_term = true;
        }).detach();
    }
#else
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = &onSignal;
    sigfillset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);

    if (const char *pp = getenv("SCUTCLIENT_PARENT_PID"); pp && pp[0]) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != pid_t(atoi(pp)))
            raise(SIGTERM);
    }
#endif
}

} // namespace

int main(int argc, char *argv[]) {
    InitPlatform();

    scenario = ParseScenario(getenv("SCUTCLIENT_MOCK_SCENARIO"));
    if (const char *f = getenv("SCUTCLIENT_MOCK_FAST"); f && *f && strcmp(f, "0") != 0)
        timeScale = 0.1;
    if (const char *hb = getenv("SCUTCLIENT_MOCK_HEARTBEAT"); hb && *hb) {
        double v = strtod(hb, nullptr);
        if (v > 0)
            heartbeatSecs = v;
    }

    LogWrite(ALL, INF, "scutclient built at: " __DATE__ " " __TIME__);
    LogWrite(ALL, INF, "Authored by Scutclient Project");
    LogWrite(ALL, INF, "Source code available at https://github.com/scutclient/scutclient");
    LogWrite(ALL, INF, "Contact us with QQ group 262939451");
    LogWrite(ALL, INF, "#######################################");

    bool logoffOnly = false;
    int ch, tmpdbg;
    while ((ch = getopt_long(argc, argv, "u:p:i:n:H:s:c:T:h:E:Q:D::o", long_options, nullptr)) != -1) {
        switch (ch) {
        case 'u': UserName = optarg; break;
        case 'p': Password = optarg; break;
        case 'E': OnlineHookCmd = optarg; break;
        case 'Q': OfflineHookCmd = optarg; break;
        case 'i':
            snprintf(DeviceName, sizeof(DeviceName), "%s", optarg);
            break;
        case 'n':
            if (!inet_aton(optarg, &dns_ipaddr)) {
                LogWrite(INIT, ERROR, "DNS invalid!");
                exit(-1);
            }
            break;
        case 'H':
            snprintf(HostName, sizeof(HostName), "%s", optarg);
            break;
        case 's':
            if (!inet_aton(optarg, &udpserver_ipaddr)) {
                LogWrite(INIT, ERROR, "UDP server IP invalid!");
                exit(-1);
            }
            break;
        case 'T':
            if ((sscanf(optarg, "%u:%u", &a_hour, &a_minute) != 2) || (a_hour >= 24) || (a_minute >= 60)) {
                LogWrite(INIT, ERROR, "Time invalid!");
                exit(-1);
            }
            break;
        case 'c':
        case 'h':
            break; // 只影响报文内容，mock 忽略
        case 'D':
            if (optarg) {
                tmpdbg = atoi(optarg);
                if ((tmpdbg < NONE) || (tmpdbg > TRACE))
                    LogWrite(INIT, ERROR, "Invalid debug level!");
                else
                    cloglev = tmpdbg;
            } else {
                cloglev = DEBUG;
            }
            break;
        case 'o': logoffOnly = true; break;
        default:
            PrintHelp(argv[0]);
            exit(-1);
        }
    }

    if (HostName[0] == 0)
        gethostname(HostName, 32);

    // 与真实后端一致：未给 --password 时读取环境变量
    if (!Password) {
        if (const char *envpw = getenv("SCUTCLIENT_PASSWORD"); envpw && envpw[0])
            Password = strdup(envpw);
    }

    if (!logoffOnly && !(UserName && Password && UserName[0] && Password[0])) {
        LogWrite(INIT, ERROR, "Please specify username and password!");
        exit(-1);
    }
    if (udpserver_ipaddr.s_addr == 0)
        inet_aton(kServerAddr, &udpserver_ipaddr);
    if (dns_ipaddr.s_addr == 0)
        inet_aton(kDnsAddr, &dns_ipaddr);

    InstallStop();

    unsigned int retry_time = 1;
    while (true) {
        int ret = Authentication(logoffOnly);
        if (ret == 1) {
            retry_time = 1;
            LogWrite(ALL, INF, "Restart authentication.");
        } else if (ret == kNetUnreach) {
            LogWrite(ALL, INF, "Retry in %d secs.", retry_time);
            Wait(retry_time);
            if (retry_time <= 256)
                retry_time *= 2;
        } else if (timeNotAllowed && scenario == Scenario::NetTime) {
            // 真实后端仅在指定了 --net-time 时等待；mock 未指定时默认 06:10，便于演示
            timeNotAllowed = false;
            int hour = a_minute < 60 ? int(a_hour) : 6;
            int minute = a_minute < 60 ? int(a_minute) : 10;
            time_t ctime = time(nullptr);
            struct tm *cltime = localtime(&ctime);
            int nowMin = cltime->tm_hour * 60 + cltime->tm_min;
            int target = hour * 60 + minute;
            if (target <= nowMin)
                target += 24 * 60; // mock：已过点则等到次日
            LogWrite(ALL, INF, "Waiting till %02d:%02d. Have a good sleep...", hour, minute);
            if (OfflineHookCmd) {
                RunHook(OfflineHookCmd);
            }
            Wait(double((target - nowMin) * 60 - cltime->tm_sec));
        } else {
            break;
        }
    }
    LogWrite(ALL, ERROR, "Exit.");
    return 0;
}
