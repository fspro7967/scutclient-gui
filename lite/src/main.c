// SPDX-License-Identifier: AGPL-3.0-or-later
// 程序入口与界面。同一个 exe 有两种角色：界面，以及带 --backend 参数启动的后端（见 backend.h）。
#include "app.h"
#include "resource.h"

#include <commctrl.h>
#include <uxtheme.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <wchar.h>

#define STR2(x) #x
#define STR(x) STR2(x)
#define VERSION_TEXT STR(APP_VERSION_MAJOR) "." STR(APP_VERSION_MINOR) "." STR(APP_VERSION_PATCH)
#define APP_TITLE L"scutclient 轻量版"

enum { PAGE_CONNECT, PAGE_ACCOUNT, PAGE_NETWORK, PAGE_LOG, PAGE_ABOUT, PAGES };
enum { TIMER_TICK = 1, TIMER_PING, TIMER_KILL };
enum { KILL_MS = 10000 }; // 后端可能正在等系统服务停止，最多约 5 秒，强制结束会使服务得不到恢复

static HWND window, tabs, statusbar, pages[PAGES];
static Config config;
static Session session;
static BackendParams params; // 点“连接”时的设置，自动重连沿用
static WCHAR active_user[64];
static Nic nics[8];
static int nic_count;
static UINT ping_tag; // 丢弃上一次在线期间发出的 ping 的结果

static WCHAR status_text[96];
static COLORREF status_color;

// 不用系统时间：上线后校时会使在线时间出错。睡眠期间也会走
static long long now_secs(void)
{
    return (long long)(GetTickCount64() / 1000);
}

static HWND item(int page, int id)
{
    return GetDlgItem(pages[page], id);
}

// ---------------------------------------------------------------- 状态栏

static const WCHAR *why_text(Why why)
{
    switch (why) {
    case WHY_NONE:         return L"";
    case WHY_NO_ACCOUNT:   return L"账号不存在";
    case WHY_BAD_PASSWORD: return L"学号或密码错误";
    case WHY_TIME:         return L"当前时段不允许上网";
    case WHY_IN_USE:       return L"账号已在别处登录";
    case WHY_ARREARS:      return L"账号可能已欠费或过期";
    case WHY_SUSPENDED:    return L"账号已停用";
    case WHY_QUOTA:        return L"时长或流量已用完";
    case WHY_IP_MAC:       return L"不允许使用当前 IP/MAC";
    case WHY_REJECTED:     return L"认证被拒绝";
    case WHY_DROPPED:      return L"连接中断";
    case WHY_NO_RESPONSE:  return L"交换机无响应";
    case WHY_LINK_DOWN:    return L"网线已断开";
    case WHY_NO_ADAPTER:   return L"没有已连接的有线网卡";
    case WHY_NO_IP:        return L"网卡没有 IP 地址";
    case WHY_PERMISSION:   return L"没有管理员权限";
    case WHY_PORT_BUSY:    return L"网卡或端口被占用";
    case WHY_ERROR:        break;
    }
    return L"连接失败";
}

static void set_part(int part, const WCHAR *text)
{
    WCHAR old[128] = L"";
    if (LOWORD(SendMessageW(statusbar, SB_GETTEXTLENGTHW, part, 0)) < COUNT(old))
        SendMessageW(statusbar, SB_GETTEXTW, part, (LPARAM)old);
    if (wcscmp(old, text) != 0) // 避免每秒重绘闪烁
        SendMessageW(statusbar, SB_SETTEXTW, part, (LPARAM)text);
}

