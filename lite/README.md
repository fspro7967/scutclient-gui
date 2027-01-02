# scutclient 轻量版（Windows）

纯 Win32 写成的小体积客户端，只有一个 exe，只依赖系统自带的 DLL。支持 64 位 Windows 10 / 11。
协议部分与 [Qt 版](../gui/README.md)共用 `src/`，界面和重连逻辑是独立的。

从 [Releases](https://github.com/fspro7967/scutclient-gui/releases/latest) 下载 `scutclient-lite.exe` 直接运行即可。

每次启动都会弹出 UAC 窗口：收发认证报文用的是系统自带的 Ndisuio 驱动，它只对管理员开放。
请先退出官方 Dr.com 客户端和 Qt 版，它们会争用网卡和 UDP 61440 端口。

## 行为

- **网卡**：自动选择已连接的物理有线网卡。有多块时按 IP、DNS 是否属于校园网段等特征排序，没有交换机响应就换下一块。
  程序沿用网卡当前的 IP 设置，不会修改。
- **在线判定**：802.1X 认证成功，并完成第一次 Dr.com 心跳。之后每 10 秒 ping 一次 114.114.114.114（不通时用 223.5.5.5 复核），
  连续 3 次不通时状态变为“已认证，外网不通”。ping 只用于显示，不会引起重连。
- **断线**：服务器要求下线、心跳无回应、网卡断开，或超过 60 秒没有完成心跳。
- **断线重连**：断线后一小时内每分钟重试一次，之后每半小时一次；重新上线后重新计时。稳定在线超过一分钟后断线时，先立即重试一次。
  从睡眠中唤醒时，重新从每分钟一次开始。服务器明确回复“账号不存在”或“用户名或密码错误”时不再重试。
  等待期间点“连接”立即重试，点“断开”取消。
- **记住密码**：用 Windows 的 DPAPI 加密后保存，只有同一台电脑上的同一个账户能解开。取消勾选时立即删除。
- **日志**：切换级别立即对已有的日志生效。日志只保存在内存里，关闭程序后消失。“跟踪”级别含有认证报文的内容，不要随意公开。
- **设置**：`%APPDATA%\scutclient\scutclient-lite.ini`。

界面把自己以 `--backend` 参数再启动一次作为后端，参数（包括密码）经由管道传递。界面意外退出时管道关闭，后端仍会正常下线。

## 编译

推送到 `feature/lite-*` 分支，或在 GitHub 的 Actions 页面手动运行 “Lite” 工作流，由云端编译，成品在运行页面的 Artifacts 里。

本机编译需要 MinGW-w64（Ubuntu 的 `gcc-mingw-w64-x86-64-win32`）：

```bash
cmake -S lite -B build-lite -DCMAKE_TOOLCHAIN_FILE="$PWD/lite/mingw-w64.cmake" && cmake --build build-lite
```

也可以在 Windows 上用 Visual Studio 编译（未经测试），体积会大一些。

## 测试

```bash
cmake -S lite -B build-lite-test && cmake --build build-lite-test && ctest --test-dir build-lite-test -j 2
```

在 Linux 上测试与系统无关的部分：重连节奏、日志解析，以及后端与假服务端的完整认证流程。
`tests/ui_test.ps1` 在 Windows 上操作真实界面并截图，由工作流运行。

与真实 Windows 网卡有关的部分用虚拟机测试，方法同 [Qt 版](../gui/README.md#用虚拟机测试)，“认证服务器”填宿主机的地址。
