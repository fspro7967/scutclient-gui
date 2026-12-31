/* File: platform_win32.c
 * ------------
 * platform.h 的 Windows 实现
 *
 * 802.1X 报文通过系统自带的 Ndisuio 驱动收发（Windows 的有线认证服务 dot3svc 也用它），
 * 需要管理员权限。驱动只收发 0x888e 报文，要求源 MAC 是网卡自己的，每块网卡同时只能有一个使用者。
 * 微软没有为第三方提供文档；控制码与结构同 WDK 示例 ndisprot 的 nuiouser.h。
 */
#include "platform.h"
#include "tracelog.h"

#include <windows.h>
#include <iphlpapi.h>
#include <mstcpip.h>
#include <winsvc.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

#define IOCTL_NDISUIO_OPEN_DEVICE   0x12C800
#define IOCTL_NDISUIO_QUERY_BINDING 0x12C80C
#define IOCTL_NDISUIO_BIND_WAIT     0x12C810

typedef struct {
	ULONG BindingIndex;
	ULONG DeviceNameOffset;
	ULONG DeviceNameLength; /* 字节数，含结尾 0 */
	ULONG DeviceDescrOffset;
	ULONG DeviceDescrLength;
} NDISUIO_QUERY_BINDING;

typedef struct {
	char guid[64];
	uint8_t mac[6];
	int has_mac;
	int up;
	DWORD index;
	struct in_addr ip;
	int has_ip;
} ADAPTER;

static HANDLE eapol = INVALID_HANDLE_VALUE;
static uint8_t own_mac[6];
static OVERLAPPED read_ov;       /* 始终保持一个未完成的读取 */
static int read_pending = 0;
static uint8_t read_buf[2048];
static uint8_t frame[2048];      /* 已收到、尚未被取走的报文 */
static int frame_len = 0;

static SOCKET udp_sock = INVALID_SOCKET;
static WSAEVENT udp_event = WSA_INVALID_EVENT;

static HANDLE stop_event = NULL;
static void (*stop_handler)(int) = NULL;
static int dot3svc_stopped = 0;  /* 是否由本程序停止，退出时要恢复 */

static char error_text[128] = "";

/* ---------------------------------------------------------------- 错误文本
 * GUI 按固定的英文识别错误类型，这几条须与 Linux 的 strerror 一致 */
static void set_error(DWORD err) {
	const char *text = NULL;
	switch (err) {
	case ERROR_ACCESS_DENIED:
	case WSAEACCES:        text = "Operation not permitted"; break;
	case ERROR_BUSY:       text = "Device or resource busy"; break;
	case ERROR_INVALID_HANDLE:
	case WSAENOTSOCK:      text = "Bad file descriptor"; break;
	case WSAEADDRINUSE:    text = "Address already in use"; break;
	case WSAEADDRNOTAVAIL: text = "Cannot assign requested address"; break;
	case WSAENETUNREACH:
	case WSAEHOSTUNREACH:  text = "Network is unreachable"; break;
	}
	if (text)
		snprintf(error_text, sizeof(error_text), "%s", text);
	else
		snprintf(error_text, sizeof(error_text), "Windows error %lu", (unsigned long) err);
}

const char *plat_error(void) {
	return error_text;
}

/* ---------------------------------------------------------------- 结束请求 */

/* 收到结束请求时执行下线函数，它发送 Logoff 后直接结束进程。
 * 下线过程还会调用 plat_wait，所以只触发一次 */
static void check_stop(void) {
	void (*handler)(int) = stop_handler;
	if (handler && WaitForSingleObject(stop_event, 0) == WAIT_OBJECT_0) {
		stop_handler = NULL;
		handler(0);
	}
}

/* GUI 断开连接或意外退出时管道会关闭，读取随之返回 */
static DWORD WINAPI watch_stdin(LPVOID arg) {
	HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
	char buf[64];
	DWORD n;
	(void) arg;
	while (ReadFile(in, buf, sizeof(buf), &n, NULL) && n > 0)
		;
	SetEvent(stop_event);
	return 0;
}

