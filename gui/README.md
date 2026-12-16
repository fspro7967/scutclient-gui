# scutclient-gui

scutclient 的 Qt 6 / QML 桌面前端（仅 Linux）。前端不改动认证协议：它把 `scutclient` 作为子进程启动，
实时解析其 stdout 日志来驱动界面状态。

## 构建

依赖（Ubuntu）：`qt6-base-dev qt6-declarative-dev qt6-svg-dev`、`qml6-module-qtquick-{controls,layouts,dialogs,effects,shapes}`。

```bash
cmake -S . -B build && cmake --build build                       # 后端 build/scutclient
cmake -S gui -B build-gui && cmake --build build-gui -j2         # 前端 build-gui/scutclient-gui
ctest --test-dir build-gui                                       # 单元测试 + 模拟后端状态机测试
```

## 单文件发布

默认（`SCUTCLIENT_EMBED_BACKEND=ON`）会把 C 后端一起编进 `scutclient-gui`：

```bash
cmake -S gui -B build-gui-release -DCMAKE_BUILD_TYPE=Release && cmake --build build-gui-release -j2
```

只需复制 `build-gui-release/scutclient-gui` 这一个文件。首次运行时后端会释放到
`~/.local/share/scutclient/scutclient`（内容未变时不会重写，所以对它执行过的 setcap 会一直有效；
升级 GUI 后内嵌后端变化时会重新释放，需要再点一次“授予权限”）。
目标机仍需安装 Qt 6 运行库（libqt6quick6、qml6-module-qtquick-* 、qt6-svg-plugins 等）。

## 运行

```bash
build-gui/scutclient-gui
```

后端需要 `CAP_NET_RAW` 才能收发 802.1X 报文。界面会检测；缺少时点“授予权限”，
它会通过 `pkexec` 执行 `setcap cap_net_raw,cap_net_admin=ep <后端路径>`，之后可以普通用户身份运行。

后端查找顺序：设置里的“后端程序” → `$SCUTCLIENT_BIN` → 程序同目录的 `scutclient` → 内嵌后端 → `../build/scutclient` → `PATH` → 源码树 `build/scutclient`。

关闭窗口默认最小化到托盘；退出程序时会先让后端发送 Logoff。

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
| 模拟后端 | `build-gui/scutclient-gui --mock [success\|bad_password\|no_response\|link_down\|no_permission\|flaky\|net_time\|in_use]` | 界面在各种情况下的表现，无需任何权限 |
| 假服务端 + 真实后端 | `gui/tools/e2e.sh` | 真实 `scutclient` 的 802.1X/Dr.com 流程（无需 root，使用 `unshare -Urn` + veth） |
| 假服务端 + 真实后端 + GUI | 见下 | 整条链路 |

```bash
gui/tools/sim-env.sh --scenario success -- build-gui/scutclient-gui
```

在 GUI 设置里把网卡设为 `scut0`、认证服务器设为 `10.9.0.1`、账号 `test` / `test123`（与 `--username/--password` 一致），
后端程序选 `build/scutclient`。命名空间内以映射的 uid 0 运行，因此不需要 setcap。

离屏截图（调试界面用）：

```bash
QT_QPA_PLATFORM=offscreen build-gui/scutclient-gui --mock success --connect --delay 4000 \
    --screenshot out.png --page 0 --theme dark
```

## 已知限制

- 密码通过环境变量 `SCUTCLIENT_PASSWORD` 传给后端（`/proc/<pid>/environ` 仅本人可读），不再出现在命令行；
  后端仍兼容 `--password`。
- “记住密码”以明文保存在 `~/.config/scutclient/scutclient-gui.conf`（权限已设为 0600）。
- GUI 崩溃时后端会自行收到 SIGTERM 并发送 Logoff（后端读取 `SCUTCLIENT_PARENT_PID`，setcap 后同样有效）。
- 托盘在程序启动时检测一次；若开机自启时面板尚未就绪，本次运行将没有托盘图标。