static void update_status(void)
{
    const COLORREF gray = RGB(140, 140, 140), yellow = RGB(222, 160, 0), green = RGB(0, 160, 70),
                   orange = RGB(232, 100, 0), red = RGB(210, 40, 40);
    const long long now = now_secs();
    WCHAR text[96] = L"未连接", part[96];
    COLORREF color = gray;

    switch (session.state) {
    case ST_IDLE:
        break;
    case ST_CONNECTING:
        color = yellow;
        wcscpy(text, session.authed ? L"认证成功，等待心跳…" : session.got_switch ? L"正在认证…" : L"正在连接…");
        break;
    case ST_ONLINE:
        color = session.reach == REACH_OK ? green : session.reach == REACH_FAIL ? orange : yellow;
        wcscpy(text, session.reach == REACH_OK     ? L"在线"
                     : session.reach == REACH_FAIL ? L"已认证，外网不通"
                                                   : L"已认证，正在检测外网…");
        break;
    case ST_STOPPING:
        color = yellow;
        wcscpy(text, session.want ? L"正在重新连接…" : L"正在断开…");
        break;
    case ST_WAITING: {
        const int left = session.retry_at > now ? (int)(session.retry_at - now) : 0;
        color = yellow;
        swprintf(text, COUNT(text), L"%ls，%02d:%02d 后重试", why_text(session.why), left / 60, left % 60);
        break;
    }
    case ST_FAILED:
        color = red;
        wcscpy(text, why_text(session.why));
        break;
    }
    if (wcscmp(text, status_text) != 0 || color != status_color) {
        wcscpy(status_text, text);
        status_color = color;
        // 自绘内容变化时控件不一定重绘，文字放在 status_text 里
        SendMessageW(statusbar, SB_SETTEXTW, 0 | SBT_OWNERDRAW, (LPARAM)status_text);
        InvalidateRect(statusbar, NULL, TRUE);
    }

    if (session.online_at) {
        const long long secs = now > session.online_at ? now - session.online_at : 0;
        swprintf(part, COUNT(part), L"在线时间 %02d:%02d:%02d", (int)(secs / 3600), (int)(secs / 60 % 60),
                 (int)(secs % 60));
    } else {
        wcscpy(part, L"在线时间 --:--:--");
    }
    set_part(1, part);
    swprintf(part, COUNT(part), L"用户 %ls", active_user[0] ? active_user : L"--");
    set_part(2, part);
    if (session.ip[0])
        swprintf(part, COUNT(part), L"IP %hs", session.ip);
    else
        wcscpy(part, L"IP --");
    set_part(3, part);
}