static BOOL WINAPI on_console_event(DWORD type) {
	SetEvent(stop_event);
	/* 关闭窗口、注销或关机时，本函数一返回系统就会结束进程，给下线留出时间 */
	if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT)
		Sleep(4500);
	return TRUE;
}

void plat_init(void) {
	WSADATA wsa;
	/* 避免把 \n 写成 \r\n */
	_setmode(_fileno(stdout), _O_BINARY);
	WSAStartup(MAKEWORD(2, 2), &wsa);
	stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
	read_ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
	udp_event = WSACreateEvent();
}

void plat_install_stop(void (*on_stop)(int)) {
	const char *env = getenv("SCUTCLIENT_STDIN_STOP");
	stop_handler = on_stop;
	SetConsoleCtrlHandler(on_console_event, TRUE);
	/* 仅由 GUI 启动时监视 stdin，命令行使用不受影响 */
	if (env && env[0]) {
		HANDLE t = CreateThread(NULL, 0, watch_stdin, NULL, 0, NULL);
		if (t)
			CloseHandle(t);
	}
}

/* ---------------------------------------------------------------- 网卡 */

static int same_guid(const char *a, const char *b) {
	/* 允许省略花括号 */
	size_t la, lb;
	if (*a == '{') a++;
	if (*b == '{') b++;
	la = strcspn(a, "}");
	lb = strcspn(b, "}");
	return la == lb && la > 0 && _strnicmp(a, b, la) == 0;
}

/* 按 GUID 或显示名称（如“以太网”）查找网卡，找不到返回 -1 */
static int find_adapter(const char *ifname, ADAPTER *out) {
	ULONG len = 32 * 1024, rc;
	IP_ADAPTER_ADDRESSES *list = NULL, *a;
	int tries = 0, found = -1;

	memset(out, 0, sizeof(*out));
	do {
		free(list);
		list = malloc(len);
		if (!list)
			return -1;
		rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST
				| GAA_FLAG_SKIP_DNS_SERVER, NULL, list, &len);
	} while (rc == ERROR_BUFFER_OVERFLOW && ++tries < 4);

	for (a = rc == NO_ERROR ? list : NULL; a; a = a->Next) {
		IP_ADAPTER_UNICAST_ADDRESS *u;
		char label[256] = "";
		WideCharToMultiByte(CP_ACP, 0, a->FriendlyName, -1, label, sizeof(label) - 1, NULL, NULL);
		if (!same_guid(ifname, a->AdapterName) && strcmp(ifname, label) != 0)
			continue;
		snprintf(out->guid, sizeof(out->guid), "%s", a->AdapterName);
		out->up = a->OperStatus == IfOperStatusUp;
		out->index = a->IfIndex;
		if (a->PhysicalAddressLength == 6) {
			memcpy(out->mac, a->PhysicalAddress, 6);
			out->has_mac = 1;
		}
		for (u = a->FirstUnicastAddress; u && !out->has_ip; u = u->Next) {
			const struct sockaddr_in *sin = (const struct sockaddr_in *) u->Address.lpSockaddr;
			const uint8_t *b = (const uint8_t *) &sin->sin_addr;
			/* 169.254.x.x 说明没有拿到有效地址，不能写进认证报文 */
			if (sin->sin_family != AF_INET || (b[0] == 169 && b[1] == 254)
					|| u->DadState != IpDadStatePreferred)
				continue;
			out->ip = sin->sin_addr;
			out->has_ip = 1;
		}
		found = 0;
		break;
	}
	free(list);
	return found;
}

int plat_if_ipv4(const char *ifname, struct in_addr *out) {
	ADAPTER a;
	if (find_adapter(ifname, &a) != 0) {
		snprintf(error_text, sizeof(error_text), "No such device");
		return -1;
	}
	if (!a.has_ip) {
		snprintf(error_text, sizeof(error_text), "No usable IPv4 address");
		return -1;
	}
	*out = a.ip;
	return 0;
}

/* ---------------------------------------------------------------- 系统服务 */

