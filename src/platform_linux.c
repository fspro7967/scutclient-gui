/* File: platform_linux.c
 * ------------
 * platform.h 的 Linux 实现
 */
#include "platform.h"
#include "tracelog.h"

#include <errno.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/select.h>

static int eapol_sock = -1; /* 8021x的socket描述符 */
static int udp_sock = -1;   /* udp的socket描述符 */
static struct sockaddr_ll eapol_addr;

const char *plat_error(void) {
	return strerror(errno);
}

void plat_init(void) {
	/* 读端（GUI）消失后写 stdout 只返回 EPIPE，不能让 SIGPIPE 杀掉进程而错过 Logoff */
	signal(SIGPIPE, SIG_IGN);
}

void plat_install_stop(void (*on_stop)(int)) {
	struct sigaction sa;
	const char *ppid_str;

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_stop;
	sa.sa_flags = SA_RESETHAND;
	sigfillset(&sa.sa_mask);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);

	/* 由 GUI 启动时：父进程退出则收到 SIGTERM 正常下线。
	 * 带文件 capability 的程序 exec 后内核会清除父进程设置的 PDEATHSIG，所以必须在这里自己设置。 */
	ppid_str = getenv("SCUTCLIENT_PARENT_PID");
	if (ppid_str && ppid_str[0]) {
		pid_t expected = (pid_t) atoi(ppid_str);
		prctl(PR_SET_PDEATHSIG, SIGTERM);
		if (getppid() != expected)
			on_stop(SIGTERM);
	}
}

static void init_ifreq(struct ifreq *ifr, const char *ifname) {
	memset(ifr, 0, sizeof(*ifr));
	strncpy(ifr->ifr_name, ifname, IFNAMSIZ - 1);
}

static int check_if_up(int sock, const char *ifname) {
	struct ifreq ifr;
	init_ifreq(&ifr, ifname);
	if (ioctl(sock, SIOCGIFFLAGS, &ifr) < 0) {
		LogWrite(INIT, ERROR, "ioctl get if_flag error: %s", strerror(errno));
		return -1;
	}
	if (ifr.ifr_flags & IFF_RUNNING) {
		LogWrite(INIT, INF, "%s link up.", ifname);
		return 0;
	}
	LogWrite(INIT, ERROR, "%s link down. Please check it.", ifname);
	return -1;
}

static int get_if_index(int sock, const char *ifname) {
	struct ifreq ifr;
	init_ifreq(&ifr, ifname);
	if (ioctl(sock, SIOCGIFINDEX, &ifr) < 0) {
		LogWrite(INIT, ERROR, "Get interface index error: %s", strerror(errno));
		return -1;
	}
	return ifr.ifr_ifindex;
}

static int get_if_mac(int sock, const char *ifname, uint8_t mac[6]) {
	struct ifreq ifr;
	init_ifreq(&ifr, ifname);
	ifr.ifr_hwaddr.sa_family = ARPHRD_ETHER;
	if (ioctl(sock, SIOCGIFHWADDR, &ifr) < 0) {
		LogWrite(INIT, ERROR, "Unable to get MAC address of %s: %s", ifname, strerror(errno));
		return -1;
	}
	memcpy(mac, ifr.ifr_hwaddr.sa_data, 6);
	return 0;
}

int plat_if_ipv4(const char *ifname, struct in_addr *out) {
	struct ifreq ifr;
	init_ifreq(&ifr, ifname);
	ifr.ifr_addr.sa_family = AF_INET;
	if (ioctl(eapol_sock, SIOCGIFADDR, &ifr) < 0)
		return -1;
	*out = ((struct sockaddr_in *) &ifr.ifr_addr)->sin_addr;
	return 0;
}

