/* ndisuio_probe.c — 验证能否用 Windows 自带的 Ndisuio 驱动收发 802.1X (EAPOL) 报文
 *
 * 只发送 EAPOL-Start 和 EAPOL-Logoff，不需要、也不会发送账号密码。
 * 会在需要时启动系统自带的 Ndisuio 服务（没有无线网卡的电脑上它默认不运行），不改动其他服务。
 *
 * 编译（MinGW-w64，在本文件所在目录）：
 *   gcc -O2 -Wall -o ndisuio_probe.exe ndisuio_probe.c -liphlpapi -lws2_32 -ladvapi32
 *
 * 使用（先退出官方 Dr.com 客户端，再以管理员身份打开终端）：
 *   ndisuio_probe.exe            列出网卡及 Ndisuio 是否绑定
 *   ndisuio_probe.exe <序号>     在该网卡上发送 Start 并等待交换机回应
 *
 * 退出码：0 收到 EAP-Request/Identity；1 没有收到；2 出错
 */
#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* 控制码与结构同 WDK 示例 ndisprot 的 nuiouser.h */
#define IOCTL_NDISUIO_OPEN_DEVICE   0x12C800
#define IOCTL_NDISUIO_QUERY_BINDING 0x12C80C
#define IOCTL_NDISUIO_BIND_WAIT     0x12C810
#define IOCTL_NDISUIO_SET_OID_VALUE 0x12C814
#define OID_MULTICAST_LIST          0x01010103

typedef struct {
	ULONG BindingIndex;
	ULONG DeviceNameOffset;
	ULONG DeviceNameLength;   /* 字节数，含结尾 NUL */
	ULONG DeviceDescrOffset;
	ULONG DeviceDescrLength;
} QUERY_BINDING;

#define FRAME_LEN 96
#define WAIT_MS   3000
#define MAX_NICS  32

typedef struct {
	char guid[64];            /* {XXXXXXXX-...} */
	WCHAR label[128];
	char ip[32];
	uint8_t mac[6];
	int up;
	int bound;
	WCHAR device[128];        /* Ndisuio 报告的设备名，必须逐字节原样传回 */
	DWORD deviceBytes;        /* 不含结尾 NUL */
} NIC;

static const uint8_t PAE_GROUP[6] = { 0x01, 0x80, 0xc2, 0x00, 0x00, 0x03 };
static const uint8_t BROADCAST[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static NIC nics[MAX_NICS];
static int nicCount;

static void printError(const char *what, DWORD err) {
	printf("%s: Windows error %lu", what, (unsigned long) err);
	switch (err) {
	case ERROR_ACCESS_DENIED:     printf(" (access denied - run as administrator)"); break;
	case ERROR_FILE_NOT_FOUND:    printf(" (Ndisuio driver is not loaded)"); break;
	case ERROR_BUSY:              printf(" (adapter is held by another program, e.g. dot3svc)"); break;
	case ERROR_INVALID_PARAMETER: printf(" (invalid parameter)"); break;
	}
	printf("\n");
}

/* 同步执行一次 DeviceIoControl（句柄是 overlapped 的）。成功返回 0，否则返回错误码 */
static DWORD ioctl(HANDLE h, DWORD code, void *in, DWORD inLen, void *out, DWORD outLen, DWORD *got) {
	OVERLAPPED ov;
	DWORD n = 0, err = 0;
	memset(&ov, 0, sizeof(ov));
	ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!ov.hEvent)
		return GetLastError();
	if (!DeviceIoControl(h, code, in, inLen, out, outLen, NULL, &ov)
			&& GetLastError() != ERROR_IO_PENDING)
		err = GetLastError();
	else if (!GetOverlappedResult(h, &ov, &n, TRUE))
		err = GetLastError();
	CloseHandle(ov.hEvent);
	if (got)
		*got = n;
	return err;
}