static int wait_service(SC_HANDLE svc, DWORD state, int ms) {
	SERVICE_STATUS st;
	for (; ms >= 0; ms -= 100) {
		if (!QueryServiceStatus(svc, &st))
			return -1;
		if (st.dwCurrentState == state)
			return 0;
		Sleep(100);
	}
	return -1;
}

/* 启动或停止服务，最多等待 wait_ms 直到完成；0 表示不等待 */
static int control_service(const WCHAR *name, int start, int wait_ms) {
	SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
	SC_HANDLE svc = scm ? OpenServiceW(scm, name,
			SERVICE_QUERY_STATUS | (start ? SERVICE_START : SERVICE_STOP)) : NULL;
	SERVICE_STATUS st;
	int ret = -1;
	if (svc && (start ? StartServiceW(svc, 0, NULL) : ControlService(svc, SERVICE_CONTROL_STOP, &st)))
		ret = wait_ms ? wait_service(svc, start ? SERVICE_RUNNING : SERVICE_STOPPED, wait_ms) : 0;
	if (svc)
		CloseServiceHandle(svc);
	if (scm)
		CloseServiceHandle(scm);
	return ret;
}

static void restore_dot3svc(void) {
	plat_eapol_close(); /* 先让出网卡 */
	if (dot3svc_stopped)
		control_service(L"dot3svc", 1, 0); /* 不等待：GUI 超过 4 秒会强制结束本进程 */
	dot3svc_stopped = 0;
}

static int stop_dot3svc(void) {
	if (control_service(L"dot3svc", 0, 5000) != 0)
		return -1;
	if (!dot3svc_stopped)
		atexit(restore_dot3svc);
	dot3svc_stopped = 1;
	return 0;
}

/* ---------------------------------------------------------------- 802.1X */

static DWORD device_ioctl(DWORD code, void *in, DWORD in_len, void *out, DWORD out_len, DWORD *got) {
	OVERLAPPED ov;
	DWORD n = 0, err = 0;
	memset(&ov, 0, sizeof(ov));
	ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!DeviceIoControl(eapol, code, in, in_len, out, out_len, NULL, &ov)
			&& GetLastError() != ERROR_IO_PENDING)
		err = GetLastError();
	else if (!GetOverlappedResult(eapol, &ov, &n, TRUE))
		err = GetLastError();
	CloseHandle(ov.hEvent);
	if (got)
		*got = n;
	return err;
}

/* 在驱动的绑定列表里按 GUID 找到设备名。返回字节数（不含结尾 0），0 表示没有绑定 */
static DWORD find_binding(const char *guid, WCHAR name[128]) {
	WCHAR wguid[64];
	ULONG i;
	MultiByteToWideChar(CP_ACP, 0, guid, -1, wguid, 64);
	for (i = 0; i < 256; i++) {
		union { NDISUIO_QUERY_BINDING q; uint8_t raw[2048]; } b;
		DWORD got = 0, bytes;
		const WCHAR *brace;
		memset(&b, 0, sizeof(b));
		b.q.BindingIndex = i;
		if (device_ioctl(IOCTL_NDISUIO_QUERY_BINDING, &b, sizeof(b.q), &b, sizeof(b), &got) != 0)
			return 0;
		bytes = b.q.DeviceNameLength;
		if (got < sizeof(b.q) || bytes < 2 || bytes > 127 * sizeof(WCHAR)
				|| b.q.DeviceNameOffset > sizeof(b) || bytes > sizeof(b) - b.q.DeviceNameOffset)
			continue;
		memset(name, 0, 128 * sizeof(WCHAR));
		memcpy(name, b.raw + b.q.DeviceNameOffset, bytes);
		brace = wcschr(name, L'{');
		if (brace && _wcsnicmp(brace, wguid, wcslen(wguid)) == 0)
			return (DWORD) (wcslen(name) * sizeof(WCHAR));
	}
	return 0;
}

