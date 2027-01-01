// SPDX-License-Identifier: AGPL-3.0-or-later
// 后端进程入口。与 src/main.c 的区别：参数从 stdin 读取（密码不出现在命令行和环境变量里），
// 只认证一次，不自行重试，不写日志文件。
#include "backend.h"

#include "../../src/auth.h"
#include "../../src/info.h"
#include "../../src/tracelog.h"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#endif

static BackendParams params;

static void on_stop(int sig)
{
    (void)sig;
    LogWrite(ALL, INF, "Exiting...");
    auth_8021x_Logoff();
    exit(0);
}

#ifndef _WIN32
// 只用于在 Linux 上测试：src/platform_linux.c 以信号而不是 stdin 通知退出
static void *watch_stdin(void *arg)
{
    char buf[64];
    (void)arg;
    while (read(0, buf, sizeof buf) > 0)
        ;
    kill(getpid(), SIGTERM);
    return NULL;
}
#endif

static int read_params(void)
{
    size_t got = 0;
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    // 不用 fread：它可能多读，而且会一直等到缓冲区填满
    while (got < sizeof params) {
        int n = (int)read(0, (char *)&params + got, (unsigned)(sizeof params - got));
        if (n <= 0)
            return -1;
        got += (size_t)n;
    }
    if (memcmp(params.magic, BACKEND_MAGIC, sizeof params.magic) != 0)
        return -1;
#define TERMINATE(field) params.field[sizeof params.field - 1] = 0
    TERMINATE(username);
    TERMINATE(password);
    TERMINATE(hostname);
    TERMINATE(iface);
    TERMINATE(server);
    TERMINATE(dns);
#undef TERMINATE
    return params.username[0] && params.password[0] && params.iface[0] ? 0 : -1;
}

int backend_main(void)
{
    plat_init();
    log_to_file = 0;
    cloglev = TRACE; // 全部输出，由界面按所选级别筛选

    if (read_params() != 0) {
        LogWrite(INIT, ERROR, "Invalid parameters.");
        return BACKEND_BAD_PARAMS;
    }
    UserName = params.username;
    Password = params.password;
    snprintf(DeviceName, sizeof DeviceName, "%s", params.iface);
    snprintf(HostName, sizeof HostName, "%s", params.hostname);
    if (!inet_aton(params.server, &udpserver_ipaddr) || !inet_aton(params.dns, &dns_ipaddr)) {
        LogWrite(INIT, ERROR, "Invalid server or DNS address.");
        return BACKEND_BAD_PARAMS;
    }

#ifdef _WIN32
    _putenv_s("SCUTCLIENT_STDIN_STOP", "1"); // 让 plat_install_stop 监视 stdin
    plat_install_stop(on_stop);
#else
    pthread_t thread;
    plat_install_stop(on_stop);
    pthread_create(&thread, NULL, watch_stdin, NULL);
#endif

    Authentication(1);
    LogWrite(ALL, INF, "Exit.");
    return 1;
}
