// SPDX-License-Identifier: AGPL-3.0-or-later
// 界面进程各部分的接口。除特别说明外只能在主线程调用。
#ifndef LITE_APP_H
#define LITE_APP_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "backend.h"
#include "logic.h"

#define COUNT(a) (sizeof(a) / sizeof *(a))

enum {
    WM_APP_LINE = WM_APP + 1, // lParam: 后端输出的一行（char *，接收者 free）
    WM_APP_EXIT,              // 后端已退出。wParam: 退出码
    WM_APP_PING,              // wParam: 请求时的 tag；lParam: 是否有响应
};

// ---------------------------------------------------------------- config.c

typedef struct {
    WCHAR username[64];
    WCHAR password[128];
    WCHAR server[32];
    WCHAR dns[32];
    WCHAR hostname[64];
    char iface[64]; // 上次收到过交换机响应的网卡
    int remember;
    int log_level;
} Config;

typedef enum { CONFIG_OK, CONFIG_BAD_PASSWORD /* 保存的密码无法解密 */ } ConfigResult;

ConfigResult config_load(Config *c);
int config_save(const Config *c); // 成功返回 1
int config_save_iface(const char *iface);

// ---------------------------------------------------------------- child.c

int child_start(HWND hwnd, const BackendParams *params); // 成功返回 1，结束时发送 WM_APP_EXIT
void child_stop(void);                                   // 要求下线，不等待
void child_wait(DWORD ms);                               // 等待退出，期间不处理消息
void child_kill(void);
void child_closed(void);                                 // 收到 WM_APP_EXIT 后调用，释放句柄

// ---------------------------------------------------------------- net.c

typedef struct {
    char guid[64];
    WCHAR name[128];
    int score;
} Nic;

// 已连接的物理有线网卡，按可能性从高到低排列，返回个数
int net_find_nics(Nic *out, int cap, const char *dns, const char *server, const char *preferred);
// 从 source 出发 ping 公共 DNS，在后台线程执行，结果以 WM_APP_PING 送回
void net_ping(HWND hwnd, UINT tag, const char *source);

// ---------------------------------------------------------------- logview.c

void logview_init(HWND edit, int level);
void logview_set_level(int level);
void logview_add_raw(const char *line, int level);      // 后端的一行；level 为 0 时沿用上一行的级别
void logview_add(int level, const WCHAR *format, ...);  // 界面自己的日志

#endif