static HANDLE open_ndisuio(void) {
	return CreateFileW(L"\\\\.\\Ndisuio", GENERIC_READ | GENERIC_WRITE,
			FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
}

int plat_eapol_open(const char *ifname, uint8_t mac[6]) {
	ADAPTER a;
	WCHAR name[128];
	DWORD bytes, err;
	int i;

	plat_eapol_close();
	eapol = open_ndisuio();
	if (eapol == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND
			&& control_service(L"Ndisuio", 1, 5000) == 0)
		eapol = open_ndisuio();
	if (eapol == INVALID_HANDLE_VALUE) {
		set_error(GetLastError());
		LogWrite(DOT1X, ERROR, "Unable to create raw socket: %s", plat_error());
		return -1;
	}

	if (find_adapter(ifname, &a) != 0) {
		LogWrite(INIT, ERROR, "Get interface index error: No such device");
		goto ERR;
	}
	if (!a.up) {
		LogWrite(INIT, ERROR, "%s link down. Please check it.", ifname);
		goto ERR;
	}
	LogWrite(INIT, INF, "%s link up.", ifname);
	if (!a.has_mac) {
		LogWrite(INIT, ERROR, "Unable to get MAC address of %s: Not an Ethernet adapter", ifname);
		goto ERR;
	}

	device_ioctl(IOCTL_NDISUIO_BIND_WAIT, NULL, 0, NULL, 0, NULL);
	/* 驱动刚启动（没有无线网卡的电脑上它默认不运行）或网线刚插好时，稍后才会绑定到网卡 */
	bytes = find_binding(a.guid, name);
	for (i = 0; i < 25 && bytes == 0; i++) {
		Sleep(200);
		bytes = find_binding(a.guid, name);
	}
	if (bytes == 0) {
		LogWrite(DOT1X, ERROR, "Ndisuio is not bound to %s.", ifname);
		goto ERR;
	}
	err = device_ioctl(IOCTL_NDISUIO_OPEN_DEVICE, name, bytes, NULL, 0, NULL);
	if (err == ERROR_BUSY) {
		LogWrite(DOT1X, INF, "Adapter is in use. Stopping Wired AutoConfig (dot3svc) until exit.");
		stop_dot3svc();
		for (i = 0; i < 10 && err == ERROR_BUSY; i++) { /* 服务停止后稍晚才释放网卡 */
			err = device_ioctl(IOCTL_NDISUIO_OPEN_DEVICE, name, bytes, NULL, 0, NULL);
			if (err == ERROR_BUSY)
				Sleep(200);
		}
	}
	if (err) {
		set_error(err);
		LogWrite(DOT1X, ERROR, "Unable to open adapter: %s", plat_error());
		goto ERR;
	}
	memcpy(own_mac, a.mac, 6);
	memcpy(mac, a.mac, 6);
	return 0;

ERR:
	plat_eapol_close();
	return -1;
}

int plat_eapol_send(const uint8_t *data, int len) {
	OVERLAPPED ov;
	DWORD n = 0, err = 0;

	if (eapol == INVALID_HANDLE_VALUE) {
		set_error(ERROR_INVALID_HANDLE);
		return -1;
	}
	memset(&ov, 0, sizeof(ov));
	ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!WriteFile(eapol, data, (DWORD) len, NULL, &ov) && GetLastError() != ERROR_IO_PENDING) {
		err = GetLastError();
	} else {
		/* 网卡被禁用等情况下写入可能一直不完成 */
		if (WaitForSingleObject(ov.hEvent, 1000) != WAIT_OBJECT_0)
			CancelIoEx(eapol, &ov);
		if (!GetOverlappedResult(eapol, &ov, &n, TRUE))
			err = GetLastError();
	}
	CloseHandle(ov.hEvent);
	if (err) {
		set_error(err);
		return -1;
	}
	return (int) n;
}

/* 读取只在网卡被禁用、拔出或重置（如睡眠唤醒）时失败。GUI 按这条文本识别并自动重连 */
static int adapter_gone(void) {
	snprintf(error_text, sizeof(error_text), "No such device");
	read_pending = 0;
	return -1;
}

/* 取回已完成的读取并立即发起下一个。返回 1 有报文可取，0 没有，-1 出错。
 * 不是发给本机的报文在这里丢弃，否则会提前结束等待 */
