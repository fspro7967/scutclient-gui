// SPDX-License-Identifier: AGPL-3.0-or-later
// 后端子进程：本程序以 --backend 再启动一次。关闭它的 stdin 即要求下线，界面意外退出时也会这样。
#include "app.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    HWND hwnd;
    HANDLE process;
    HANDLE output;
} Reader;

static HANDLE process;
static HANDLE input; // 后端 stdin 的写端

static void post(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    // 消息队列满（主线程长时间没有处理）时等一等；窗口已销毁则放弃
    while (!PostMessageW(hwnd, msg, wparam, lparam)) {
        if (!IsWindow(hwnd)) {
            if (msg == WM_APP_LINE)
                free((void *)lparam);
            return;
        }
        Sleep(50);
    }
}

static void post_line(HWND hwnd, const char *text, size_t len)
{
    char *line;
    while (len > 0 && text[len - 1] == '\r')
        len--;
    if (len == 0 || !(line = malloc(len + 1)))
        return;
    memcpy(line, text, len);
    line[len] = 0;
    post(hwnd, WM_APP_LINE, 0, (LPARAM)line);
}

static DWORD WINAPI read_output(LPVOID arg)
{
    Reader *r = arg;
    char buf[4096];
    size_t used = 0;
    DWORD n, code = 1;

    while (ReadFile(r->output, buf + used, (DWORD)(sizeof buf - used), &n, NULL) && n > 0) {
        size_t start = 0, i;
        for (i = used, used += n; i < used; i++) {
            if (buf[i] == '\n') {
                post_line(r->hwnd, buf + start, i - start);
                start = i + 1;
            }
        }
        if (start == 0 && used == sizeof buf) { // 过长的行直接截断
            post_line(r->hwnd, buf, used);
            start = used;
        }
        used -= start;
        memmove(buf, buf + start, used);
    }
    post_line(r->hwnd, buf, used);
    WaitForSingleObject(r->process, INFINITE);
    GetExitCodeProcess(r->process, &code);
    post(r->hwnd, WM_APP_EXIT, code, 0);
    CloseHandle(r->output);
    CloseHandle(r->process);
    free(r);
    return 0;
}

static void close_handle(HANDLE *h)
{
    if (*h)
        CloseHandle(*h);
    *h = NULL;
}

int child_start(HWND hwnd, const BackendParams *params)
{
    SECURITY_ATTRIBUTES inherit = { sizeof inherit, NULL, TRUE };
    HANDLE child_in = NULL, child_out = NULL, output = NULL, thread;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    WCHAR path[1024], command[1100];
    Reader *r = NULL;
    DWORD n;
    BOOL ok;

    child_closed();
    n = GetModuleFileNameW(NULL, path, COUNT(path));
    if (n == 0 || n >= COUNT(path))
        return 0;
    wcscpy(command, L"\"");
    wcscat(command, path);
    wcscat(command, L"\" --backend");

    // 只有子进程用的一端可以继承。否则它自己也持有 stdin 的写端，永远等不到关闭
    if (!CreatePipe(&child_in, &input, &inherit, 0) || !CreatePipe(&output, &child_out, &inherit, 0)
        || !SetHandleInformation(input, HANDLE_FLAG_INHERIT, 0)
        || !SetHandleInformation(output, HANDLE_FLAG_INHERIT, 0) || !(r = malloc(sizeof *r)))
        goto fail;

    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = child_in;
    si.hStdOutput = child_out;
    si.hStdError = child_out;
    if (!CreateProcessW(path, command, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi))
        goto fail;
    CloseHandle(pi.hThread);
    close_handle(&child_in);
    close_handle(&child_out);
    process = pi.hProcess;

    ok = WriteFile(input, params, sizeof *params, &n, NULL) && n == sizeof *params;
    r->hwnd = hwnd;
    r->output = output;
    ok = ok && DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &r->process, 0, FALSE,
                               DUPLICATE_SAME_ACCESS);
    if (ok) {
        thread = CreateThread(NULL, 0, read_output, r, 0, NULL);
        if (thread) {
            CloseHandle(thread);
            return 1;
        }
        CloseHandle(r->process);
    }
    TerminateProcess(process, 1);

fail:
    free(r);
    close_handle(&child_in);
    close_handle(&child_out);
    close_handle(&output);
    child_closed();
    return 0;
}

void child_stop(void)
{
    close_handle(&input);
}

void child_wait(DWORD ms)
{
    if (process)
        WaitForSingleObject(process, ms);
}

void child_kill(void)
{
    if (process)
        TerminateProcess(process, 1);
}

void child_closed(void)
{
    close_handle(&input);
    close_handle(&process);
}