int plat_eapol_open(const char *ifname, uint8_t mac[6]) {
	int optv = 1;
	int ret = 0;

	/* 只接受EAP的包 */
	eapol_sock = socket(PF_PACKET, SOCK_RAW, htons(ETH_P_PAE));
	if (eapol_sock < 0) {
		LogWrite(DOT1X, ERROR, "Unable to create raw socket: %s", strerror(errno));
		return -1;
	}
	if ((ret = setsockopt(eapol_sock, SOL_SOCKET, SO_REUSEADDR, &optv, sizeof(optv))) < 0) {
		LogWrite(DOT1X, ERROR, "setsockopt failed: %s", strerror(errno));
		goto ERR;
	}
	if ((ret = check_if_up(eapol_sock, ifname)) < 0)
		goto ERR;
	if ((ret = get_if_mac(eapol_sock, ifname, mac)) < 0)
		goto ERR;
	if ((ret = get_if_index(eapol_sock, ifname)) < 0)
		goto ERR;

	memset(&eapol_addr, 0, sizeof(eapol_addr));
	eapol_addr.sll_ifindex = ret;
	eapol_addr.sll_family = PF_PACKET;
	eapol_addr.sll_protocol = htons(ETH_P_PAE);
	eapol_addr.sll_pkttype = PACKET_HOST;
	return 0;

ERR:
	plat_eapol_close();
	return ret;
}

int plat_eapol_send(const uint8_t *frame, int len) {
	return sendto(eapol_sock, frame, len, 0, (struct sockaddr *) &eapol_addr, sizeof(eapol_addr));
}

int plat_eapol_recv(uint8_t *buf, int cap) {
	return recv(eapol_sock, buf, cap, 0);
}

void plat_eapol_close(void) {
	if (eapol_sock >= 0)
		close(eapol_sock);
	eapol_sock = -1;
}

int plat_udp_open(const char *ifname, const struct sockaddr_in *local) {
	int on = 1;

	udp_sock = socket(AF_INET, SOCK_DGRAM, 0);
	if (udp_sock < 0) {
		LogWrite(DRCOM, ERROR, "Create UDP socket failed: %s", strerror(errno));
		return -1;
	}
	if (setsockopt(udp_sock, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on)) < 0)
		LogWrite(DRCOM, ERROR, "UDP setsockopt failed: %s", strerror(errno));
	else if (setsockopt(udp_sock, SOL_SOCKET, SO_BINDTODEVICE, ifname, strlen(ifname)) < 0)
		LogWrite(DRCOM, ERROR, "Bind UDP socket to device failed: %s", strerror(errno));
	else if (bind(udp_sock, (const struct sockaddr *) local, sizeof(*local)) < 0)
		LogWrite(DRCOM, ERROR, "Bind UDP socket to IP failed: %s", strerror(errno));
	else
		return 0;
	plat_udp_close();
	return -1;
}

int plat_udp_send(const uint8_t *buf, int len, const struct sockaddr_in *to) {
	return sendto(udp_sock, buf, len, 0, (const struct sockaddr *) to, sizeof(*to));
}

int plat_udp_recv(uint8_t *buf, int cap, struct sockaddr_in *from) {
	socklen_t addrlen = sizeof(*from);
	return recvfrom(udp_sock, buf, cap, 0, (struct sockaddr *) from, &addrlen);
}

void plat_udp_close(void) {
	if (udp_sock >= 0)
		close(udp_sock);
	udp_sock = -1;
}

int plat_wait(int want, int timeout_ms) {
	struct timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
	int maxfd = -1, ret;
	fd_set fdR;

	if (((want & PLAT_EAPOL) && eapol_sock < 0) || ((want & PLAT_UDP) && udp_sock < 0)) {
		errno = EBADF;
		return -1;
	}
	FD_ZERO(&fdR);
	if (want & PLAT_EAPOL) {
		FD_SET(eapol_sock, &fdR);
		maxfd = eapol_sock;
	}
	if (want & PLAT_UDP) {
		FD_SET(udp_sock, &fdR);
		if (udp_sock > maxfd)
			maxfd = udp_sock;
	}
	ret = select(maxfd + 1, &fdR, NULL, NULL, &tv);
	if (ret <= 0)
		return ret;
	ret = 0;
	if ((want & PLAT_EAPOL) && FD_ISSET(eapol_sock, &fdR))
		ret |= PLAT_EAPOL;
	if ((want & PLAT_UDP) && FD_ISSET(udp_sock, &fdR))
		ret |= PLAT_UDP;
	return ret;
}

void plat_sleep(unsigned int secs) {
	sleep(secs);
}

void plat_run_hook(const char *cmd) {
	if (system(cmd) == -1)
		LogWrite(ALL, ERROR, "Unable to run hook: %s", strerror(errno));
}

const char *plat_log_path(void) {
	return "/tmp/scutclient.log";
}

int plat_rename_replace(const char *from, const char *to) {
	return rename(from, to) != 0 && errno != ENOENT ? -1 : 0;
}
