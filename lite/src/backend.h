// SPDX-License-Identifier: AGPL-3.0-or-later
// 界面与后端进程之间的约定。后端是同一个程序以 --backend 启动的子进程：
//   stdin  先收到一个 BackendParams，之后保持打开；关闭即表示要求下线（界面崩溃时同样会关闭）
//   stdout 日志，格式见 src/tracelog.c
#ifndef LITE_BACKEND_H
#define LITE_BACKEND_H

#define BACKEND_MAGIC "SCUTLT1"

// 字符串均以 0 结尾，GBK 编码（与命令行版在中文 Windows 上收到的参数一致）
typedef struct {
    char magic[8];
    char username[33];  // Dr.com 报文里最多 32 字节
    char password[112]; // FillMD5Area 的缓冲区限制，最多 111 字节
    char hostname[32];
    char iface[128];
    char server[16];
    char dns[16];
} BackendParams;

enum { BACKEND_BAD_PARAMS = 2 };

// 认证一次并保持在线，直到断线或收到下线要求。是否重试由界面决定
int backend_main(void);

#endif
