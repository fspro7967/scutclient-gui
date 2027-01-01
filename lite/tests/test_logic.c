// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../src/logic.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

static LogEvent parse(const char *level, const char *msg)
{
    char line[512];
    LogEvent ev;
    snprintf(line, sizeof line, "[2027-01-01 12:00:00][8021X][%-3s]:[%s]\r\n", level, msg);
    parse_log_line(line, &ev);
    return ev;
}

static void feed(Session *s, const char *level, const char *msg, long long now)
{
    LogEvent ev = parse(level, msg);
    session_event(s, &ev, now);
}

static void go_online(Session *s, long long now)
{
    session_started(s, 1, now);
    feed(s, "INF", "IP: 10.1.2.3", now);
    feed(s, "INF", "Received the first request.", now);
    feed(s, "INF", "Server: Success.", now);
    feed(s, "INF", "Server: MISC_HEART_BEAT_04. Waiting next heart beat cycle.", now);
}

// 从开始等待起，一直推进到下一次尝试，返回尝试的时间；超过 limit 秒没有则返回 -1
static long long next_attempt(Session *s, long long now, long long limit)
{
    long long t;
    for (t = now; t <= now + limit; t++) {
        if (session_tick(s, t) == ACT_START)
            return t;
    }
    return -1;
}

static void test_parse(void)
{
    LogEvent ev = parse("INF", "Server: Success.");
    CHECK(ev.kind == EV_SUCCESS && ev.level == LV_INFO);
    ev = parse("TRACE", "00000000 01 02");
    CHECK(ev.kind == EV_NONE && ev.level == LV_TRACE);
    ev = parse("INF", "IP: 10.1.2.3");
    CHECK(ev.kind == EV_IP && strcmp(ev.arg, "10.1.2.3") == 0);
    ev = parse("ERROR", "Server: Authentication failed: Account does not exist.");
    CHECK(ev.kind == EV_AUTH_FAILED && strcmp(ev.arg, "Account does not exist.") == 0);
    ev = parse("ERROR", "{ABC} link down. Please check it.");
    CHECK(ev.kind == EV_LINK_DOWN);
    ev = parse("ERROR", "Client: No response to last heartbeat.");
    CHECK(ev.kind == EV_DROP);
    // 服务器推送的文字里出现的关键字不能误判
    ev = parse("INF", "Server: Server Information: Server: Success.");
    CHECK(ev.kind == EV_NONE);
    parse_log_line("some text", &ev);
    CHECK(ev.level == 0 && ev.kind == EV_NONE);
    parse_log_line("", &ev);
    CHECK(ev.level == 0);
    parse_log_line("[a][b][INF", &ev);
    CHECK(ev.level == 0);
}

static void test_online(void)
{
    Session s;
    session_init(&s);
    CHECK(session_connect(&s, 1000) == ACT_START);
    CHECK(session_connect(&s, 1000) == ACT_NONE);
    session_started(&s, 1, 1000);
    feed(&s, "INF", "Received the first request.", 1000);
    feed(&s, "INF", "Server: Success.", 1001);
    CHECK(s.state == ST_CONNECTING); // 心跳完成之前不算在线
    feed(&s, "INF", "Server: MISC_HEART_BEAT_04. Waiting next heart beat cycle.", 1003);
    CHECK(s.state == ST_ONLINE && s.online_at == 1003 && s.reach == REACH_PENDING);
    session_ping(&s, 1);
    CHECK(s.reach == REACH_OK && session_ping_delay(&s) == 10000);
    session_ping(&s, 0);
    session_ping(&s, 0);
    CHECK(s.reach == REACH_OK && session_ping_delay(&s) == 2000);
    session_ping(&s, 0);
    CHECK(s.reach == REACH_FAIL && s.state == ST_ONLINE && session_ping_delay(&s) == 10000);
    session_ping(&s, 1);
    CHECK(s.reach == REACH_OK);
    feed(&s, "INF", "Server: MISC_HEART_BEAT_04. Waiting next heart beat cycle.", 1020);
    CHECK(s.online_at == 1003 && s.reach == REACH_OK);
    CHECK(session_disconnect(&s) == ACT_STOP && s.state == ST_STOPPING);
    CHECK(session_disconnect(&s) == ACT_NONE);
    CHECK(session_exited(&s, 1030) == ACT_NONE && s.state == ST_IDLE);
    CHECK(session_tick(&s, 99999) == ACT_NONE);
}