static int poll_eapol(void) {
	while (frame_len == 0) {
		DWORD n = 0;
		if (!read_pending) {
			if (!ReadFile(eapol, read_buf, sizeof(read_buf), NULL, &read_ov)
					&& GetLastError() != ERROR_IO_PENDING)
				return adapter_gone();
			read_pending = 1;
		}
		if (!GetOverlappedResult(eapol, &read_ov, &n, FALSE)) {
			if (GetLastError() == ERROR_IO_INCOMPLETE)
				return 0;
			return adapter_gone();
		}
		read_pending = 0;
		if (n >= 14 && memcmp(read_buf, own_mac, 6) == 0) {
			memcpy(frame, read_buf, n);
			frame_len = (int) n;
		}
	}
	return 1;
}

int plat_eapol_recv(uint8_t *buf, int cap) {
	int n = frame_len < cap ? frame_len : cap;
	memcpy(buf, frame, n);
	frame_len = 0;
	return n;
}

void plat_eapol_close(void) {
	if (eapol != INVALID_HANDLE_VALUE) {
		if (read_pending) {
			DWORD n;
			CancelIoEx(eapol, &read_ov);
			GetOverlappedResult(eapol, &read_ov, &n, TRUE);
		}
		CloseHandle(eapol);
	}
	eapol = INVALID_HANDLE_VALUE;
	read_pending = 0;
	frame_len = 0;
}

/* ---------------------------------------------------------------- Dr.com UDP */

int plat_udp_open(const char *ifname, const struct sockaddr_in *local) {
	BOOL on = TRUE, off = FALSE;
	DWORD n = 0, index;
	ADAPTER a;

	udp_sock = socket(AF_INET, SOCK_DGRAM, 0);
	if (udp_sock == INVALID_SOCKET) {
		set_error(WSAGetLastError());
		LogWrite(DRCOM, ERROR, "Create UDP socket failed: %s", plat_error());
		return -1;
	}
	/* 否则对方端口不可达会让之后的接收报错 */
	WSAIoctl(udp_sock, SIO_UDP_CONNRESET, &off, sizeof(off), NULL, 0, &n, NULL, NULL);

	if (setsockopt(udp_sock, SOL_SOCKET, SO_BROADCAST, (const char *) &on, sizeof(on)) != 0) {
		set_error(WSAGetLastError());
		LogWrite(DRCOM, ERROR, "UDP setsockopt failed: %s", plat_error());
		goto ERR;
	}
	if (find_adapter(ifname, &a) != 0) {
		LogWrite(DRCOM, ERROR, "Bind UDP socket to device failed: No such device");
		goto ERR;
	}
	index = htonl(a.index); /* 该选项要求网络字节序 */
	if (setsockopt(udp_sock, IPPROTO_IP, IP_UNICAST_IF, (const char *) &index, sizeof(index)) != 0) {
		set_error(WSAGetLastError());
		LogWrite(DRCOM, ERROR, "Bind UDP socket to device failed: %s", plat_error());
		goto ERR;
	}
	if (bind(udp_sock, (const struct sockaddr *) local, sizeof(*local)) != 0
			|| WSAEventSelect(udp_sock, udp_event, FD_READ) != 0) {
		set_error(WSAGetLastError());
		LogWrite(DRCOM, ERROR, "Bind UDP socket to IP failed: %s", plat_error());
		goto ERR;
	}
	return 0;

ERR:
	plat_udp_close();
	return -1;
}

int plat_udp_send(const uint8_t *buf, int len, const struct sockaddr_in *to) {
	int n = sendto(udp_sock, (const char *) buf, len, 0, (const struct sockaddr *) to, sizeof(*to));
	if (n == SOCKET_ERROR)
		set_error(WSAGetLastError());
	return n;
}

int plat_udp_recv(uint8_t *buf, int cap, struct sockaddr_in *from) {
	int addrlen = sizeof(*from);
	int n = recvfrom(udp_sock, (char *) buf, cap, 0, (struct sockaddr *) from, &addrlen);
	if (n == SOCKET_ERROR)
		set_error(WSAGetLastError());
	return n;
}

