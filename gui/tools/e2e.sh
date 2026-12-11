#!/usr/bin/env bash
# e2e.sh — 端到端测试：真实后端 build/scutclient + fake_server.py，运行在 sim-env.sh 搭的命名空间里。
set -euo pipefail

SELF="$(readlink -f "${BASH_SOURCE[0]}")"
TOOLS_DIR="$(dirname "$SELF")"
ROOT="$(readlink -f "$TOOLS_DIR/../..")"
SIM="$TOOLS_DIR/sim-env.sh"

ALL_CASES="success bad_password wrong_password in_use no_response"

usage() {
    cat <<EOF
用法: $(basename "$0") [选项]

构建真实后端（cmake -S . -B build && cmake --build build），然后在 sim-env.sh 中逐个场景运行并断言输出。
全部通过返回 0，否则非零。总耗时约 45~60 秒（心跳周期 12 秒）。

选项:
  --cases "a b ..."   只跑指定用例（默认: $ALL_CASES）
  --backend PATH      使用指定后端（默认 $ROOT/build/scutclient；也可指向 mock_scutclient）
  --no-build          跳过构建
  --out DIR           保存日志的目录（默认临时目录，失败时保留）
  --keep              成功时也保留日志目录
  -h, --help          显示本帮助

用例:
  success         Server: Success. + 周期心跳 MISC_HEART_BEAT_04（>=2 次，含一次 alive heartbeat 往返）
                  + Server Information；随后 SIGTERM → Exiting... / Logged off. / 退出码 0
  bad_password    服务端场景 bad_password → Authentication failed: Username or password invalid. → Exit.
  wrong_password  服务端 success 场景但客户端密码错误（验证 MD5 校验真实生效）→ Authentication failed
  in_use          → Authentication failed: This account is in use.
  no_response     → Error! No Response / Retry in 1 secs.；SIGTERM 后退出码 0
EOF
}

CASES="$ALL_CASES"
BACKEND="$ROOT/build/scutclient"
BUILD=1
OUT=""
KEEP=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        --cases) CASES="${2:?}"; shift 2 ;;
        --backend) BACKEND="$(readlink -f "${2:?}")"; shift 2 ;;
        --no-build) BUILD=0; shift ;;
        --out) OUT="${2:?}"; shift 2 ;;
        --keep) KEEP=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "e2e: 未知选项 $1" >&2; usage >&2; exit 2 ;;
    esac
done

OUT_IS_TMP=0
if [[ -z "$OUT" ]]; then
    OUT="$(mktemp -d "${TMPDIR:-/tmp}/scut-e2e.XXXXXX")"
    OUT_IS_TMP=1
else
    mkdir -p "$OUT"; OUT="$(readlink -f "$OUT")"
fi