static void test_retry(void)
{
    Session s;
    long long t, drop, prev;
    int fast = 0, slow = 0;

    session_init(&s);
    session_connect(&s, 0);
    go_online(&s, 10);
    drop = 1000;
    feed(&s, "ERROR", "Client: No response to last heartbeat.", drop);
    CHECK(session_exited(&s, drop) == ACT_NONE);
    CHECK(s.state == ST_WAITING && s.why == WHY_DROPPED && s.online_at == 0);
    t = next_attempt(&s, drop, 10);
    CHECK(t == drop + 1); // 稳定在线后断线，立即试一次

    // 之后一直没有响应，每次尝试耗时 8 秒
    prev = t;
    while (t >= 0 && t < drop + 4 * 3600) {
        session_started(&s, 1, t);
        feed(&s, "ERROR", "Error! No Response", t + 8);
        CHECK(session_exited(&s, t + 8) == ACT_NONE);
        CHECK(s.why == WHY_NO_RESPONSE);
        prev = t;
        t = next_attempt(&s, t + 8, 3600);
        if (t - prev == RETRY_FAST) {
            CHECK(prev + 8 - drop < RETRY_FAST_SPAN);
            fast++;
        } else {
            CHECK(t - prev == RETRY_SLOW);
            slow++;
        }
    }
    CHECK(fast == 60);
    CHECK(slow == 6);

    // 重新上线后重新计时
    go_online(&s, t);
    session_exited(&s, t + 500);
    CHECK(next_attempt(&s, t + 500, 10) == t + 501);
    session_started(&s, 1, t + 501);
    session_exited(&s, t + 505);
    CHECK(next_attempt(&s, t + 505, 3600) == t + 561);
}

// 后端卡住：不退出，也不再心跳
static void test_watchdog(void)
{
    Session s;
    long long t;

    session_init(&s);
    session_connect(&s, 0);
    session_started(&s, 1, 0);
    feed(&s, "INF", "Received the first request.", 3);
    feed(&s, "INF", "Server: Request Identity.", 3);
    for (t = 3; t <= 60; t++)
        CHECK(session_tick(&s, t) == ACT_NONE);
    CHECK(session_tick(&s, 61) == ACT_STOP);
    CHECK(session_tick(&s, 62) == ACT_NONE); // 只要求一次
    feed(&s, "ERROR", "Logoff: select socket failed: x", 62);
    CHECK(session_exited(&s, 63) == ACT_NONE);
    CHECK(s.state == ST_WAITING && s.why == WHY_NO_RESPONSE && s.want);
    t = next_attempt(&s, 63, 100);
    CHECK(t == 68);

    go_online(&s, t);
    for (; t < 1000; t++) {
        CHECK(session_tick(&s, t) == ACT_NONE);
        if (t % 14 == 0)
            feed(&s, "INF", "Server: MISC_HEART_BEAT_04. Waiting next heart beat cycle.", t);
    }
    while (session_tick(&s, t) == ACT_NONE && t < 2000)
        t++;
    CHECK(t > 1040 && t < 1060);
    CHECK(session_exited(&s, t + 1) == ACT_NONE);
    CHECK(s.why == WHY_DROPPED && next_attempt(&s, t + 1, 10) == t + 2);

    // 卡住期间用户点“断开”
    session_started(&s, 1, 2000);
    CHECK(session_tick(&s, 2100) == ACT_STOP);
    CHECK(session_disconnect(&s) == ACT_STOP);
    CHECK(session_exited(&s, 2101) == ACT_NONE && s.state == ST_IDLE);

    // 刚从睡眠中醒来，给它时间恢复
    session_connect(&s, 3000);
    go_online(&s, 3000);
    session_resumed(&s, 9000);
    CHECK(session_tick(&s, 9000) == ACT_NONE && s.state == ST_ONLINE);
}