static void draw_status(const DRAWITEMSTRUCT *d)
{
    static HFONT dot_font;
    RECT rc = d->rcItem;
    HGDIOBJ font;
    SIZE dot;
    const int mode = SetBkMode(d->hDC, TRANSPARENT);
    const COLORREF old = SetTextColor(d->hDC, status_color);
    rc.left += 4;
    // 用字符画圆点，边缘有抗锯齿。正文字号的圆点太小，放大一些
    if (!dot_font) {
        LOGFONTW lf;
        GetObjectW(GetCurrentObject(d->hDC, OBJ_FONT), sizeof lf, &lf);
        lf.lfHeight = lf.lfHeight * 7 / 4;
        lf.lfWidth = 0;
        dot_font = CreateFontIndirectW(&lf);
    }
    font = SelectObject(d->hDC, dot_font);
    GetTextExtentPoint32W(d->hDC, L"●", 1, &dot);
    DrawTextW(d->hDC, L"●", 1, &rc, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_NOCLIP);
    SelectObject(d->hDC, font);
    rc.left += dot.cx + 2;
    SetTextColor(d->hDC, GetSysColor(COLOR_BTNTEXT));
    DrawTextW(d->hDC, status_text, -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    SetTextColor(d->hDC, old);
    SetBkMode(d->hDC, mode);
}

static void update_ui(void)
{
    static int can_connect = -1, can_disconnect = -1;
    // 等待重试时也可以点“连接”，立即重试
    const int connect = !session.want || session.state == ST_WAITING;
    const int disconnect = session.want;
    const HWND focus = GetFocus();

    update_status();
    if (connect != can_connect)
        EnableWindow(item(PAGE_CONNECT, IDC_CONNECT), can_connect = connect);
    if (disconnect != can_disconnect)
        EnableWindow(item(PAGE_CONNECT, IDC_DISCONNECT), can_disconnect = disconnect);
    // 有焦点的按钮被禁用后键盘会失灵，把焦点移到另一个
    if (focus && !IsWindowEnabled(focus) && GetParent(focus) == pages[PAGE_CONNECT])
        SendMessageW(pages[PAGE_CONNECT], WM_NEXTDLGCTL,
                     (WPARAM)item(PAGE_CONNECT, connect ? IDC_CONNECT : IDC_DISCONNECT), TRUE);
}

// ---------------------------------------------------------------- 连接

static void perform(Action action);

static void log_waiting(void)
{
    const time_t at = time(NULL) + (time_t)(session.retry_at - now_secs());
    const struct tm *t = localtime(&at);
    if (session.state == ST_WAITING && t)
        logview_add(LV_INFO, L"%ls，将于 %02d:%02d:%02d 重试", why_text(session.why), t->tm_hour, t->tm_min,
                    t->tm_sec);
}

static void launch(void)
{
    Why why = WHY_NO_ADAPTER;
    if (session.candidate == 0)
        nic_count = net_find_nics(nics, COUNT(nics), params.dns, params.server, config.iface);
    if (session.candidate < nic_count) {
        const Nic *nic = &nics[session.candidate];
        logview_add(LV_INFO, L"使用网卡：%ls（%d/%d）", nic->name, session.candidate + 1, nic_count);
        snprintf(params.iface, sizeof params.iface, "%s", nic->guid);
        if (child_start(window, &params)) {
            session_started(&session, nic_count, now_secs());
            return;
        }
        logview_add(LV_ERROR, L"无法启动后端进程，错误代码 %lu", GetLastError());
        why = WHY_ERROR;
    }
    perform(session_start_failed(&session, why, now_secs()));
    log_waiting();
}

static void perform(Action action)
{
    switch (action) {
    case ACT_NONE:
        break;
    case ACT_START:
        launch();
        break;
    case ACT_STOP:
        child_stop();
        SetTimer(window, TIMER_KILL, KILL_MS, NULL);
        break;
    }
}

static void on_line(const char *line)
{
    const State before = session.state;
    LogEvent ev;
    parse_log_line(line, &ev);
    logview_add_raw(line, ev.level);
    session_event(&session, &ev, now_secs());

    if (session.got_switch && !session.stopping && strcmp(config.iface, params.iface) != 0) {
        snprintf(config.iface, sizeof config.iface, "%s", params.iface); // 下次优先
        config_save_iface(config.iface);
    }
    if (before != ST_ONLINE && session.state == ST_ONLINE) {
        ping_tag++;
        SetTimer(window, TIMER_PING, 500, NULL);
        logview_add(LV_INFO, L"已上线");
    }
    update_ui();
}

static void on_exit_code(DWORD code)
{
    Action action;
    KillTimer(window, TIMER_KILL);
    KillTimer(window, TIMER_PING);
    child_closed();
    ping_tag++;
    action = session_exited(&session, now_secs());
    if (session.state == ST_FAILED)
        logview_add(LV_ERROR, L"%ls，已停止重试。请检查“认证”页后重新连接", why_text(session.why));
    else if (session.state == ST_IDLE)
        logview_add(LV_INFO, L"已断开");
    else if (session.why == WHY_ERROR)
        logview_add(LV_ERROR, L"连接失败，后端退出码 %lu", code);
    log_waiting();
    perform(action);
    update_ui();
}

static void on_ping(UINT tag, int ok)
{
    const Reach before = session.reach;
    if (tag != ping_tag || session.state != ST_ONLINE)
        return;
    session_ping(&session, ok);
    if (session.reach != before) {
        if (session.reach == REACH_OK)
            logview_add(LV_INFO, L"外网正常");
        else
            logview_add(LV_ERROR, L"已认证，但外网不通（114.114.114.114 和 223.5.5.5 均无响应）");
    }
    SetTimer(window, TIMER_PING, (UINT)session_ping_delay(&session), NULL);
    update_ui();
}

// ---------------------------------------------------------------- 设置

static void read_field(int page, int id, WCHAR *out, int cap)
{
    WCHAR *p, *end;
    GetWindowTextW(item(page, id), out, cap);
    if (id == IDC_PASSWORD)
        return; // 密码里的空格要保留
    for (p = out; *p == L' ' || *p == L'\t'; p++)
        ;
    for (end = p + wcslen(p); end > p && (end[-1] == L' ' || end[-1] == L'\t'); end--)
        ;
    *end = 0;
    memmove(out, p, (size_t)(end - p + 1) * sizeof *out);
}

static void read_fields(void)
{
    read_field(PAGE_ACCOUNT, IDC_USERNAME, config.username, COUNT(config.username));
    read_field(PAGE_ACCOUNT, IDC_PASSWORD, config.password, COUNT(config.password));
    read_field(PAGE_NETWORK, IDC_SERVER, config.server, COUNT(config.server));
    read_field(PAGE_NETWORK, IDC_DNS, config.dns, COUNT(config.dns));
    read_field(PAGE_NETWORK, IDC_HOSTNAME, config.hostname, COUNT(config.hostname));
    config.remember = IsDlgButtonChecked(pages[PAGE_ACCOUNT], IDC_REMEMBER) == BST_CHECKED;
}

static void save(void)
{
    read_fields();
    if (!config_save(&config))
        logview_add(LV_ERROR, L"设置保存失败");
}

static void select_page(int page)
{
    int i;
    TabCtrl_SetCurSel(tabs, page);
    for (i = 0; i < PAGES; i++)
        ShowWindow(pages[i], i == page ? SW_SHOWNA : SW_HIDE);
}

static int reject(int page, int id, const WCHAR *text)
{
    select_page(page);
    MessageBoxW(window, text, APP_TITLE, MB_ICONWARNING);
    SendMessageW(pages[page], WM_NEXTDLGCTL, (WPARAM)item(page, id), TRUE);
    return 0;
}

// 转成 GBK，放不下或无法表示时返回 0。固定用 936：服务器按 GBK 处理，与系统语言无关
static int to_gbk(const WCHAR *text, char *out, int cap)
{
    BOOL lossy = FALSE;
    const int n = WideCharToMultiByte(936, WC_NO_BEST_FIT_CHARS, text, -1, out, cap, NULL, &lossy);
    return n > 0 && !lossy;
}

// 检查设置并填入 *p，有问题时提示并返回 0
static int prepare(BackendParams *p)
{
    memset(p, 0, sizeof *p);
    memcpy(p->magic, BACKEND_MAGIC, sizeof p->magic);
    if (!config.username[0])
        return reject(PAGE_ACCOUNT, IDC_USERNAME, L"请填写学号。");
    if (!to_gbk(config.username, p->username, sizeof p->username))
        return reject(PAGE_ACCOUNT, IDC_USERNAME, L"学号过长或含有无法识别的字符。");
    if (!config.password[0])
        return reject(PAGE_ACCOUNT, IDC_PASSWORD, L"请填写密码。");
    if (!to_gbk(config.password, p->password, sizeof p->password))
        return reject(PAGE_ACCOUNT, IDC_PASSWORD, L"密码过长或含有无法识别的字符。");
    if (!to_gbk(config.server, p->server, sizeof p->server) || !parse_ipv4(p->server, NULL))
        return reject(PAGE_NETWORK, IDC_SERVER, L"认证服务器不是有效的 IPv4 地址。");
    if (!to_gbk(config.dns, p->dns, sizeof p->dns) || !parse_ipv4(p->dns, NULL))
        return reject(PAGE_NETWORK, IDC_DNS, L"DNS 不是有效的 IPv4 地址。");
    if (!config.hostname[0] || !to_gbk(config.hostname, p->hostname, sizeof p->hostname))
        return reject(PAGE_NETWORK, IDC_HOSTNAME, L"主机名为空、过长或含有无法识别的字符。");
    return 1;
}

static void on_connect(void)
{
    BackendParams checked;
    int ok;
    if (session.want && session.state != ST_WAITING)
        return;
    save();
    // 通过检查之后才替换：等待重试时，自动重连还要用原来的设置
    ok = prepare(&checked);
    if (ok)
        params = checked;
    SecureZeroMemory(&checked, sizeof checked);
    if (!ok)
        return;
    wcscpy(active_user, config.username);
    perform(session_connect(&session, now_secs()));
    update_ui();
}

static void on_disconnect(void)
{
    perform(session_disconnect(&session));
    KillTimer(window, TIMER_PING);
    update_ui();
}

// ---------------------------------------------------------------- 窗口

static void layout(void)
{
    RECT client, bar, tab, part = { 4, 0, 106, 0 };
    int edges[4], i, w, h;
    HWND a, b, log;

    GetClientRect(window, &client);
    SendMessageW(statusbar, WM_SIZE, 0, 0);
    GetWindowRect(statusbar, &bar);

    // 对话框单位换算成像素：part.left 为边距，part.right 为一格的宽度
    MapDialogRect(window, &part);
    edges[3] = -1;
    edges[2] = client.right - part.right * 76 / 106;
    edges[1] = edges[2] - part.right * 74 / 106;
    edges[0] = edges[1] - part.right * 72 / 106;
    SendMessageW(statusbar, SB_SETPARTS, COUNT(edges), (LPARAM)edges);

    tab.left = tab.top = part.left;
    tab.right = client.right - part.left;
    tab.bottom = client.bottom - (bar.bottom - bar.top) - part.left;
    MoveWindow(tabs, tab.left, tab.top, tab.right - tab.left, tab.bottom - tab.top, TRUE);
    TabCtrl_AdjustRect(tabs, FALSE, &tab);
    w = tab.right - tab.left;
    h = tab.bottom - tab.top;
    for (i = 0; i < PAGES; i++)
        SetWindowPos(pages[i], HWND_TOP, tab.left, tab.top, w, h, SWP_NOACTIVATE);

    // 两个按钮居中
    a = item(PAGE_CONNECT, IDC_CONNECT);
    b = item(PAGE_CONNECT, IDC_DISCONNECT);
    GetWindowRect(a, &bar);
    i = part.left * 2;
    SetWindowPos(a, NULL, w / 2 - i - (bar.right - bar.left), (h - (bar.bottom - bar.top)) / 2, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER);
    SetWindowPos(b, NULL, w / 2 + i, (h - (bar.bottom - bar.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);

    // 日志框填满剩余空间
    log = item(PAGE_LOG, IDC_LOG);
    GetWindowRect(log, &bar);
    MapWindowPoints(NULL, pages[PAGE_LOG], (POINT *)&bar, 2);
    MoveWindow(log, bar.left, bar.top, w - bar.left * 2, h - bar.top - bar.left, TRUE);
}

static INT_PTR CALLBACK page_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    (void)lparam;
    switch (msg) {
    case WM_INITDIALOG:
        EnableThemeDialogTexture(hwnd, ETDT_ENABLETAB);
        return FALSE;
    case WM_CLOSE: // 多行输入框里按 Esc 会发给这里
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case IDC_CONNECT:
            if (HIWORD(wparam) == BN_CLICKED)
                on_connect();
            return TRUE;
        case IDC_DISCONNECT:
            if (HIWORD(wparam) == BN_CLICKED)
                on_disconnect();
            return TRUE;
        case IDC_REMEMBER:
            if (HIWORD(wparam) == BN_CLICKED)
                save(); // 取消勾选时立即删除已保存的密码
            return TRUE;
        case IDC_LEVEL:
            if (HIWORD(wparam) == CBN_SELCHANGE) {
                config.log_level = LV_ERROR + (int)SendDlgItemMessageW(hwnd, IDC_LEVEL, CB_GETCURSEL, 0, 0);
                logview_set_level(config.log_level);
            }
            return TRUE;
        }
        break;
    }
    return FALSE;
}

static void init_window(HWND hwnd)
{
    static const WCHAR *const titles[PAGES] = { L"连接", L"认证", L"网络", L"日志", L"关于" };
    static const WCHAR *const levels[] = { L"错误", L"信息", L"调试", L"跟踪" };
    const HINSTANCE instance = (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE);
    ConfigResult loaded;
    size_t i;

    window = hwnd;
    tabs = GetDlgItem(hwnd, IDC_TAB);
    statusbar = GetDlgItem(hwnd, IDC_STATUS);
    for (i = 0; i < PAGES; i++) {
        TCITEMW tab = { 0 };
        tab.mask = TCIF_TEXT;
        tab.pszText = (WCHAR *)titles[i];
        SendMessageW(tabs, TCM_INSERTITEMW, i, (LPARAM)&tab);
        pages[i] = CreateDialogParamW(instance, MAKEINTRESOURCEW(IDD_CONNECT + i), hwnd, page_proc, 0);
    }

    session_init(&session);
    loaded = config_load(&config);
    SendMessageW(item(PAGE_ACCOUNT, IDC_USERNAME), EM_SETLIMITTEXT, COUNT(config.username) - 1, 0);
    SendMessageW(item(PAGE_ACCOUNT, IDC_PASSWORD), EM_SETLIMITTEXT, COUNT(config.password) - 1, 0);
    SendMessageW(item(PAGE_NETWORK, IDC_SERVER), EM_SETLIMITTEXT, 15, 0);
    SendMessageW(item(PAGE_NETWORK, IDC_DNS), EM_SETLIMITTEXT, 15, 0);
    SendMessageW(item(PAGE_NETWORK, IDC_HOSTNAME), EM_SETLIMITTEXT, 31, 0);
    SetWindowTextW(item(PAGE_ACCOUNT, IDC_USERNAME), config.username);
    SetWindowTextW(item(PAGE_ACCOUNT, IDC_PASSWORD), config.password);
    CheckDlgButton(pages[PAGE_ACCOUNT], IDC_REMEMBER, config.remember ? BST_CHECKED : BST_UNCHECKED);
    SetWindowTextW(item(PAGE_NETWORK, IDC_SERVER), config.server);
    SetWindowTextW(item(PAGE_NETWORK, IDC_DNS), config.dns);
    SetWindowTextW(item(PAGE_NETWORK, IDC_HOSTNAME), config.hostname);
    for (i = 0; i < COUNT(levels); i++)
        SendMessageW(item(PAGE_LOG, IDC_LEVEL), CB_ADDSTRING, 0, (LPARAM)levels[i]);
    SendMessageW(item(PAGE_LOG, IDC_LEVEL), CB_SETCURSEL, config.log_level - LV_ERROR, 0);
    SetWindowTextW(item(PAGE_ABOUT, IDC_LINKS),
                   L"项目主页：https://github.com/fspro7967/scutclient-gui\r\n"
                   L"认证后端来自：https://github.com/scutclient/scutclient\r\n"
                   L"许可证：AGPL-3.0");

    logview_init(item(PAGE_LOG, IDC_LOG), config.log_level);
    logview_add(LV_INFO, L"scutclient 轻量版 %hs", VERSION_TEXT);
    if (loaded == CONFIG_BAD_PASSWORD)
        logview_add(LV_ERROR, L"保存的密码无法解密（更换过电脑或 Windows 账户），请重新输入");
    wcscpy(active_user, config.username);

    layout();
    select_page(PAGE_CONNECT);
    update_ui();
    SetTimer(hwnd, TIMER_TICK, 1000, NULL);
}

static void quit(void)
{
    if (session.want
        && MessageBoxW(window, L"关闭程序会断开校园网连接，确定要关闭吗？", APP_TITLE,
                       MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) != IDYES)
        return;
    save();
    ShowWindow(window, SW_HIDE);
    child_stop();
    child_wait(5000); // 等它发完下线报文；超时则留它自己退出
    DestroyWindow(window);
}

static INT_PTR CALLBACK main_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg) {
    case WM_INITDIALOG:
        init_window(hwnd);
        return TRUE;
    case WM_SIZE:
        if (wparam != SIZE_MINIMIZED && window)
            layout();
        return TRUE;
    case WM_GETMINMAXINFO: {
        RECT rc = { 0, 0, 360, 176 };
        MapDialogRect(hwnd, &rc);
        AdjustWindowRectEx(&rc, (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE), FALSE, 0);
        ((MINMAXINFO *)lparam)->ptMinTrackSize.x = rc.right - rc.left;
        ((MINMAXINFO *)lparam)->ptMinTrackSize.y = rc.bottom - rc.top;
        return TRUE;
    }
    case WM_COMMAND: // 在标签页的按钮上按回车，IsDialogMessage 会发到这里
        return page_proc(hwnd, msg, wparam, lparam);
    case WM_NOTIFY:
        if (((const NMHDR *)lparam)->idFrom == IDC_TAB && ((const NMHDR *)lparam)->code == TCN_SELCHANGE)
            select_page(TabCtrl_GetCurSel(tabs));
        return TRUE;
    case WM_DRAWITEM:
        if (wparam == IDC_STATUS)
            draw_status((const DRAWITEMSTRUCT *)lparam);
        return TRUE;
    case WM_TIMER:
        if (wparam == TIMER_TICK) {
            const Action action = session_tick(&session, now_secs());
            if (action == ACT_STOP)
                logview_add(LV_ERROR, L"超过 %d 秒没有心跳，正在重新连接", ALIVE_LIMIT);
            perform(action);
            update_ui();
        } else if (wparam == TIMER_PING) {
            KillTimer(hwnd, TIMER_PING); // 收到结果后再定下一次
            net_ping(hwnd, ping_tag, session.ip);
        } else if (wparam == TIMER_KILL) {
            KillTimer(hwnd, TIMER_KILL);
            child_kill();
        }
        return TRUE;
    case WM_APP_LINE:
        on_line((const char *)lparam);
        free((void *)lparam);
        return TRUE;
    case WM_APP_EXIT:
        on_exit_code((DWORD)wparam);
        return TRUE;
    case WM_APP_PING:
        on_ping((UINT)wparam, (int)lparam);
        return TRUE;
    case WM_POWERBROADCAST:
        if (wparam == PBT_APMRESUMEAUTOMATIC) {
            session_resumed(&session, now_secs());
            update_ui();
        }
        return TRUE;
    case WM_ENDSESSION:
        if (wparam) { // 注销或关机，返回后进程随时会被结束
            save();
            child_stop();
            child_wait(4000);
        }
        return TRUE;
    case WM_CLOSE:
        quit();
        return TRUE;
    case WM_DESTROY:
        PostQuitMessage(0);
        return TRUE;
    }
    return FALSE;
}