static void printService(const WCHAR *name) {
	static const char *states[] = { "?", "stopped", "starting", "stopping", "running" };
	SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
	SC_HANDLE svc = scm ? OpenServiceW(scm, name, SERVICE_QUERY_STATUS) : NULL;
	SERVICE_STATUS st;
	if (svc && QueryServiceStatus(svc, &st))
		printf("Service %ls: %s\n", name,
				st.dwCurrentState <= 4 ? states[st.dwCurrentState] : "other");
	else
		printf("Service %ls: cannot query (error %lu)\n", name, (unsigned long) GetLastError());
	if (svc) CloseServiceHandle(svc);
	if (scm) CloseServiceHandle(scm);
}

static void startNdisuio(void) {
	SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
	SC_HANDLE svc = scm ? OpenServiceW(scm, L"Ndisuio", SERVICE_START) : NULL;
	if (svc && StartServiceW(svc, 0, NULL))
		printf("Started the Ndisuio service\n");
	else
		printError("Start Ndisuio", GetLastError());
	if (svc) CloseServiceHandle(svc);
	if (scm) CloseServiceHandle(scm);
}

static HANDLE openDriver(void) {
	return CreateFileW(L"\\\\.\\Ndisuio", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
			NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
}

static int listAdapters(void) {
	ULONG len = 32 * 1024, rc;
	IP_ADAPTER_ADDRESSES *list = NULL, *a;
	int tries = 0;
	do {
		free(list);
		list = malloc(len);
		if (!list)
			return -1;
		rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST
				| GAA_FLAG_SKIP_DNS_SERVER, NULL, list, &len);
	} while (rc == ERROR_BUFFER_OVERFLOW && ++tries < 4);
	if (rc != NO_ERROR) {
		printError("GetAdaptersAddresses", rc);
		free(list);
		return -1;
	}
	for (a = list; a && nicCount < MAX_NICS; a = a->Next) {
		NIC *n = &nics[nicCount];
		if (a->IfType != IF_TYPE_ETHERNET_CSMACD || a->PhysicalAddressLength != 6)
			continue;
		snprintf(n->guid, sizeof(n->guid), "%s", a->AdapterName);
		wcsncpy(n->label, a->FriendlyName, 127);
		memcpy(n->mac, a->PhysicalAddress, 6);
		n->up = a->OperStatus == IfOperStatusUp;
		if (a->FirstUnicastAddress) {
			struct sockaddr_in *sin = (struct sockaddr_in *) a->FirstUnicastAddress->Address.lpSockaddr;
			const uint8_t *b = (const uint8_t *) &sin->sin_addr;
			snprintf(n->ip, sizeof(n->ip), "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
		}
		nicCount++;
	}
	free(list);
	return 0;
}

/* 枚举 Ndisuio 的绑定，按 GUID 与上面的网卡对应 */
static void matchBindings(HANDLE h) {
	ULONG i;
	for (i = 0; i < 256; i++) {
		union { QUERY_BINDING q; uint8_t raw[2048]; } b;
		DWORD got = 0, err, bytes;
		WCHAR name[128] = { 0 };
		int k;
		memset(&b, 0, sizeof(b));
		b.q.BindingIndex = i;
		err = ioctl(h, IOCTL_NDISUIO_QUERY_BINDING, &b, sizeof(b.q), &b, sizeof(b), &got);
		if (err) {
			if (err != ERROR_NO_MORE_ITEMS)
				printError("QUERY_BINDING", err);
			break;
		}
		bytes = b.q.DeviceNameLength;
		if (got < sizeof(b.q) || bytes < 2 || bytes > sizeof(name)
				|| b.q.DeviceNameOffset > sizeof(b) || bytes > sizeof(b) - b.q.DeviceNameOffset)
			continue;
		memcpy(name, b.raw + b.q.DeviceNameOffset, bytes);
		if (name[bytes / 2 - 1] == 0) /* 传回时不能带结尾 NUL */
			bytes -= 2;
		name[127] = 0;
		for (k = 0; k < nicCount; k++) {
			WCHAR guid[64];
			const WCHAR *brace = wcschr(name, L'{');
			swprintf(guid, 64, L"%hs", nics[k].guid);
			if (brace && _wcsnicmp(brace, guid, wcslen(guid)) == 0) {
				memcpy(nics[k].device, name, sizeof(name));
				nics[k].deviceBytes = bytes;
				nics[k].bound = 1;
			}
		}
	}
}

static int sendFrame(HANDLE h, const uint8_t *frame, const char *what) {
	OVERLAPPED ov;
	DWORD n = 0, err = 0;
	memset(&ov, 0, sizeof(ov));
	ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!WriteFile(h, frame, FRAME_LEN, NULL, &ov) && GetLastError() != ERROR_IO_PENDING) {
		err = GetLastError();
	} else {
		if (WaitForSingleObject(ov.hEvent, WAIT_MS) != WAIT_OBJECT_0)
			CancelIoEx(h, &ov);
		if (!GetOverlappedResult(h, &ov, &n, TRUE))
			err = GetLastError();
	}
	CloseHandle(ov.hEvent);
	if (err) {
		printError(what, err);
		return -1;
	}
	printf("Sent %s (%lu bytes)\n", what, (unsigned long) n);
	return 0;
}