static void test_reasons(void)
{
    Session s;
    session_init(&s);
    session_connect(&s, 0);
    session_started(&s, 1, 0);
    feed(&s, "INF", "Received the first request.", 0);
    feed(&s, "INF", "Server: Notification: unknown text", 1);
    feed(&s, "ERROR", "Server: Failure.", 1); // 还没上线，不能说是“连接中断”
    session_exited(&s, 2);
    CHECK(s.why == WHY_REJECTED && s.state == ST_WAITING);

    session_connect(&s, 10);
    go_online(&s, 10);
    feed(&s, "ERROR", "auth_UDP_Sender error: Network is unreachable", 500); // 拔网线
    session_exited(&s, 501);
    CHECK(s.why == WHY_DROPPED);
}

static void test_flapping(void)
{
    Session s;
    session_init(&s);
    session_connect(&s, 0);
    go_online(&s, 0);
    session_exited(&s, 5); // 上线几秒就断，不立即重拨
    CHECK(next_attempt(&s, 5, 3600) == 60);
}

static void test_fatal(void)
{
    static const struct { const char *text; int fatal; } cases[] = {
        { "Account does not exist.", 1 },
        { "Username or password invalid.", 1 },
        { "You are not allowed to access the internet now.", 0 },
        { "This account is in use.", 0 },
        { "This account might be expended.", 0 },
        { "AdminReset", 0 },
    };
    size_t i;
    for (i = 0; i < sizeof cases / sizeof *cases; i++) {
        Session s;
        char msg[128];
        session_init(&s);
        session_connect(&s, 0);
        session_started(&s, 3, 0);
        feed(&s, "INF", "Received the first request.", 0);
        snprintf(msg, sizeof msg, "Server: Authentication failed: %s", cases[i].text);
        feed(&s, "ERROR", msg, 1);
        feed(&s, "ERROR", "Server: Failure.", 1); // 不能覆盖原因
        CHECK(session_exited(&s, 2) == ACT_NONE);
        CHECK(s.state == (cases[i].fatal ? ST_FAILED : ST_WAITING));
        CHECK(s.why != WHY_DROPPED);
        if (cases[i].fatal) {
            CHECK(session_tick(&s, 100000) == ACT_NONE);
            CHECK(session_connect(&s, 100000) == ACT_START); // 改正后可以再连
        }
    }
}

static void test_manual(void)
{
    Session s;
    session_init(&s);
    session_connect(&s, 0);
    session_start_failed(&s, WHY_NO_ADAPTER, 0);
    CHECK(s.state == ST_WAITING && s.retry_at == 60);
    CHECK(session_connect(&s, 20) == ACT_START); // 等待期间点“连接”立即重试
    session_start_failed(&s, WHY_NO_ADAPTER, 20);
    CHECK(session_disconnect(&s) == ACT_NONE && s.state == ST_IDLE);
    CHECK(session_tick(&s, 1000) == ACT_NONE);

    // 下线过程中点“连接”：等旧进程退出后再启动
    session_connect(&s, 0);
    session_started(&s, 1, 0);
    CHECK(session_disconnect(&s) == ACT_STOP);
    CHECK(session_connect(&s, 1) == ACT_NONE);
    CHECK(session_exited(&s, 2) == ACT_START && s.state == ST_CONNECTING);
    // 再反悔
    session_started(&s, 1, 2);
    session_disconnect(&s);
    session_connect(&s, 3);
    session_disconnect(&s);
    CHECK(session_exited(&s, 4) == ACT_NONE && s.state == ST_IDLE);
}