static int gui_main(HINSTANCE instance, int show)
{
    INITCOMMONCONTROLSEX controls = { sizeof controls, ICC_STANDARD_CLASSES | ICC_TAB_CLASSES | ICC_BAR_CLASSES };
    WNDCLASSEXW wc = { sizeof wc };
    HWND hwnd;
    MSG msg;

    CreateMutexW(NULL, FALSE, L"scutclient-lite"); // 随进程结束释放
    if (GetLastError() == ERROR_ALREADY_EXISTS && (hwnd = FindWindowW(L"" WINDOW_CLASS, NULL)) != NULL) {
        if (IsIconic(hwnd))
            ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
        return 0;
    }

    InitCommonControlsEx(&controls);
    wc.lpfnWndProc = DefDlgProcW;
    wc.cbWndExtra = DLGWINDOWEXTRA;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"" WINDOW_CLASS;
    RegisterClassExW(&wc);

    hwnd = CreateDialogParamW(instance, MAKEINTRESOURCEW(IDD_MAIN), NULL, main_proc, 0);
    if (!hwnd)
        return 1;
    ShowWindow(hwnd, show);
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    SecureZeroMemory(&params, sizeof params);
    SecureZeroMemory(&config, sizeof config);
    return 0;
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command, int show)
{
    (void)previous;
    if (strcmp(command, "--backend") == 0)
        return backend_main();
    return gui_main(instance, show);
}
