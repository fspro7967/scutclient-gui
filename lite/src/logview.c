// SPDX-License-Identifier: AGPL-3.0-or-later
// 日志框。后端总是输出全部级别，这里按所选级别筛选，因此切换级别立即生效。
#include "app.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

// 各级别分开保留，否则大量跟踪日志会很快把重要的信息挤掉
enum { RINGS = 3, RING_SIZE = 1500, MAX_SHOWN = RINGS * RING_SIZE + 1000 };

typedef struct {
    unsigned long long seq;
    int level;
    WCHAR *text; // 含结尾的 \r\n
} Entry;

static Entry rings[RINGS][RING_SIZE];
static int heads[RINGS], counts[RINGS]; // heads 为最旧的一条
static unsigned long long next_seq;
static HWND edit;
static int shown_level;
static int shown; // 日志框里的条数
static int last_level = LV_INFO;

static int ring_of(int level)
{
    return level <= LV_ERROR ? 0 : level == LV_INFO ? 1 : 2;
}

static void scroll_to_end(void)
{
    const int end = GetWindowTextLengthW(edit);
    SendMessageW(edit, EM_SETSEL, end, end);
    SendMessageW(edit, EM_SCROLLCARET, 0, 0);
}

static void rebuild(void)
{
    int pos[RINGS] = { 0 }, i;
    size_t total = 1, used = 0;
    WCHAR *text;

    for (i = 0; i < RINGS; i++) {
        int k;
        for (k = 0; k < counts[i]; k++)
            total += wcslen(rings[i][(heads[i] + k) % RING_SIZE].text);
    }
    text = malloc(total * sizeof *text);
    if (!text)
        return;
    shown = 0;
    for (;;) {
        const Entry *best = NULL;
        int from = 0;
        for (i = 0; i < RINGS; i++) {
            const Entry *e = pos[i] < counts[i] ? &rings[i][(heads[i] + pos[i]) % RING_SIZE] : NULL;
            if (e && (!best || e->seq < best->seq)) {
                best = e;
                from = i;
            }
        }
        if (!best)
            break;
        pos[from]++;
        if (best->level <= shown_level) {
            const size_t n = wcslen(best->text);
            memcpy(text + used, best->text, n * sizeof *text);
            used += n;
            shown++;
        }
    }
    text[used] = 0;
    SendMessageW(edit, WM_SETREDRAW, FALSE, 0);
    SetWindowTextW(edit, text);
    scroll_to_end();
    SendMessageW(edit, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(edit, NULL, TRUE);
    free(text);
}

// 用户往回翻看或选中文字时，不打断
static void append(const WCHAR *text)
{
    SCROLLINFO si = { sizeof si, SIF_ALL, 0, 0, 0, 0, 0 };
    DWORD from = 0, to = 0;
    int first, end, follow;

    GetScrollInfo(edit, SB_VERT, &si);
    SendMessageW(edit, EM_GETSEL, (WPARAM)&from, (LPARAM)&to);
    first = (int)SendMessageW(edit, EM_GETFIRSTVISIBLELINE, 0, 0);
    follow = from == to && si.nPos + (int)si.nPage >= si.nMax;

    if (!follow)
        SendMessageW(edit, WM_SETREDRAW, FALSE, 0);
    end = GetWindowTextLengthW(edit);
    SendMessageW(edit, EM_SETSEL, end, end);
    SendMessageW(edit, EM_REPLACESEL, FALSE, (LPARAM)text);
    if (!follow) {
        SendMessageW(edit, EM_SETSEL, from, to);
        SendMessageW(edit, EM_LINESCROLL, 0, first - SendMessageW(edit, EM_GETFIRSTVISIBLELINE, 0, 0));
        SendMessageW(edit, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(edit, NULL, TRUE);
    }
}

static void add(WCHAR *text, int level)
{
    const int r = ring_of(level);
    Entry *e;
    if (counts[r] == RING_SIZE) {
        free(rings[r][heads[r]].text);
        heads[r] = (heads[r] + 1) % RING_SIZE;
        counts[r]--;
    }
    e = &rings[r][(heads[r] + counts[r]++) % RING_SIZE];
    e->seq = next_seq++;
    e->level = level;
    e->text = text;
    last_level = level;

    if (level > shown_level)
        return;
    if (++shown > MAX_SHOWN)
        rebuild();
    else
        append(text);
}

void logview_init(HWND hwnd, int level)
{
    edit = hwnd;
    shown_level = level;
    SendMessageW(edit, EM_SETLIMITTEXT, 0, 0); // 默认只有 32K 字符
}

void logview_set_level(int level)
{
    if (level == shown_level)
        return;
    shown_level = level;
    rebuild();
}

void logview_add_raw(const char *line, int level)
{
    // 服务器推送的文字可能是 UTF-8 或 GBK，与系统语言无关
    UINT page = CP_UTF8;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line, -1, NULL, 0), i;
    WCHAR *text;
    if (n <= 0)
        n = MultiByteToWideChar(page = 936, 0, line, -1, NULL, 0);
    text = n > 0 ? malloc((size_t)(n + 2) * sizeof *text) : NULL;
    if (!text)
        return;
    MultiByteToWideChar(page, 0, line, -1, text, n);
    for (i = 0; i < n - 1; i++) {
        if (text[i] < L' ' && text[i] != L'\t')
            text[i] = L' ';
    }
    wcscpy(text + n - 1, L"\r\n");
    add(text, level ? level : last_level);
}

void logview_add(int level, const WCHAR *format, ...)
{
    WCHAR body[512], *text;
    SYSTEMTIME t;
    va_list args;
    const size_t cap = COUNT(body) + 64;

    va_start(args, format);
    _vsnwprintf(body, COUNT(body) - 1, format, args);
    va_end(args);
    body[COUNT(body) - 1] = 0;
    text = malloc(cap * sizeof *text);
    if (!text)
        return;
    GetLocalTime(&t);
    _snwprintf(text, cap - 1, L"[%04d-%02d-%02d %02d:%02d:%02d][GUI  ][%ls]:[%ls]\r\n", t.wYear, t.wMonth, t.wDay,
               t.wHour, t.wMinute, t.wSecond, level == LV_ERROR ? L"ERROR" : L"INF", body);
    text[cap - 1] = 0;
    add(text, level);
}
