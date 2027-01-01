// SPDX-License-Identifier: AGPL-3.0-or-later
// 设置保存在 %APPDATA%\scutclient\scutclient-lite.ini。
// 密码用 DPAPI 加密，只有同一台电脑上的同一个 Windows 账户能解开。
#include "app.h"

#include <shlobj.h>
#include <wincrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#define SECTION L"scutclient"

static const WCHAR *config_path(void)
{
    static WCHAR path[MAX_PATH + 64];
    if (!path[0]) {
        WCHAR dir[MAX_PATH];
        HANDLE file;
        if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA | CSIDL_FLAG_CREATE, NULL, SHGFP_TYPE_CURRENT, dir)))
            return NULL;
        swprintf(path, COUNT(path), L"%ls\\scutclient", dir);
        CreateDirectoryW(path, NULL);
        wcscat(path, L"\\scutclient-lite.ini");
        // 写入 UTF-16 的 BOM，否则系统按 ANSI 保存，存不下当前代码页以外的字符
        file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE) {
            const WCHAR bom = 0xFEFF;
            DWORD n;
            WriteFile(file, &bom, sizeof bom, &n, NULL);
            CloseHandle(file);
        }
    }
    return path;
}

static int put(const WCHAR *key, const WCHAR *value) // value 为 NULL 时删除
{
    const WCHAR *path = config_path();
    return path && WritePrivateProfileStringW(SECTION, key, value, path);
}

static void get(const WCHAR *key, const WCHAR *fallback, WCHAR *out, DWORD cap)
{
    const WCHAR *path = config_path();
    if (path)
        GetPrivateProfileStringW(SECTION, key, fallback, out, cap, path);
    else
        lstrcpynW(out, fallback, (int)cap);
}

// 十六进制文本，失败返回 NULL
static WCHAR *encrypt(const WCHAR *password)
{
    DATA_BLOB in = { (DWORD)(wcslen(password) * sizeof *password), (BYTE *)password }, out;
    WCHAR *hex;
    DWORD i;
    if (!CryptProtectData(&in, L"scutclient", NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return NULL;
    hex = malloc((out.cbData * 2 + 1) * sizeof *hex);
    for (i = 0; hex && i < out.cbData; i++)
        swprintf(hex + i * 2, 3, L"%02x", out.pbData[i]);
    LocalFree(out.pbData);
    return hex;
}

static int hex_digit(WCHAR c)
{
    return c >= L'0' && c <= L'9' ? c - L'0' : c >= L'a' && c <= L'f' ? c - L'a' + 10 : -1;
}

static int decrypt(const WCHAR *hex, WCHAR *password, size_t cap)
{
    const size_t n = wcslen(hex) / 2;
    BYTE *raw = malloc(n + 1);
    DATA_BLOB in, out;
    size_t i;
    int ok = 0;

    if (!raw)
        return 0;
    for (i = 0; i < n; i++) {
        const int hi = hex_digit(hex[i * 2]), lo = hex_digit(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0)
            break;
        raw[i] = (BYTE)(hi << 4 | lo);
    }
    in.cbData = (DWORD)n;
    in.pbData = raw;
    if (i == n && CryptUnprotectData(&in, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        if (out.cbData / sizeof *password < cap) {
            memcpy(password, out.pbData, out.cbData);
            password[out.cbData / sizeof *password] = 0;
            ok = 1;
        }
        SecureZeroMemory(out.pbData, out.cbData);
        LocalFree(out.pbData);
    }
    free(raw);
    return ok;
}

ConfigResult config_load(Config *c)
{
    WCHAR computer[MAX_COMPUTERNAME_LENGTH + 1] = L"", hex[4096], iface[64];
    DWORD n = COUNT(computer);
    const WCHAR *path = config_path();

    memset(c, 0, sizeof *c);
    if (!GetComputerNameW(computer, &n))
        wcscpy(computer, L"localhost");
    get(L"Username", L"", c->username, COUNT(c->username));
    get(L"Server", L"202.38.210.131", c->server, COUNT(c->server));
    get(L"DNS", L"222.201.130.30", c->dns, COUNT(c->dns));
    get(L"Hostname", computer, c->hostname, COUNT(c->hostname));
    get(L"Interface", L"", iface, COUNT(iface));
    WideCharToMultiByte(CP_ACP, 0, iface, -1, c->iface, sizeof c->iface, NULL, NULL);
    c->iface[sizeof c->iface - 1] = 0;
    c->remember = path ? GetPrivateProfileIntW(SECTION, L"RememberPassword", 1, path) != 0 : 1;
    c->log_level = path ? GetPrivateProfileIntW(SECTION, L"LogLevel", LV_INFO, path) : LV_INFO;
    if (c->log_level < LV_ERROR || c->log_level > LV_TRACE)
        c->log_level = LV_INFO;

    get(L"Password", L"", hex, COUNT(hex));
    if (!c->remember || !hex[0])
        return CONFIG_OK;
    return decrypt(hex, c->password, COUNT(c->password)) ? CONFIG_OK : CONFIG_BAD_PASSWORD;
}

int config_save(const Config *c)
{
    WCHAR number[16];
    int ok = put(L"Username", c->username);
    ok &= put(L"Server", c->server);
    ok &= put(L"DNS", c->dns);
    ok &= put(L"Hostname", c->hostname);
    ok &= put(L"RememberPassword", c->remember ? L"1" : L"0");
    swprintf(number, COUNT(number), L"%d", c->log_level);
    ok &= put(L"LogLevel", number);
    if (c->remember && c->password[0]) {
        WCHAR *hex = encrypt(c->password);
        ok &= hex && put(L"Password", hex);
        free(hex);
    } else {
        ok &= put(L"Password", NULL);
    }
    return ok;
}

int config_save_iface(const char *iface)
{
    WCHAR text[64];
    return MultiByteToWideChar(CP_ACP, 0, iface, -1, text, COUNT(text)) > 0 && put(L"Interface", text);
}