static void buildFrame(uint8_t *f, const uint8_t *dst, const uint8_t *src, uint8_t type, uint8_t fill) {
	memset(f, fill, FRAME_LEN); /* 与 src/drcom.c 的 Start / Logoff 相同 */
	memcpy(f, dst, 6);
	memcpy(f + 6, src, 6);
	f[12] = 0x88; f[13] = 0x8e;
	f[14] = 0x01; f[15] = type; f[16] = 0; f[17] = 0;
}

/* 在 WAIT_MS 内接收并打印 EAPOL 报文。收到 Request/Identity 返回 1 */
static int receive(HANDLE h, const uint8_t *mac, int *frames) {
	ULONGLONG end = GetTickCount64() + WAIT_MS;
	int identity = 0;
	while (!identity) {
		uint8_t buf[2048];
		OVERLAPPED ov;
		DWORD n = 0, err;
		ULONGLONG now = GetTickCount64();
		if (now >= end)
			break;
		memset(&ov, 0, sizeof(ov));
		ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
		if (!ReadFile(h, buf, sizeof(buf), NULL, &ov) && GetLastError() != ERROR_IO_PENDING) {
			printError("ReadFile", GetLastError());
			CloseHandle(ov.hEvent);
			return -1;
		}
		if (WaitForSingleObject(ov.hEvent, (DWORD) (end - now)) != WAIT_OBJECT_0)
			CancelIoEx(h, &ov);
		err = GetOverlappedResult(h, &ov, &n, TRUE) ? 0 : GetLastError();
		CloseHandle(ov.hEvent);
		if (err == ERROR_OPERATION_ABORTED)
			break;
		if (err) {
			printError("ReadFile", err);
			return -1;
		}
		if (n < 18)
			continue;
		(*frames)++;
		printf("Received %lu bytes, ethertype %02x%02x, to %s, EAPOL type %u",
				(unsigned long) n, buf[12], buf[13],
				memcmp(buf, mac, 6) == 0 ? "this adapter" :
				memcmp(buf, PAE_GROUP, 6) == 0 ? "PAE group address" : "other address", buf[15]);
		if (buf[15] == 0 && n >= 22) {
			printf(", EAP code %u", buf[18]);
			if (buf[18] == 1 && n >= 23) {
				printf(", EAP type %u", buf[22]);
				identity = buf[22] == 1;
			}
		}
		printf("\n");
	}
	return identity;
}

