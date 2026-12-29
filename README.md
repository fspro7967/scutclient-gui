scutclient-gui
=================

华南理工大学 Dr.com(X) 校园网认证客户端（Linux 桌面版）。

本仓库 fork 自 [scutclient/scutclient](https://github.com/scutclient/scutclient)，在原 C 命令行客户端的基础上增加了
Qt 6 / QML 图形界面，并去掉了 OpenWrt 打包相关内容，专注于 Linux 桌面使用。

- `src/`：C 编写的认证后端 `scutclient`（802.1X + Dr.com UDP 心跳），可单独在命令行使用。
- `gui/`：图形前端 `scutclient-gui`，把后端作为子进程启动并解析其日志驱动界面；支持托盘、日志查看、
  自动识别网卡、点击连接时自动请求网络权限，默认把后端内嵌进单个可执行文件。详见 [gui/README.md](gui/README.md)。

# 起因

本人习惯Ubuntu+KDE主力。来到华工以后，发现官方提供的Linux客户端由于某些原因在KDE上无法运行，从而导致我无法使用有线网络，十分蛋疼。

翻了几天GitHub，终于找到个可以用的客户端。这个客户端的实现极其精简，amd64下编译后只有不到50k。在此十分佩服老一代学长的手搓工艺。

但是命令行终究不是很方便，再加上官方提供的客户端的上古UI也让人难以忍受，于是我决定借AI神力做一个新UI出来造福众生。

产出十分完美。不计依赖库的情况下，体积也比官方客户端要小（在此再度鞭尸DrCom）

# 安装

从 [Releases](https://github.com/fspro7967/scutclient-gui/releases/latest) 下载 `scutclient-gui-linux-amd64`。
发布版在 Ubuntu 26.04 上构建，需要 Qt ≥ 6.10；系统自带的 Qt 较旧时请自行[编译](#编译)。

先安装运行时依赖：

```bash
sudo apt install libqt6widgets6 libqt6quickcontrols2-6 qt6-svg-plugins \
  qml6-module-qtquick-controls qml6-module-qtquick-layouts qml6-module-qtquick-dialogs \
  qml6-module-qtquick-effects qml6-module-qtquick-shapes pkexec libcap2-bin
```

其中 `pkexec` 和 `libcap2-bin` 用于首次连接时授予网络权限。然后在下载目录里运行：

```bash
chmod +x scutclient-gui-linux-amd64
./scutclient-gui-linux-amd64
```

# 编译

除上面的运行时依赖外，还需要安装编译依赖（Qt ≥ 6.5）：

```bash
sudo apt install git build-essential cmake qt6-base-dev qt6-declarative-dev qt6-svg-dev
```

只编译命令行后端时，`git build-essential cmake` 就够了。

```bash
git clone https://github.com/fspro7967/scutclient-gui.git
cd scutclient-gui

# 命令行后端 → build/scutclient
cmake -S . -B build && cmake --build build

# 图形前端 → build-gui-Debug/scutclient-gui
cmake -S gui -B build-gui-Debug -DCMAKE_BUILD_TYPE=Debug && cmake --build build-gui-Debug -j2
ctest --test-dir build-gui-Debug
```

发布用的单文件版本（后端内嵌）：

```bash
cmake -S gui -B build-gui-Release -DCMAKE_BUILD_TYPE=Release && cmake --build build-gui-Release -j2
```

只需复制 `build-gui-Release/scutclient-gui`，目标机需装有[运行时依赖](#安装)，且 Qt 版本不低于编译时所用的版本。

# 使用

## 图形界面

```bash
build-gui-Debug/scutclient-gui
```

在设置页填写账号和密码，选择身份（本科生每天 0:00 自动断开、6:00 自动重连；研究生全天不断网）后点击连接。
网卡和系统里已保存的网络配置（静态 IP、DHCP、拨号）默认自动识别并启用，也可以在设置里分别关闭。后端需要 `CAP_NET_RAW` 才能收发 802.1X 报文，缺少时点击“连接”会弹出
管理员授权窗口（通过 `pkexec` 执行一次 `setcap`），通过后自动继续连接，之后即可以普通用户身份运行。关闭窗口默认最小化到托盘，
退出时会先发送 Logoff 下线。

## 命令行

```bash
scutclient --username <username> --password <password> [options...]
 -i, --iface <ifname> Interface to perform authentication.
 -n, --dns <dns> DNS server address to be sent to UDP server.
 -H, --hostname <hostname>
 -s, --udp-server <server>
 -c, --cli-version <client version>
 -T, --net-time <time> The time you are allowed to access internet. e.g. 6:10
 -h, --hash <hash> DrAuthSvr.dll hash value.
 -E, --online-hook <command> Command to be execute after EAP authentication success.
 -Q, --offline-hook <command> Command to be execute when you are forced offline at nignt.
 -D, --debug
 -o, --logoff
```

密码也可以通过环境变量 `SCUTCLIENT_PASSWORD` 传入，这样不会出现在 `ps` 可见的命令行里：

```bash
SCUTCLIENT_PASSWORD=<password> scutclient --username <username> --iface eth0
```

需要 root 权限，或先执行 `sudo setcap cap_net_raw,cap_net_admin=ep build/scutclient`。

# 致谢

认证后端来自 [scutclient/scutclient](https://github.com/scutclient/scutclient)，由 SCUT Router Group
开发和维护，感谢上游的[所有贡献者](https://github.com/scutclient/scutclient/graphs/contributors)。
本仓库的 git 历史保留了上游的全部提交。

上游项目的联系方式（华工路由器群）：

- SCUT Router Group (Audit) on QQ : [262939451](http://jq.qq.com/?_wv=1027&k=2EzygcA)
- SCUT Router Group on [Sina Weibo](http://weibo.com/u/5148048459)
- SCUT Router Podcast on [Telegram](https://t.me/joinchat/AAAAAERy9tE0gUvyTM_GrA)

图形界面相关的问题请在本仓库提 issue，不要打扰上游。

# License

[AGPLv3](https://www.gnu.org/licenses/agpl-3.0.html)

![](https://www.gnu.org/graphics/agplv3-155x51.png)
