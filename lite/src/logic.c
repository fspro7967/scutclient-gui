// SPDX-License-Identifier: AGPL-3.0-or-later
#include "logic.h"

#include <stdio.h>
#include <string.h>

// ---------------------------------------------------------------- 日志

static int starts(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

static void set_arg(LogEvent *ev, EventKind kind, const char *arg)
{
    ev->kind = kind;
    snprintf(ev->arg, sizeof ev->arg, "%s", arg);
}

// [时间][类别 ][级别]:[内容]
static int split_line(const char *line, char *msg, size_t cap)
{
    static const struct { const char *name; int level; } levels[] = {
        { "ERROR", LV_ERROR }, { "INF", LV_INFO }, { "DEBUG", LV_DEBUG }, { "TRACE", LV_TRACE },
    };
    const char *p = line;
    size_t i, n;

    if (*p != '[' || !(p = strstr(p, "][")) || !(p = strstr(p + 2, "][")))
        return 0;
    p += 2;
    for (i = 0; i < sizeof levels / sizeof *levels; i++) {
        n = strlen(levels[i].name);
        if (strncmp(p, levels[i].name, n) == 0) {
            p += n;
            p += strspn(p, " ");
            if (!starts(p, "]:["))
                return 0;
            p += 3;
            n = strcspn(p, "\r\n");
            if (n > 0 && p[n - 1] == ']')
                n--;
            if (n >= cap)
                n = cap - 1;
            memcpy(msg, p, n);
            msg[n] = 0;
            return levels[i].level;
        }
    }
    return 0;
}

void parse_log_line(const char *line, LogEvent *out)
{
    static const struct { const char *text; EventKind kind; } fixed[] = {
        { "Client: Multcast Start.", EV_START },
        { "Client: Broadcast Start.", EV_START },
        { "Received the first request.", EV_FIRST_REQUEST },
        { "Server: Request Identity.", EV_IDENTITY },
        { "Server: Success.", EV_SUCCESS },
        { "Server: MISC_HEART_BEAT_04. Waiting next heart beat cycle.", EV_HEARTBEAT },
        { "Server: Failure.", EV_DROP },
        { "Client: No response to last heartbeat.", EV_DROP },
        { "Error! No Response", EV_NO_RESPONSE },
    };
    static const char failed[] = "Server: Authentication failed: ";
    char msg[256];
    size_t i;

    memset(out, 0, sizeof *out);
    out->level = split_line(line, msg, sizeof msg);
    if (!out->level)
        return;
    for (i = 0; i < sizeof fixed / sizeof *fixed; i++) {
        if (strcmp(msg, fixed[i].text) == 0) {
            out->kind = fixed[i].kind;
            return;
        }
    }
    if (starts(msg, "IP: ")) {
        set_arg(out, EV_IP, msg + 4);
    } else if (starts(msg, failed)) {
        set_arg(out, EV_AUTH_FAILED, msg + sizeof failed - 1);
    } else if (out->level == LV_ERROR) {
        if (strstr(msg, " link down."))
            out->kind = EV_LINK_DOWN;
        else
            set_arg(out, EV_ERROR, msg);
    }
}

static Why auth_reason(const char *text)
{
    static const struct { const char *text; Why why; } map[] = {
        { "Account does not exist.", WHY_NO_ACCOUNT },
        { "Username or password invalid.", WHY_BAD_PASSWORD },
        { "You are not allowed to access the internet now.", WHY_TIME },
        { "This account is in use.", WHY_IN_USE },
        { "This account might be expended.", WHY_ARREARS },
        { "This account is suspended.", WHY_SUSPENDED },
        { "No more time available for this account.", WHY_QUOTA },
        { "Data usage has reached the limit.", WHY_QUOTA },
        { "You are not allowed to login using current IP/MAC address.", WHY_IP_MAC },
    };
    size_t i;
    for (i = 0; i < sizeof map / sizeof *map; i++) {
        if (strcmp(text, map[i].text) == 0)
            return map[i].why;
    }
    return WHY_REJECTED;
}

static Why error_reason(const char *text)
{
    if (strstr(text, "Operation not permitted"))
        return WHY_PERMISSION;
    if (strstr(text, "Address already in use") || strstr(text, "Device or resource busy"))
        return WHY_PORT_BUSY;
    if (starts(text, "Unable to get IP address"))
        return WHY_NO_IP;
    return WHY_ERROR;
}

// ---------------------------------------------------------------- 会话

// 重试也不会成功，继续重试只会反复提交错误的账号
static int is_fatal(Why why)
{
    return why == WHY_NO_ACCOUNT || why == WHY_BAD_PASSWORD;
}

void session_init(Session *s)
{
    memset(s, 0, sizeof *s);
}

static void leave_online(Session *s)
{
    s->online_at = 0;
    s->reach = REACH_PENDING;
    s->ping_misses = 0;
    s->authed = 0;
}

static Action begin(Session *s, long long now)
{
    s->state = ST_CONNECTING;
    s->got_switch = 0;
    s->attempt_at = now;
    s->retry_at = 0;
    leave_online(s);
    return ACT_START;
}

Action session_connect(Session *s, long long now)
{
    if (s->want && s->state != ST_WAITING)
        return ACT_NONE; // 正在连接或已在线
    s->want = 1;
    s->why = WHY_NONE;
    s->outage_at = 0;
    s->candidate = 0;
    if (s->running)
        return ACT_NONE; // 上一个后端还在下线，它退出后再启动
    return begin(s, now);
}

Action session_disconnect(Session *s)
{
    s->want = 0;
    s->why = WHY_NONE;
    s->outage_at = 0;
    s->retry_at = 0;
    leave_online(s);
    s->ip[0] = 0;
    if (!s->running) {
        s->state = ST_IDLE;
        return ACT_NONE;
    }
    s->state = ST_STOPPING;
    if (s->stopping)
        return ACT_NONE;
    s->stopping = 1;
    return ACT_STOP;
}

void session_started(Session *s, int candidates, long long now)
{
    s->running = 1;
    s->stopping = 0;
    s->timed_out = 0;
    s->candidates = candidates;
    s->alive_at = now;
    s->why = WHY_NONE;
}

static void schedule(Session *s, int was_stable, long long now)
{
    int first = s->outage_at == 0;
    if (first || s->outage_at > now)
        s->outage_at = now;
    s->candidate = 0;
    s->state = ST_WAITING;
    if (first && was_stable) {
        s->retry_interval = 1;
        s->retry_at = now + 1;
        return;
    }
    s->retry_interval = now - s->outage_at < RETRY_FAST_SPAN ? RETRY_FAST : RETRY_SLOW;
    // 从上次尝试开始时算起，保证间隔均匀
    s->retry_at = s->attempt_at + s->retry_interval;
    if (s->retry_at < now + 5)
        s->retry_at = now + 5;
    if (s->retry_at > now + s->retry_interval)
        s->retry_at = now + s->retry_interval;
}

Action session_start_failed(Session *s, Why why, long long now)
{
    s->running = 0;
    s->why = why;
    s->ip[0] = 0;
    schedule(s, 0, now);
    return ACT_NONE;
}

void session_event(Session *s, const LogEvent *ev, long long now)
{
    if (!s->running || s->stopping || s->timed_out)
        return;
    switch (ev->kind) {
    case EV_NONE:
    case EV_START:
        break;
    case EV_FIRST_REQUEST:
    case EV_IDENTITY:
        s->got_switch = 1;
        break;
    case EV_IP:
        snprintf(s->ip, sizeof s->ip, "%.15s", ev->arg);
        break;
    case EV_SUCCESS:
        s->got_switch = 1;
        s->authed = 1;
        s->why = WHY_NONE;
        break;
    case EV_HEARTBEAT:
        s->alive_at = now;
        if (s->authed && s->state == ST_CONNECTING) {
            s->state = ST_ONLINE;
            s->online_at = now;
            s->reach = REACH_PENDING;
            s->ping_misses = 0;
            s->why = WHY_NONE;
        }
        break;
    case EV_DROP:
        // 认证失败时服务器也会接着发 Failure，保留更具体的原因
        if (s->why == WHY_NONE)
            s->why = s->authed ? WHY_DROPPED : WHY_REJECTED;
        break;
    case EV_NO_RESPONSE:
        s->why = WHY_NO_RESPONSE;
        break;
    case EV_LINK_DOWN:
        s->why = WHY_LINK_DOWN;
        break;
    case EV_AUTH_FAILED:
        s->why = auth_reason(ev->arg);
        break;
    case EV_ERROR:
        // 先出现的错误更接近原因，后面的多是它引起的
        if (s->why == WHY_NONE)
            s->why = error_reason(ev->arg);
        break;
    }
}

Action session_exited(Session *s, long long now)
{
    int stable = s->online_at != 0 && now - s->online_at >= STABLE_SECS;
    int was_online = s->online_at != 0;

    s->running = 0;
    if (s->stopping) {
        s->stopping = 0;
        if (s->want) // 下线过程中用户又点了“连接”
            return begin(s, now);
        s->state = ST_IDLE;
        return ACT_NONE;
    }
    leave_online(s);
    s->ip[0] = 0;
    // 在线时的收发错误多是拔网线、网卡重置引起的，也可能是很久以前的无关错误
    if (s->why == WHY_NONE || (was_online && s->why == WHY_ERROR))
        s->why = was_online ? WHY_DROPPED : WHY_ERROR;
    if (is_fatal(s->why)) {
        s->want = 0;
        s->outage_at = 0;
        s->state = ST_FAILED;
        return ACT_NONE;
    }
    if (was_online)
        s->outage_at = 0; // 上过线，重新计时
    if (!s->got_switch && s->candidate + 1 < s->candidates) {
        long long attempt = s->attempt_at;
        int next = s->candidate + 1;
        if (s->candidate == 0)
            s->first_why = s->why;
        begin(s, now); // 同一次尝试里接着试下一块网卡
        s->attempt_at = attempt;
        s->candidate = next;
        return ACT_START;
    }
    if (!s->got_switch && s->candidate > 0)
        s->why = s->first_why; // 都没有响应，最可能的那块网卡的原因才有参考价值
    schedule(s, stable, now);
    return ACT_NONE;
}

void session_ping(Session *s, int ok)
{
    if (s->state != ST_ONLINE)
        return;
    if (ok) {
        s->ping_misses = 0;
        s->reach = REACH_OK;
    } else if (++s->ping_misses >= 3) { // 容忍偶尔丢包
        s->ping_misses = 3;
        s->reach = REACH_FAIL;
    }
}

int session_ping_delay(const Session *s)
{
    return s->ping_misses > 0 && s->reach != REACH_FAIL ? 2000 : 10000;
}

Action session_tick(Session *s, long long now)
{
    // 有些报文丢失后后端会一直等下去，既不心跳也不退出
    if (s->running && !s->stopping && !s->timed_out && now - s->alive_at > ALIVE_LIMIT) {
        s->timed_out = 1;
        s->why = s->online_at ? WHY_DROPPED : WHY_NO_RESPONSE;
        return ACT_STOP;
    }
    if (s->state != ST_WAITING)
        return ACT_NONE;
    // 系统时间被往回调时不能无限等下去
    if (s->retry_at > now + s->retry_interval)
        s->retry_at = now + s->retry_interval;
    return now >= s->retry_at ? begin(s, now) : ACT_NONE;
}

void session_resumed(Session *s, long long now)
{
    s->alive_at = now;
    if (s->state != ST_WAITING)
        return;
    s->outage_at = now;
    s->retry_interval = RETRY_FAST;
    s->retry_at = now + 5; // 网卡需要几秒才能恢复
}

// ---------------------------------------------------------------- 其他

int parse_ipv4(const char *text, unsigned char out[4])
{
    int part;
    for (part = 0; part < 4; part++) {
        int value = 0, digits = 0;
        while (*text >= '0' && *text <= '9') {
            value = value * 10 + (*text++ - '0');
            if (++digits > 3 || value > 255)
                return 0;
        }
        if (digits == 0 || *text != (part < 3 ? '.' : 0))
            return 0;
        text++;
        if (out)
            out[part] = (unsigned char)value;
    }
    return 1;
}

static int near_campus(const unsigned char ip[4], const unsigned char dns[4], const unsigned char server[4])
{
    return memcmp(ip, dns, 2) == 0 || memcmp(ip, server, 2) == 0;
}

int nic_score(const NicTraits *t, const unsigned char dns[4], const unsigned char server[4])
{
    int score = 0;
    if (t->has_ip && !(t->ip[0] == 169 && t->ip[1] == 254)) {
        score += 40;
        if (near_campus(t->ip, dns, server))
            score += 30;
        else if (t->ip[0] == 192 && t->ip[1] == 168)
            score -= 15; // 像是家用路由器网段
    }
    score += t->dns_match ? 60 : t->dns_near ? 30 : 0;
    score += t->routes ? 20 : 0;
    score += t->preferred ? 25 : 0;
    return score;
}