int main(int argc, char **argv) {
	HANDLE h;
	DWORD err, bytes = 0;
	NIC *n;
	uint8_t start[FRAME_LEN], logoff[FRAME_LEN];
	struct { ULONG oid; uint8_t data[6]; } mc = { OID_MULTICAST_LIST, { 0 } };
	int i, choice, frames = 0, result = 0;
	typedef LONG (WINAPI *RtlGetVersionFn)(OSVERSIONINFOW *);
	RtlGetVersionFn getVersion;
	OSVERSIONINFOW v = { sizeof(v) };

	setvbuf(stdout, NULL, _IONBF, 0);
	SetConsoleOutputCP(GetACP());
	getVersion = (RtlGetVersionFn) (void *) GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
	if (getVersion && getVersion(&v) == 0)
		printf("Windows %lu.%lu build %lu\n", (unsigned long) v.dwMajorVersion,
				(unsigned long) v.dwMinorVersion, (unsigned long) v.dwBuildNumber);
	printService(L"Ndisuio");
	printService(L"dot3svc");

	h = openDriver();
	if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND) {
		startNdisuio();
		Sleep(3000); /* 驱动启动后稍等才会绑定到网卡 */
		h = openDriver();
	}
	if (h == INVALID_HANDLE_VALUE) {
		printError("Open \\\\.\\Ndisuio", GetLastError());
		return 2;
	}
	printf("Opened \\\\.\\Ndisuio\n");
	if ((err = ioctl(h, IOCTL_NDISUIO_BIND_WAIT, NULL, 0, NULL, 0, NULL)) != 0)
		printError("BIND_WAIT", err);

	if (listAdapters() != 0)
		return 2;
	matchBindings(h);
	for (i = 0; i < nicCount; i++) {
		WCHAR line[256];
		char out[512];
		swprintf(line, 256, L"%ls", nics[i].label);
		if (!WideCharToMultiByte(CP_ACP, 0, line, -1, out, sizeof(out), NULL, NULL))
			strcpy(out, "?");
		printf("[%d] %s  %s  ip=%s  ndisuio=%s\n", i, out, nics[i].up ? "up" : "down",
				nics[i].ip[0] ? nics[i].ip : "-", nics[i].bound ? "yes" : "NO");
	}
	if (argc < 2) {
		printf("\nRun again with the number of the campus network adapter, e.g. ndisuio_probe.exe 0\n");
		return 0;
	}

	choice = atoi(argv[1]);
	if (choice < 0 || choice >= nicCount || argv[1][0] < '0' || argv[1][0] > '9') {
		printf("Invalid adapter number: %s\n", argv[1]);
		return 2;
	}
	n = &nics[choice];
	if (!n->bound) {
		printf("Ndisuio is not bound to this adapter\n");
		return 2;
	}
	if ((err = ioctl(h, IOCTL_NDISUIO_OPEN_DEVICE, n->device, n->deviceBytes, NULL, 0, &bytes)) != 0) {
		printError("OPEN_DEVICE", err);
		return 2;
	}
	printf("Adapter opened\n");

	/* 失败不影响结论：现有后端只接受发往本机 MAC 的回包 */
	memcpy(mc.data, PAE_GROUP, 6);
	if ((err = ioctl(h, IOCTL_NDISUIO_SET_OID_VALUE, &mc, 4 + 6, NULL, 0, NULL)) != 0)
		printError("SET multicast list", err);

	/* 顺序同后端：先组播 Start，没有回应再广播 */
	for (i = 0; i < 2 && result == 0; i++) {
		buildFrame(start, i ? BROADCAST : PAE_GROUP, n->mac, 0x01, 0x00);
		if (sendFrame(h, start, i ? "EAPOL-Start (broadcast)" : "EAPOL-Start (multicast)") != 0)
			result = -1;
		else
			result = receive(h, n->mac, &frames);
	}
	buildFrame(logoff, PAE_GROUP, n->mac, 0x02, 0xa5);
	sendFrame(h, logoff, "EAPOL-Logoff");
	CloseHandle(h);

	if (result == 1) {
		printf("\nRESULT: PASS - received EAP-Request/Identity through Ndisuio\n");
		return 0;
	}
	if (result < 0) {
		printf("\nRESULT: ERROR\n");
		return 2;
	}
	printf("\nRESULT: FAIL - %d frame(s) received, none was EAP-Request/Identity\n", frames);
	return 1;
}
