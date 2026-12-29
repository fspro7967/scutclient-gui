#!/usr/bin/env bash
# sim-env.sh — 在无 root 的 user+net(+mount) 命名空间里搭一个假的校园网，然后运行任意命令。
#
# 拓扑：
#   [本命名空间]  scut0 10.9.0.2/24  <== veth ==>  scutsrv 10.9.0.1/24  [嵌套 net 命名空间]
#                 (客户端 / 后端 / GUI)                  fake_server.py（802.1X + Dr.com UDP）
# 服务端放在嵌套的 net 命名空间里，这样 10.9.0.2 → 10.9.0.1 的 UDP 真正经过 veth，
# 而不是在同一命名空间里被路由到 lo。
set -euo pipefail

SELF="$(readlink -f "${BASH_SOURCE[0]}")"
TOOLS_DIR="$(dirname "$SELF")"

CLIENT_IF=scut0
SERVER_IF=scutsrv
CLIENT_IP=10.9.0.2/24
SERVER_IP=10.9.0.1/24

usage() {
    cat <<EOF
用法: $(basename "$0") [选项] -- <命令> [参数...]

在 \`unshare -Urnm\` 创建的隔离网络命名空间中搭建假认证环境（无需 root），然后运行命令。
命令看到的网卡: ${CLIENT_IF} (${CLIENT_IP})，认证/UDP 服务器: ${SERVER_IP%/*}。
命令以命名空间内的 uid 0 运行，拥有 CAP_NET_RAW，可直接运行真实后端 build/scutclient 或 GUI。

选项:
  --scenario S        服务端场景: success(默认) | bad_password | in_use | net_time |
                      no_response | flaky | link_down
  --username U        服务端接受的用户名（默认 test）
  --password P        服务端接受的密码（默认 test123）
  --message TEXT      上线后服务器推送的信息（默认 "欢迎使用校园网（模拟服务器）"）
  --server-log FILE   fake_server 日志写到 FILE（默认输出到 stderr）
  --quiet-server      不输出 fake_server 日志
  --no-sysfs          不在命名空间里重新挂载 /sys（默认会挂载，使 /sys/class/net 只显示 lo 和 ${CLIENT_IF}）
  -h, --help          显示本帮助

传给命令的环境变量:
  SCUT_SIM=1 SCUT_SIM_IFACE=${CLIENT_IF} SCUT_SIM_SERVER=${SERVER_IP%/*}
  SCUT_SIM_USERNAME / SCUT_SIM_PASSWORD（服务端配置的账号）

示例:
  $(basename "$0") -- build/scutclient --username test --password test123 \\
        --iface ${CLIENT_IF} --udp-server ${SERVER_IP%/*} --hostname sim
  $(basename "$0") --scenario bad_password -- build-gui-Debug/scutclient-gui
  $(basename "$0") -- bash          # 进去手动折腾（ip addr、tcpdump 等）

注意:
  * 后端会写 /tmp/scutclient.log；若该文件属于其他用户（例如之前以 root 运行过），
    脚本会在私有 mount 命名空间里用一个临时文件覆盖它（bind mount），避免后端每次启动报
    "Unable to open log file"（旧版后端在这种情况下 stdout 会完全没有输出）。
  * GUI: Wayland（\$XDG_RUNTIME_DIR 下的文件系统 socket）可直接使用；X11 的抽象 socket 不跨 net
    命名空间，libxcb 会自动回退到 /tmp/.X11-unix/X* 文件系统 socket，一般也可用。
    D-Bus 会话总线认证会因 uid 映射（命名空间内为 0）失败，托盘图标/通知可能不可用。
  * Ctrl-C / SIGTERM 会以 SIGTERM 转发给命令，命令退出后清理服务端与命名空间。
EOF
}

die() { echo "sim-env: $*" >&2; exit 2; }

SCENARIO=success
USERNAME=test
PASSWORD=test123
MESSAGE="欢迎使用校园网（模拟服务器）"
SERVER_LOG=""
QUIET_SERVER=0
MOUNT_SYSFS=1
INNER=0

if [[ "${1:-}" == "--__inner" ]]; then
    INNER=1
    shift
fi
ORIG_ARGS=("$@")

while [[ $# -gt 0 ]]; do
    case "$1" in
        --scenario) SCENARIO="${2:?--scenario 需要参数}"; shift 2 ;;
        --scenario=*) SCENARIO="${1#*=}"; shift ;;
        --username) USERNAME="${2:?}"; shift 2 ;;
        --password) PASSWORD="${2:?}"; shift 2 ;;
        --message) MESSAGE="${2-}"; shift 2 ;;
        --server-log) SERVER_LOG="${2:?}"; shift 2 ;;
        --quiet-server) QUIET_SERVER=1; shift ;;
        --no-sysfs) MOUNT_SYSFS=0; shift ;;
        -h|--help) usage; exit 0 ;;
        --) shift; break ;;
        *) die "未知选项: $1（命令请放在 -- 之后；--help 查看用法）" ;;
    esac
done
CMD=("$@")

case "$SCENARIO" in
    success|bad_password|in_use|net_time|no_response|flaky|link_down) ;;
    *) die "未知场景: $SCENARIO" ;;
esac
[[ ${#CMD[@]} -gt 0 ]] || die "缺少要运行的命令（写在 -- 之后），--help 查看用法"

# ------------------------------------------------------------------ outer: 进入命名空间
if [[ $INNER -eq 0 ]]; then
    for t in unshare ip python3; do
        command -v "$t" >/dev/null || die "缺少命令: $t"
    done
    [[ -f "$TOOLS_DIR/fake_server.py" ]] || die "找不到 $TOOLS_DIR/fake_server.py"
    if [[ -n "$SERVER_LOG" ]]; then
        # 在进入命名空间前解析为绝对路径并确保可写
        SERVER_LOG="$(readlink -f "$SERVER_LOG")"
        : > "$SERVER_LOG"
        for ((i = 0; i < ${#ORIG_ARGS[@]}; i++)); do
            if [[ "${ORIG_ARGS[$i]}" == "--server-log" ]]; then ORIG_ARGS[$((i + 1))]="$SERVER_LOG"; break; fi
        done
    fi
    if [[ -n "${DISPLAY:-}" && -z "${WAYLAND_DISPLAY:-}" ]]; then
        echo "sim-env: 提示: 使用 X11 (DISPLAY=$DISPLAY)；抽象 socket 在新 net 命名空间中不可用，将依赖 /tmp/.X11-unix 回退。" >&2
    fi
    # exec：保持同一 PID，信号直接到达内层脚本
    exec unshare --user --map-root-user --net --mount -- "$BASH" "$SELF" --__inner "${ORIG_ARGS[@]}"
fi

# ------------------------------------------------------------------ inner: 已在新命名空间中（uid 0）
WORK="$(mktemp -d "${TMPDIR:-/tmp}/scut-sim.XXXXXX")"
SRV_PID=""
CMD_PID=""
LOG_BIND=0

cleanup() {
    local rc=$?
    trap - EXIT INT TERM
    if [[ -n "$CMD_PID" ]] && kill -0 "$CMD_PID" 2>/dev/null; then
        kill -TERM "$CMD_PID" 2>/dev/null || true
        for _ in $(seq 30); do kill -0 "$CMD_PID" 2>/dev/null || break; sleep 0.1; done
        kill -KILL "$CMD_PID" 2>/dev/null || true
    fi
    if [[ -n "$SRV_PID" ]] && kill -0 "$SRV_PID" 2>/dev/null; then
        kill -TERM "$SRV_PID" 2>/dev/null || true
        wait "$SRV_PID" 2>/dev/null || true
    fi
    [[ $LOG_BIND -eq 1 ]] && umount /tmp/scutclient.log 2>/dev/null || true
    rm -rf "$WORK"
    exit "$rc"
}
trap cleanup EXIT

ip link set lo up

# 后端的 /tmp/scutclient.log 若不归当前用户所有，fopen 会失败（旧版后端会因此连 stdout 都不输出）
if [[ -e /tmp/scutclient.log && "$(stat -c %u /tmp/scutclient.log)" != "0" ]]; then
    : > "$WORK/scutclient.log"
    if mount --bind "$WORK/scutclient.log" /tmp/scutclient.log 2>/dev/null; then
        LOG_BIND=1
    else
        echo "sim-env: 警告: /tmp/scutclient.log 不属于当前用户且无法覆盖，后端将无法写日志文件（stdout 不受影响）" >&2
    fi
fi

# 服务端：在嵌套 net 命名空间中运行 fake_server.py（它会等待 scutsrv 出现后自行配置 IP 并 up）
SRV_ARGS=(--setup --iface "$SERVER_IF" --ip "$SERVER_IP" --scenario "$SCENARIO"
          --username "$USERNAME" --password "$PASSWORD" --message "$MESSAGE"
          --ready-file "$WORK/ready")
[[ $QUIET_SERVER -eq 1 ]] && SRV_ARGS+=(--quiet)
if [[ -n "$SERVER_LOG" ]]; then
    unshare --net -- python3 -u "$TOOLS_DIR/fake_server.py" "${SRV_ARGS[@]}" </dev/null 2>>"$SERVER_LOG" &
else
    unshare --net -- python3 -u "$TOOLS_DIR/fake_server.py" "${SRV_ARGS[@]}" </dev/null &
fi
SRV_PID=$!

# 等服务端进程真正进入新的 net 命名空间后再把 veth 对端移进去
MY_NS="$(readlink /proc/self/ns/net)"
for _ in $(seq 100); do
    kill -0 "$SRV_PID" 2>/dev/null || die "fake_server 启动失败"
    [[ "$(readlink "/proc/$SRV_PID/ns/net" 2>/dev/null || echo "$MY_NS")" != "$MY_NS" ]] && break
    sleep 0.05
done
[[ "$(readlink "/proc/$SRV_PID/ns/net")" != "$MY_NS" ]] || die "fake_server 未进入独立 net 命名空间"

ip link add "$CLIENT_IF" type veth peer name "$SERVER_IF" netns "$SRV_PID"
ip addr add "$CLIENT_IP" dev "$CLIENT_IF"
ip link set "$CLIENT_IF" up

for _ in $(seq 200); do
    [[ -s "$WORK/ready" ]] && break
    kill -0 "$SRV_PID" 2>/dev/null || die "fake_server 异常退出"
    sleep 0.05
done
[[ -s "$WORK/ready" ]] || die "fake_server 未就绪"

if [[ "$SCENARIO" != "link_down" ]]; then
    for _ in $(seq 100); do
        ip -o link show dev "$CLIENT_IF" | grep -q "state UP" && break
        sleep 0.05
    done
fi

if [[ $MOUNT_SYSFS -eq 1 ]]; then
    # 让 /sys/class/net 反映本命名空间（GUI 网卡列表等）；失败无所谓
    mount -t sysfs sysfs /sys 2>/dev/null || true
fi

export SCUT_SIM=1 SCUT_SIM_IFACE="$CLIENT_IF" SCUT_SIM_SERVER="${SERVER_IP%/*}"
export SCUT_SIM_USERNAME="$USERNAME" SCUT_SIM_PASSWORD="$PASSWORD"

# 命令放后台运行以便转发信号；显式 <&0 保留标准输入（否则非交互 shell 会重定向到 /dev/null）
forward() { [[ -n "$CMD_PID" ]] && kill -TERM "$CMD_PID" 2>/dev/null || true; }
trap forward INT TERM
"${CMD[@]}" <&0 &
CMD_PID=$!
RC=0
while true; do
    set +e
    wait "$CMD_PID"
    RC=$?
    set -e
    kill -0 "$CMD_PID" 2>/dev/null || break   # wait 被信号打断时继续等待
done
CMD_PID=""
exit "$RC"
