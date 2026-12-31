# scutclient-gui

scutclient 的 Qt 6 / QML 桌面前端。本文以 Linux 为主，不同之处见 [Windows](#windows)。前端不改动认证协议：它把 `scutclient` 作为子进程启动，
实时解析其 stdout 日志来驱动界面状态。

## 构建

依赖的 apt 安装命令见[根目录 README](../README.md#安装linux)（运行时依赖和编译依赖都需要）。

```bash
cmake -S . -B build && cmake --build build  # 后端 build/scutclient
cmake -S gui -B build-gui-Debug -DCMAKE_BUILD_TYPE=Debug && cmake --build build-gui-Debug -j2  # 前端 build-gui-Debug/scutclient-gui
ctest --test-dir build-gui-Debug  # 单元测试 + 模拟后端状态机测试
```

## 单文件发布

默认（`SCUTCLIENT_EMBED_BACKEND=ON`）会把 C 后端一起编进 `scutclient-gui`：

```bash
cmake -S gui -B build-gui-Release -DCMAKE_BUILD_TYPE=Release && cmake --build build-gui-Release -j2
```

只需复制 `build-gui-Release/scutclient-gui` 这一个文件。首次运行时后端会释放到
`~/.local/share/scutclient/scutclient`（内容未变时不会重写，所以对它执行过的 setcap 会一直有效；
升级 GUI 后内嵌后端变化时会重新释放，下次点击“连接”时会再请求一次授权）。
目标机仍需安装 Qt 6 等运行时依赖，apt 命令见[根目录 README](../README.md#安装linux)。

## 运行

```bash
build-gui-Debug/scutclient-gui
```

后端需要 `CAP_NET_RAW` 才能收发 802.1X 报文。缺少时，点击“连接”会通过 `pkexec` 弹出授权窗口，
执行 `setcap cap_net_raw,cap_net_admin=ep <后端路径>`，成功后自动继续连接，之后可以普通用户身份运行。
“启动时自动连接”不会弹出授权窗口，缺少权限时只在界面上提示。

后端查找顺序：设置里的“后端程序” → `$SCUTCLIENT_BIN` → 程序同目录的 `scutclient` → 内嵌后端 → `../build/scutclient` → `PATH` → 源码树 `build/scutclient`。

关闭窗口默认最小化到托盘；退出程序时会先让后端发送 Logoff。

## 自动识别网卡

设置 → 网络 → 自动识别网卡（默认打开）。每次连接时重新扫描，只考虑已插网线的以太网口，排除无线、手机 USB 共享网络，
以及容器、虚拟机和 VPN 创建的网卡，其余按以下特征打分（规则见 `src/nicselector.cpp`）：

- 物理网卡优先于网桥等虚拟网卡；
- 有有效的 IPv4 地址，且与设置里的 DNS / 认证服务器同属一个 /16；
- 网卡上配置的 DNS 与设置里的一致，或在同一网段（通过 `resolvectl` 或 `nmcli` 读取）；
- 系统会经由它访问认证服务器、上次成功使用过、名称以 `en` / `eth` 开头。

然后从高到低依次尝试：网卡不可用或没有交换机响应就换下一块；一旦收到交换机响应便不再更换，因此密码错误等不会引起反复尝试。
全部没有响应时，停留在最可能的那块上按退避间隔重试。识别结果和理由会写入日志。识别不准时关闭此项手动选择即可。

## 自动切换网络配置

设置 → 网络 → 自动切换网络配置（默认打开，需要 NetworkManager）。连接时把上面选出的网卡与系统里已保存的有线、拨号配置组合起来排序
（规则见 `src/netprofile.cpp`），通过 `nmcli connection up` 依次启用并尝试认证：

1. **有校园网特征的配置**：DNS 或静态 IP 与设置里的 DNS / 认证服务器同网段、名称含 SCUT / 宿舍 / dorm 等、上次认证成功。
   看不出与校园网有关的静态 IP 配置不会被自动启用，以免造成地址冲突。
2. **DHCP 配置**：每块网卡只试一个。没有 802.1X 响应但能访问互联网时直接使用，状态显示为“已联网”，不再认证。
3. **拨号（PPPoE）配置**：以上都不行时才依次拨号，账号密码由 NetworkManager 保管。

程序只启用已有的配置，不会新建或修改它们。没有找到可用网络、中途取消，或在“已联网”状态下点“断开连接”时，会恢复连接前的配置；
校园网认证成功后断开则保留当前配置。断网时段后的自动重连不会改用拨号。

能否访问互联网先看 NetworkManager 的检测结果，不通过时再绑定该网卡与公共 DNS（223.5.5.5、119.29.29.29）尝试建立一次 TCP 连接，不发送数据。

## 网线检测

连接期间每 5 秒检查一次正在使用的网卡（复查一次以忽略瞬断），网线断开后约 6 秒内弹出通知，托盘、窗口和设置页同步显示“网线已断开”。
插回后自动重连；网络尚未就绪（如还没有 IP）时每 10 秒重试一次，最多 30 次。点“断开连接”可取消。
这只能发现本机网卡一侧的断开，上游断开由下面的内网与外网检测发现。

## 内网与外网检测

上线（“已在线”或“已联网”）后每 10 秒 ping 一次，结果显示在概览页：

- **内网**：当前网卡的默认网关（读取 `/proc/net/route`）；
- **外网**：114.114.114.114。有的网络里它不回应 ping，所以没有响应时再 ping 一次 223.5.5.5 复核，两者都不通才算失败。

出现无响应后每 2 秒复查，连续 3 次才判定不通，托盘图标变为琥珀色并弹出通知：只有外网不通时为“外网不通”，网关也不通时为“内网不通”。
不少网关从不回应 ping，因此网关在本次上线后回应过才会用来判断内网。检测只作提示，不会断开或重新认证。
ping 绑定在当前网卡上，不受代理软件（TUN）影响；使用系统的 `ping` 命令，找不到时跳过检测并写入日志。

## 身份与断网时段

设置 → 账号 → 身份：

- **研究生**（默认）：全天不断网，不做时段处理。
- **本科生**：每天 0:00 自动下线，6:00 自动重连（按本机时间）。在此时段内点“连接”会直接进入等待；
  点“断开连接”则取消自动重连。6:00 后若网线/IP 尚未就绪，或服务器仍以“当前时段不允许上网”拒绝，
  每分钟重试一次，最多 30 次。进入等待时会执行“下线后执行”里的命令。

需要程序保持运行（可最小化到托盘）。“高级”里的“允许上网时间”是后端自带的 `--net-time`，与身份设置相互独立，通常留空即可。

## 没有校园网时如何测试

| 方式 | 命令 | 测什么 |
|---|---|---|
| 模拟后端 | `build-gui-Debug/scutclient-gui --mock [success\|bad_password\|no_response\|link_down\|no_permission\|flaky\|net_time\|in_use]` | 界面在各种情况下的表现，无需任何权限 |
| 假服务端 + 真实后端 | `gui/tools/e2e.sh` | 真实 `scutclient` 的 802.1X/Dr.com 流程（无需 root，使用 `unshare -Urn` + veth） |
| 假服务端 + 真实后端 + GUI | 见下 | 整条链路 |

```bash
gui/tools/sim-env.sh --scenario success -- build-gui-Debug/scutclient-gui
```

在 GUI 设置里把认证服务器设为 `10.9.0.1`、账号 `test` / `test123`（与 `--username/--password` 一致），
后端程序选 `build/scutclient`。命名空间内以映射的 uid 0 运行，因此不需要 setcap。

离屏截图（调试界面用）：

```bash
QT_QPA_PLATFORM=offscreen build-gui-Debug/scutclient-gui --mock success --connect --delay 4000 \
    --screenshot out.png --page 0 --theme dark
```

## Windows

安装和编译方法见[根目录 README](../README.md#安装windows)。与系统有关的代码集中在 `src/platform_win32.c`（后端）和
`gui/src/platform_win.cpp`（界面），与 Linux 版的区别：

- **权限**：整个程序以管理员身份运行，后端继承权限。“上线后执行”“下线后执行”里的命令因此也以管理员身份运行。
- **收发报文**：使用系统自带的 Ndisuio 驱动。Windows 的有线认证服务 `dot3svc` 也用它，每块网卡同时只能有一个使用者：
  网卡被占用时后端会停止 `dot3svc`，退出时重新启动它。后端被强制结束时不会恢复，需要时可手动启动该服务。
- **网卡**：内部用适配器 GUID 标识，界面显示系统里的名称。自动识别时排除虚拟网卡和手机共享网络。
- **网络配置**：Windows 每块网卡只有一套 IP 配置，没有“自动切换网络配置”。169.254.x.x 不会用于认证。
- **断线重连**：网卡被禁用、拔出或在睡眠唤醒时重置，驱动会中止收发，后端随即退出，由界面在网卡恢复后重新认证。
- **退出**：界面通过关闭后端的 stdin 通知它下线。界面崩溃时管道同样会关闭，所以仍会发送 Logoff。
- **设置**：保存在 `%APPDATA%\scutclient\scutclient-gui.ini`；记住的密码同样是明文。
- **后端日志**：`%TEMP%\scutclient.log`。

`tools/win/ndisuio_probe.c` 是独立的小程序，用来检查某台电脑能否通过 Ndisuio 与交换机通信，不需要账号密码，用法见文件开头。

### 用虚拟机测试

假服务端可以直接在 Linux 宿主机上运行，对虚拟机里的 Windows 后端做 802.1X 测试，不需要校园网，也不经过互联网：

1. 在 VMware 的 Virtual Network Editor 里新建一个 Host-only 网络（如 `vmnet1`），勾选连接宿主机虚拟网卡，
   再把虚拟机网卡改接到它。
2. 在宿主机上运行（`--ip` 只用于显示，填宿主机在该网络上的地址）：

   ```bash
   sudo python3 gui/tools/fake_server.py --iface vmnet1 --ip 172.16.98.1/24
   ```

3. 在虚拟机的管理员终端里运行：

   ```bat
   set SCUTCLIENT_PASSWORD=test123
   scutclient.exe --username test --iface Ethernet0 --udp-server 172.16.98.1
   ```

## 已知限制

- 密码通过环境变量 `SCUTCLIENT_PASSWORD` 传给后端（`/proc/<pid>/environ` 仅本人可读），不再出现在命令行；
  后端仍兼容 `--password`。
- “记住密码”以明文保存在 `~/.config/scutclient/scutclient-gui.conf`（权限已设为 0600）；Windows 上的位置见上文。
- GUI 崩溃时后端会自行收到 SIGTERM 并发送 Logoff（后端读取 `SCUTCLIENT_PARENT_PID`，setcap 后同样有效）。
- 托盘在程序启动时检测一次；若开机自启时面板尚未就绪，本次运行将没有托盘图标。
