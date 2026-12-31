/* File: platform.h
 * ------------
 * 与操作系统有关的部分：802.1X/UDP 收发、网卡查询、等待、下线信号。
 * 实现见 platform_linux.c 与 platform_win32.c，其余源文件不直接调用系统接口。
 */
#ifndef PLATFORM_H_
#define PLATFORM_H_

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOGDI
#define NOGDI /* wingdi.h 的 ERROR 宏会与 tracelog.h 的日志级别冲突 */
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include "win_getopt.h"
#define ETH_FRAME_LEN 1514
#define htole32(x) (x) /* Windows 只运行在小端机器上 */
#define plat_unsetenv(name) _putenv_s((name), "")
#define inet_aton(s, addr) (InetPtonA(AF_INET, (s), (addr)) == 1)
#else
#include <arpa/inet.h>
#include <endian.h>
#include <getopt.h>
#include <netinet/if_ether.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#define plat_unsetenv(name) unsetenv(name)
#endif
#include <stdint.h>

/* 网卡标识的最大长度（含结尾 0）。Linux 为网卡名，Windows 为适配器 GUID */
#define IFNAME_MAX 128

#define PLAT_EAPOL 1
#define PLAT_UDP   2

/* 进程启动时调用一次，须在读写日志和使用网络之前 */
void plat_init(void);
/* 设置收到结束请求时执行的下线函数（该函数不返回）。
 * 结束请求：Linux 为 SIGTERM/SIGINT 或父进程退出；Windows 为 stdin 关闭或 Ctrl+C */
void plat_install_stop(void (*on_stop)(int));

/* 最近一次失败的原因 */
const char *plat_error(void);

/* 802.1X 收发。open 会检查网卡状态并取得 MAC，失败时已写日志，返回负数 */
int plat_eapol_open(const char *ifname, uint8_t mac[6]);
int plat_eapol_send(const uint8_t *frame, int len); /* 返回发送的字节数，-1 失败 */
int plat_eapol_recv(uint8_t *buf, int cap);         /* 返回收到的字节数，<=0 表示没有 */
void plat_eapol_close(void);

/* 网卡的 IPv4 地址，失败返回 -1 */
int plat_if_ipv4(const char *ifname, struct in_addr *out);

/* Dr.com UDP 收发，绑定到指定网卡。open 失败时已写日志，返回负数 */
int plat_udp_open(const char *ifname, const struct sockaddr_in *local);
int plat_udp_send(const uint8_t *buf, int len, const struct sockaddr_in *to);
int plat_udp_recv(uint8_t *buf, int cap, struct sockaddr_in *from);
void plat_udp_close(void);

/* 等待 want（PLAT_EAPOL | PLAT_UDP）中任一可读，返回可读的集合；0 超时，-1 出错 */
int plat_wait(int want, int timeout_ms);
/* 以下两个函数执行期间也能响应结束请求 */
void plat_sleep(unsigned int secs);
void plat_run_hook(const char *cmd);

/* 日志文件路径；重命名并覆盖已有文件，返回 0 成功 */
const char *plat_log_path(void);
int plat_rename_replace(const char *from, const char *to);

#endif /* PLATFORM_H_ */
