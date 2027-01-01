// SPDX-License-Identifier: AGPL-3.0-or-later
// 模拟后端，只用于测试界面：不碰网络，按学号输出真实后端会输出的日志。
//   online   上线，每 2 秒一次心跳，直到界面要求下线
//   drop     上线 3 秒后心跳无回应
//   badpass  密码错误
//   arrears  欠费
#include "../src/backend.h"

#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void say(const char *type, const char *level, const char *msg)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    printf("[%04d-%02d-%02d %02d:%02d:%02d][%-5s][%-3s]:[%s]\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
           t.wSecond, type, level, msg);
    fflush(stdout);
}

// 等待期间 stdin 关闭则下线并结束进程
static void pause_ms(HANDLE stop, DWORD ms)
{
    if (WaitForSingleObject(stop, ms) == WAIT_OBJECT_0) {
        say("ALL", "INF", "Exiting...");
        say("8021X", "INF", "Client: Send Logoff.");
        say("8021X", "INF", "Logged off.");
        ExitProcess(0);
    }
}

static DWORD WINAPI watch_stdin(LPVOID stop)
{
    char buf[16];
    DWORD n;
    while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), buf, sizeof buf, &n, NULL) && n > 0)
        ;
    SetEvent(stop);
    return 0;
}

int backend_main(void)
{
    static const char beat[] = "Server: MISC_HEART_BEAT_04. Waiting next heart beat cycle.";
    BackendParams p;
    DWORD n, got = 0;
    HANDLE stop = CreateEventW(NULL, TRUE, FALSE, NULL);

    while (got < sizeof p) {
        if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), (char *)&p + got, sizeof p - got, &n, NULL) || n == 0)
            return BACKEND_BAD_PARAMS;
        got += n;
    }
    CloseHandle(CreateThread(NULL, 0, watch_stdin, stop, 0, NULL));

    say("INIT", "INF", "IP: 222.201.123.234");
    say("8021X", "INF", "Client: Multcast Start.");
    pause_ms(stop, 300);
    say("8021X", "INF", "Received the first request.");
    say("8021X", "INF", "Server: Request Identity.");
    pause_ms(stop, 300);
    if (strcmp(p.username, "badpass") == 0 || strcmp(p.username, "arrears") == 0) {
        say("8021X", "ERROR", p.username[0] == 'b' ? "Server: Authentication failed: Username or password invalid."
                                                   : "Server: Authentication failed: This account might be expended.");
        return 1;
    }
    say("8021X", "INF", "Server: Success.");
    pause_ms(stop, 500);
    say("DRCOM", "INF", beat);
    say("DRCOM", "INF", "Server: Server Information: GBK \xBB\xB6\xD3\xAD"); // 欢迎
    say("DRCOM", "INF", "Server: Server Information: UTF-8 \xE6\xAC\xA2\xE8\xBF\x8E");
    if (strcmp(p.username, "drop") == 0) {
        pause_ms(stop, 3000);
        say("DRCOM", "ERROR", "Client: No response to last heartbeat.");
        return 1;
    }
    for (;;) {
        pause_ms(stop, 2000);
        say("DRCOM", "INF", beat);
    }
}