void plat_udp_close(void) {
	if (udp_sock != INVALID_SOCKET)
		closesocket(udp_sock);
	udp_sock = INVALID_SOCKET;
}

static int poll_udp(void) {
	struct timeval tv = { 0, 0 };
	fd_set fds;
	int n;
	WSAResetEvent(udp_event); /* 必须在检查之前，否则会漏掉中间到达的报文 */
	FD_ZERO(&fds);
	FD_SET(udp_sock, &fds);
	n = select(0, &fds, NULL, NULL, &tv);
	if (n == SOCKET_ERROR)
		set_error(WSAGetLastError());
	return n == SOCKET_ERROR ? -1 : n;
}

/* ---------------------------------------------------------------- 等待 */

int plat_wait(int want, int timeout_ms) {
	ULONGLONG end = GetTickCount64() + (ULONGLONG) timeout_ms;

	for (;;) {
		HANDLE handles[3];
		DWORD count = 0;
		ULONGLONG now;
		int ready = 0, r;

		check_stop();
		if (want & PLAT_EAPOL) {
			if (eapol == INVALID_HANDLE_VALUE) {
				set_error(ERROR_INVALID_HANDLE);
				return -1;
			}
			if ((r = poll_eapol()) < 0)
				return -1;
			if (r)
				ready |= PLAT_EAPOL;
			handles[count++] = read_ov.hEvent;
		}
		if (want & PLAT_UDP) {
			if (udp_sock == INVALID_SOCKET) {
				set_error(WSAENOTSOCK);
				return -1;
			}
			if ((r = poll_udp()) < 0)
				return -1;
			if (r)
				ready |= PLAT_UDP;
			handles[count++] = udp_event;
		}
		if (ready)
			return ready;

		now = GetTickCount64();
		if (now >= end)
			return 0;
		if (stop_handler)
			handles[count++] = stop_event;
		if (WaitForMultipleObjects(count, handles, FALSE, (DWORD) (end - now)) == WAIT_FAILED) {
			set_error(GetLastError());
			return -1;
		}
	}
}

void plat_sleep(unsigned int secs) {
	if (stop_handler)
		WaitForSingleObject(stop_event, secs * 1000);
	else
		Sleep(secs * 1000);
	check_stop();
}

/* 经 cmd.exe 执行。不继承 stdin：那是 GUI 用来通知退出的管道 */
void plat_run_hook(const char *cmd) {
	STARTUPINFOA si;
	PROCESS_INFORMATION pi;
	SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
	char shell[MAX_PATH], *line;
	HANDLE handles[2];
	size_t len;

	if (!GetSystemDirectoryA(shell, sizeof(shell) - 16))
		return;
	strcat(shell, "\\cmd.exe");
	len = strlen(cmd) + 32;
	line = malloc(len);
	if (!line)
		return;
	snprintf(line, len, "cmd.exe /d /s /c \"%s\"", cmd);

	memset(&si, 0, sizeof(si));
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdInput = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
			OPEN_EXISTING, 0, NULL);
	si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
	si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
	if (CreateProcessA(shell, line, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
		/* 与 Linux 一样等命令执行完，但等待期间仍响应结束请求 */
		handles[0] = pi.hProcess;
		handles[1] = stop_event;
		WaitForMultipleObjects(stop_handler ? 2 : 1, handles, FALSE, INFINITE);
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
	} else {
		set_error(GetLastError());
		LogWrite(ALL, ERROR, "Unable to run hook: %s", plat_error());
	}
	if (si.hStdInput != INVALID_HANDLE_VALUE)
		CloseHandle(si.hStdInput);
	free(line);
	check_stop();
}

/* ---------------------------------------------------------------- 日志文件 */

const char *plat_log_path(void) {
	static char path[MAX_PATH + 32] = "";
	if (!path[0]) {
		DWORD n = GetTempPathA(MAX_PATH, path);
		if (n == 0 || n > MAX_PATH)
			path[0] = 0;
		strcat(path, "scutclient.log");
	}
	return path;
}

int plat_rename_replace(const char *from, const char *to) {
	return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
}
