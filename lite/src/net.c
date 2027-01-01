// SPDX-License-Identifier: AGPL-3.0-or-later
#include "app.h"

#include <iphlpapi.h>
#include <netioapi.h>
#include <icmpapi.h>
#include <shlwapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------- 网卡

// 虚拟网卡多数会如实报告自己不是硬件，这里补上报告不准的；手机共享网络不会通向校园网交换机
static int is_excluded(const IP_ADAPTER_ADDRESSES *a)
{
    static const WCHAR *const names[] = {
        L"VMware Virtual", L"VirtualBox Host", L"Hyper-V Virtual", L"TAP-", L"Wintun", L"WireGuard", L"Radmin",
        L"Npcap", L"Bluetooth", L"Remote NDIS", L"Apple Mobile Device", L"Android",
    };
    MIB_IF_ROW2 row;
    size_t i;
    for (i = 0; i < COUNT(names); i++) {
        if (StrStrIW(a->Description, names[i]))
            return 1;
    }
    memset(&row, 0, sizeof row);
    row.InterfaceLuid = a->Luid;
    return GetIfEntry2(&row) == NO_ERROR && !row.InterfaceAndOperStatusFlags.HardwareInterface;
}

static const unsigned char *ipv4_bytes(const SOCKET_ADDRESS *a)
{
    if (!a->lpSockaddr || a->lpSockaddr->sa_family != AF_INET)
        return NULL;
    return (const unsigned char *)&((const struct sockaddr_in *)a->lpSockaddr)->sin_addr;
}

static IP_ADAPTER_ADDRESSES *list_adapters(void)
{
    ULONG size = 32 * 1024, rc;
    IP_ADAPTER_ADDRESSES *list = NULL;
    int tries = 0;
    do {
        free(list);
        list = malloc(size);
        if (!list)
            return NULL;
        rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST, NULL, list, &size);
    } while (rc == ERROR_BUFFER_OVERFLOW && ++tries < 4);
    if (rc == NO_ERROR)
        return list;
    free(list);
    return NULL;
}

int net_find_nics(Nic *out, int cap, const char *dns_text, const char *server_text, const char *preferred)
{
    unsigned char dns[4] = { 0 }, server[4] = { 0 };
    IP_ADAPTER_ADDRESSES *list = list_adapters(), *a;
    DWORD best = 0;
    IPAddr target;
    int count = 0, i;

    parse_ipv4(dns_text, dns);
    parse_ipv4(server_text, server);
    memcpy(&target, server, 4);
    if (GetBestInterface(target, &best) != NO_ERROR)
        best = 0;

    for (a = list; a; a = a->Next) {
        IP_ADAPTER_UNICAST_ADDRESS *u;
        IP_ADAPTER_DNS_SERVER_ADDRESS *d;
        const unsigned char *ip;
        NicTraits t;
        Nic nic;

        if (a->IfType != IF_TYPE_ETHERNET_CSMACD || a->OperStatus != IfOperStatusUp || a->PhysicalAddressLength != 6
            || is_excluded(a))
            continue;
        memset(&t, 0, sizeof t);
        for (u = a->FirstUnicastAddress; u && !t.has_ip; u = u->Next) {
            if ((ip = ipv4_bytes(&u->Address)) != NULL) {
                memcpy(t.ip, ip, 4);
                t.has_ip = 1;
            }
        }
        for (d = a->FirstDnsServerAddress; d; d = d->Next) {
            if ((ip = ipv4_bytes(&d->Address)) != NULL) {
                t.dns_match |= memcmp(ip, dns, 4) == 0;
                t.dns_near |= memcmp(ip, dns, 2) == 0 || memcmp(ip, server, 2) == 0;
            }
        }
        t.routes = best != 0 && a->IfIndex == best;
        t.preferred = _stricmp(a->AdapterName, preferred) == 0;

        memset(&nic, 0, sizeof nic);
        snprintf(nic.guid, sizeof nic.guid, "%s", a->AdapterName);
        lstrcpynW(nic.name, a->FriendlyName, COUNT(nic.name));
        nic.score = nic_score(&t, dns, server);

        // 插入到第一个分数更低的前面
        for (i = count; i > 0 && out[i - 1].score < nic.score; i--) {
            if (i < cap)
                out[i] = out[i - 1];
        }
        if (i < cap)
            out[i] = nic;
        if (count < cap)
            count++;
    }
    free(list);
    return count;
}

// ---------------------------------------------------------------- ping

typedef struct {
    HWND hwnd;
    UINT tag;
    IPAddr source;
} PingRequest;

static int ping_once(HANDLE icmp, IPAddr source, const unsigned char target[4])
{
    char payload[32] = { 0 };
    BYTE reply[sizeof(ICMP_ECHO_REPLY) + sizeof payload + 64];
    IPAddr dest;
    memcpy(&dest, target, 4);
    // 指定源地址，不受代理软件（TUN）影响
    return IcmpSendEcho2Ex(icmp, NULL, NULL, NULL, source, dest, payload, sizeof payload, NULL, reply, sizeof reply,
                           2000) > 0
        && ((const ICMP_ECHO_REPLY *)reply)->Status == IP_SUCCESS;
}

static DWORD WINAPI ping_thread(LPVOID arg)
{
    // 有的网络里 114 不回应 ping，用另一个复核
    static const unsigned char targets[][4] = { { 114, 114, 114, 114 }, { 223, 5, 5, 5 } };
    PingRequest *req = arg;
    HANDLE icmp = IcmpCreateFile();
    int ok = 0;
    size_t i;
    if (icmp != INVALID_HANDLE_VALUE) {
        for (i = 0; i < COUNT(targets) && !ok; i++)
            ok = ping_once(icmp, req->source, targets[i]);
        IcmpCloseHandle(icmp);
    }
    PostMessageW(req->hwnd, WM_APP_PING, req->tag, ok);
    free(req);
    return 0;
}

void net_ping(HWND hwnd, UINT tag, const char *source)
{
    unsigned char ip[4] = { 0 };
    PingRequest *req = malloc(sizeof *req);
    if (req) {
        parse_ipv4(source, ip);
        req->hwnd = hwnd;
        req->tag = tag;
        memcpy(&req->source, ip, 4);
        if (QueueUserWorkItem(ping_thread, req, WT_EXECUTELONGFUNCTION))
            return;
        free(req);
    }
    PostMessageW(hwnd, WM_APP_PING, tag, 0);
}