CHILD=""
cleanup() {
    local rc=$?
    trap - EXIT INT TERM
    if [[ -n "$CHILD" ]] && kill -0 "$CHILD" 2>/dev/null; then
        kill -TERM "$CHILD" 2>/dev/null || true
        wait "$CHILD" 2>/dev/null || true
    fi
    # 只删除脚本自己用 mktemp 建的目录；--out 指定的目录永远不删
    if [[ $rc -eq 0 && $KEEP -eq 0 && $OUT_IS_TMP -eq 1 ]]; then
        rm -rf "$OUT"
    else
        echo "e2e: 日志保留在 $OUT" >&2
    fi
    exit "$rc"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

if [[ $BUILD -eq 1 ]]; then
    echo "== 构建后端"
    (cd "$ROOT" && cmake -S . -B build >"$OUT/build.log" 2>&1 && cmake --build build >>"$OUT/build.log" 2>&1) \
        || { echo "构建失败，见 $OUT/build.log" >&2; tail -20 "$OUT/build.log" >&2; exit 1; }
fi
[[ -x "$BACKEND" ]] || { echo "e2e: 后端不存在或不可执行: $BACKEND" >&2; exit 1; }

# 在命名空间内执行的驱动脚本：启动后端，等待“完成条件”或超时，必要时 SIGTERM，记录退出码
# 参数: backend password outfile max_secs done_regex done_count
DRIVER='
backend=$1; password=$2; out=$3; max=$4; done_re=$5; done_n=$6
SCUTCLIENT_PASSWORD="$password" "$backend" --username test --iface scut0 --udp-server 10.9.0.1 --hostname e2e >"$out" 2>&1 &
pid=$!
# 被中断时把后端一起带走，避免孤儿进程占住命名空间并无限重试
trap "kill -TERM $pid 2>/dev/null; wait $pid 2>/dev/null; exit 143" TERM INT
end=$((SECONDS + max))
while kill -0 $pid 2>/dev/null && [ $SECONDS -lt $end ]; do
    if [ -n "$done_re" ] && [ "$(grep -cE "$done_re" "$out" 2>/dev/null || true)" -ge "$done_n" ]; then
        break
    fi
    sleep 0.2
done
if kill -0 $pid 2>/dev/null; then
    echo "#E2E: SIGTERM" >>"$out.meta"
    kill -TERM $pid
    for i in $(seq 50); do kill -0 $pid 2>/dev/null || break; sleep 0.1; done
    kill -0 $pid 2>/dev/null && { echo "#E2E: still alive after SIGTERM, SIGKILL" >>"$out.meta"; kill -KILL $pid; }
fi
wait $pid; echo "rc=$?" >>"$out.meta"
'

FAILED=0
PASSED=0

check() { # name file description regex [min_count]
    local name=$1 file=$2 desc=$3 re=$4 min=${5:-1} n
    n=$(grep -cE -- "$re" "$file" || true)
    if [[ $n -ge $min ]]; then
        printf '   ok   %s (%d)\n' "$desc" "$n"
    else
        printf '   FAIL %s: 期望 >= %d 次 /%s/，实际 %d\n' "$desc" "$min" "$re" "$n"
        CASE_OK=0
    fi
}
check_rc() { # file expected
    local rc
    rc=$(sed -n 's/^rc=//p' "$1.meta" | tail -1)
    if [[ "$rc" == "$2" ]]; then
        printf '   ok   退出码 %s\n' "$rc"
    else
        printf '   FAIL 退出码: 期望 %s，实际 %s\n' "$2" "${rc:-<none>}"
        CASE_OK=0
    fi
}

run_case() { # name scenario password max_secs done_regex done_count
    local name=$1 scenario=$2 password=$3 max=$4 re=$5 cnt=$6
    local out="$OUT/$name.out"
    : >"$out.meta"
    echo "== $name（服务端场景 $scenario）"
    local t0=$SECONDS
    "$SIM" --scenario "$scenario" --server-log "$OUT/$name.server.log" -- \
        bash -c "$DRIVER" _ "$BACKEND" "$password" "$out" "$max" "$re" "$cnt" &
    CHILD=$!
    wait "$CHILD" || echo "   (sim-env 退出码 $?)"
    CHILD=""
    echo "   用时 $((SECONDS - t0))s，输出 $(wc -l <"$out") 行"
}

for c in $CASES; do
    CASE_OK=1
    case "$c" in
        success)
            run_case success success test123 40 'MISC_HEART_BEAT_04' 2
            f="$OUT/success.out"
            check success "$f" "认证成功" '\]:\[Server: Success\.\]$'
            check success "$f" "Dr.com 心跳完成" 'Server: MISC_HEART_BEAT_04\. Waiting next heart beat cycle\.' 2
            check success "$f" "周期 alive heartbeat" 'Client: Send alive heartbeat\.'
            check success "$f" "服务器信息" 'Server: Server Information: '
            check success "$f" "SIGTERM → Exiting" '\]:\[Exiting\.\.\.\]$'
            if sed -n '/\]:\[Exiting\.\.\.\]$/,$p' "$f" | grep -qE '\]:\[Logged off\.\]$'; then
                echo "   ok   SIGTERM 之后 Logged off."
            else
                echo "   FAIL SIGTERM 之后没有 Logged off."; CASE_OK=0
            fi
            check_rc "$f" 0
            ;;
        bad_password)
            run_case bad_password bad_password test123 15 '' 0
            f="$OUT/bad_password.out"
            check "$c" "$f" "认证失败" 'Server: Authentication failed: Username or password invalid\.'
            check "$c" "$f" "Exit." '\]\[ERROR\]:\[Exit\.\]$'
            check_rc "$f" 0
            ;;
        wrong_password)
            run_case wrong_password success wrongpass 15 '' 0
            f="$OUT/wrong_password.out"
            check "$c" "$f" "认证失败" 'Server: Authentication failed: Username or password invalid\.'
            check_rc "$f" 0
            ;;
        in_use)
            run_case in_use in_use test123 15 '' 0
            f="$OUT/in_use.out"
            check "$c" "$f" "账号在用" 'Server: Authentication failed: This account is in use\.'
            check_rc "$f" 0
            ;;
        no_response)
            run_case no_response no_response test123 15 'Retry in 1 secs\.' 1
            f="$OUT/no_response.out"
            check "$c" "$f" "无响应" '\]:\[Error! No Response\]$'
            check "$c" "$f" "退避重试" 'Retry in 1 secs\.'
            check "$c" "$f" "Broadcast/Multcast 交替" 'Client: Broadcast Start\.'
            check_rc "$f" 0
            ;;
        *) echo "e2e: 未知用例 $c" >&2; exit 2 ;;
    esac
    if [[ $CASE_OK -eq 1 ]]; then
        PASSED=$((PASSED + 1)); echo "   PASS $c"
    else
        FAILED=$((FAILED + 1)); echo "   FAIL $c —— 后端输出 $OUT/$c.out，服务端日志 $OUT/$c.server.log"
        sed 's/^/      | /' "$OUT/$c.out" | tail -25
    fi
done

echo "== 结果: $PASSED 通过, $FAILED 失败"
[[ $FAILED -eq 0 ]]
