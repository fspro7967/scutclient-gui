// SPDX-License-Identifier: AGPL-3.0-or-later
// 连接状态机、重连节奏与后端日志解析。不依赖系统接口，时间由调用者传入，可在任何平台上测试。
#ifndef LITE_LOGIC_H
#define LITE_LOGIC_H

#include <stddef.h>

// ---------------------------------------------------------------- 日志

// 与 src/tracelog.h 的 LOGLEVEL 数值一致
enum { LV_ERROR = 1, LV_INFO = 2, LV_DEBUG = 3, LV_TRACE = 4 };

typedef enum {
    EV_NONE,
    EV_START,         // 正在寻找交换机
    EV_FIRST_REQUEST, // 收到交换机响应
    EV_IDENTITY,      // 正在验证账号
    EV_SUCCESS,       // 802.1X 认证成功
    EV_HEARTBEAT,     // 完成一次 Dr.com 心跳
    EV_IP,            // arg 为本机 IP
    EV_DROP,          // 掉线：服务器要求下线、心跳无回应
    EV_NO_RESPONSE,   // 交换机无响应
    EV_LINK_DOWN,
    EV_AUTH_FAILED,   // arg 为原因
    EV_ERROR,         // 其他错误，arg 为内容
} EventKind;

typedef enum {
    WHY_NONE,
    WHY_NO_ACCOUNT,   // 账号不存在
    WHY_BAD_PASSWORD, // 用户名或密码错误
    WHY_TIME,         // 当前时段不允许上网
    WHY_IN_USE,       // 账号已在别处登录
    WHY_ARREARS,      // 可能已欠费或过期
    WHY_SUSPENDED,    // 账号已停用
    WHY_QUOTA,        // 时长或流量用完
    WHY_IP_MAC,       // 不允许使用当前 IP/MAC
    WHY_REJECTED,     // 其他认证失败
    WHY_DROPPED,      // 掉线
    WHY_NO_RESPONSE,
    WHY_LINK_DOWN,
    WHY_NO_ADAPTER,   // 没有已连接的有线网卡
    WHY_NO_IP,        // 网卡没有可用的 IPv4 地址
    WHY_PERMISSION,   // 没有管理员权限
    WHY_PORT_BUSY,    // UDP 端口或网卡被其他程序占用
    WHY_ERROR,
} Why;

typedef struct {
    EventKind kind;
    int level;    // 不是标准格式的行为 0
    char arg[256];
} LogEvent;

// 解析一行日志（可以带结尾的换行）
void parse_log_line(const char *line, LogEvent *out);

// ---------------------------------------------------------------- 会话

typedef enum {
    ST_IDLE,       // 未连接
    ST_CONNECTING, // 寻找交换机、验证账号、等待第一次心跳
    ST_ONLINE,     // 心跳正常；外网情况见 reach
    ST_STOPPING,   // 正在下线
    ST_WAITING,    // 等待重试，时间见 retry_at
    ST_FAILED,     // 账号问题，已停止重试
} State;

typedef enum { REACH_PENDING, REACH_OK, REACH_FAIL } Reach;

// 调用者须执行的动作
typedef enum {
    ACT_NONE,
    ACT_START, // 启动后端，网卡取候选列表的第 candidate 个（为 0 时重新枚举）
    ACT_STOP,  // 要求后端下线，它没有及时退出时强制结束
} Action;

#define RETRY_FAST 60         // 断线一小时内的重试间隔（秒）
#define RETRY_SLOW 1800       // 之后的重试间隔
#define RETRY_FAST_SPAN 3600
#define ALIVE_LIMIT 60        // 后端这么久没有完成心跳就当作断线。启动驱动和认证最多约 30 秒，心跳约 14 秒一次
#define STABLE_SECS 60        // 在线满这么久后断线，才立即重试一次，避免反复掉线时不停重拨

typedef struct {
    State state;
    Why why;              // 最近一次失败的原因
    Reach reach;
    int ping_misses;      // 连续无响应次数
    int want;             // 用户要求保持在线
    int running;          // 后端进程存在
    int stopping;         // 已要求后端下线
    int authed;           // 本次 802.1X 已成功
    int got_switch;       // 本次收到过交换机响应
    int timed_out;        // 后端卡住，已要求它退出
    int candidate;
    int candidates;
    Why first_why;        // 第一块（最可能的）网卡失败的原因
    char ip[16];          // 空表示未知
    long long online_at;  // 上线时间，0 表示不在线
    long long outage_at;  // 这次断线的开始时间，0 表示没有
    long long attempt_at; // 最近一次尝试的开始时间，换网卡时不变
    long long alive_at;   // 最近一次心跳，或后端启动的时间
    long long retry_at;
    int retry_interval;
} Session;

// now 均为秒，取不受校时影响、睡眠期间也会走的时钟
void session_init(Session *s);
Action session_connect(Session *s, long long now);
Action session_disconnect(Session *s);
// 执行 ACT_START 之后调用其中一个
void session_started(Session *s, int candidates, long long now);
Action session_start_failed(Session *s, Why why, long long now);

void session_event(Session *s, const LogEvent *ev, long long now);
Action session_exited(Session *s, long long now);
void session_ping(Session *s, int ok);
// 每秒调用一次。返回 ACT_STOP 时会话仍要保持在线，后端退出后照常重试
Action session_tick(Session *s, long long now);
// 从睡眠中唤醒：重新按每分钟一次开始重试
void session_resumed(Session *s, long long now);

// 下次 ping 之前等待的毫秒数
int session_ping_delay(const Session *s);

// ---------------------------------------------------------------- 其他

// 严格的点分十进制，成功返回 1；out（网络字节序）可以为 NULL
int parse_ipv4(const char *text, unsigned char out[4]);

typedef struct {
    int has_ip;
    unsigned char ip[4];
    int dns_match;  // 网卡上配置的 DNS 与设置一致
    int dns_near;   // 网卡上配置的 DNS 与设置同属一个 /16
    int routes;     // 系统会经由它访问认证服务器
    int preferred;  // 上次收到过交换机响应
} NicTraits;

// 规则与 gui/src/nicselector.cpp 一致
int nic_score(const NicTraits *t, const unsigned char dns[4], const unsigned char server[4]);

#endif