static void test_candidates(void)
{
    Session s;
    session_init(&s);
    session_connect(&s, 0);
    session_started(&s, 2, 0);
    feed(&s, "ERROR", "Error! No Response", 8);
    CHECK(session_exited(&s, 8) == ACT_START && s.candidate == 1);
    session_started(&s, 2, 8);
    feed(&s, "ERROR", "Error! No Response", 16);
    CHECK(session_exited(&s, 16) == ACT_NONE && s.candidate == 0 && s.state == ST_WAITING);
    CHECK(s.retry_at == 60); // 从第一块网卡开始时算起
    // 有交换机响应就不再换网卡
    CHECK(session_connect(&s, 20) == ACT_START);
    session_started(&s, 2, 20);
    feed(&s, "INF", "Received the first request.", 21);
    CHECK(session_exited(&s, 22) == ACT_NONE);

    // 显示最可能的那块网卡的原因
    session_connect(&s, 30);
    session_started(&s, 2, 30);
    feed(&s, "ERROR", "Bind UDP socket to IP failed: Address already in use", 31);
    CHECK(session_exited(&s, 32) == ACT_START);
    session_started(&s, 2, 32);
    feed(&s, "ERROR", "Error! No Response", 40);
    session_exited(&s, 40);
    CHECK(s.why == WHY_PORT_BUSY);
}

static void test_clock(void)
{
    Session s;
    session_init(&s);
    session_connect(&s, 100000);
    session_start_failed(&s, WHY_NO_ADAPTER, 100000);
    CHECK(session_tick(&s, 50000) == ACT_NONE); // 时间往回调
    CHECK(next_attempt(&s, 50000, 3600) == 50060);
    session_start_failed(&s, WHY_NO_ADAPTER, 50060);
    CHECK(s.retry_at == 50120 && s.outage_at == 50060);
    session_resumed(&s, 90000); // 睡眠后唤醒，重新按每分钟一次
    CHECK(next_attempt(&s, 90000, 3600) == 90005);
    session_start_failed(&s, WHY_NO_ADAPTER, 90005);
    CHECK(next_attempt(&s, 90005, 3600) == 90065);
}

static void test_misc(void)
{
    static const unsigned char dns[4] = { 222, 201, 130, 30 }, server[4] = { 202, 38, 210, 131 };
    unsigned char ip[4];
    NicTraits campus = { 1, { 222, 201, 5, 6 }, 0, 0, 0, 0 };
    NicTraits home = { 1, { 192, 168, 1, 2 }, 0, 0, 1, 0 };
    NicTraits none = { 0 };
    NicTraits link_local = { 1, { 169, 254, 1, 2 }, 0, 0, 0, 0 };

    CHECK(parse_ipv4("222.201.130.30", ip) && memcmp(ip, dns, 4) == 0);
    CHECK(parse_ipv4("0.0.0.0", NULL));
    CHECK(!parse_ipv4("", NULL));
    CHECK(!parse_ipv4("1.2.3", NULL));
    CHECK(!parse_ipv4("1.2.3.4.5", NULL));
    CHECK(!parse_ipv4("1.2.3.256", NULL));
    CHECK(!parse_ipv4("1.2.3.4 ", NULL));
    CHECK(!parse_ipv4("1..3.4", NULL));
    CHECK(nic_score(&campus, dns, server) > nic_score(&home, dns, server));
    CHECK(nic_score(&home, dns, server) > nic_score(&none, dns, server));
    CHECK(nic_score(&link_local, dns, server) == nic_score(&none, dns, server));
}

int main(void)
{
    test_parse();
    test_online();
    test_retry();
    test_watchdog();
    test_reasons();
    test_flapping();
    test_fatal();
    test_manual();
    test_candidates();
    test_clock();
    test_misc();
    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
