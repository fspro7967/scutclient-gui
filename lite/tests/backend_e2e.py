#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""轻量版后端对假服务端的端到端测试。用法: backend_e2e.py <backend>（在 sim-env.sh 之外运行，无需 root）"""
import concurrent.futures
import pathlib
import struct
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
BACKEND = str(pathlib.Path(sys.argv[1]).resolve())
HEARTBEAT = b"Server: MISC_HEART_BEAT_04."


def params(password=b"test123"):
    return struct.pack("8s33s112s32s128s16s16s", b"SCUTLT1", b"test", password, b"e2e", b"scut0",
                       b"10.9.0.1", b"222.201.130.30")


def run(scenario, password, beats, limit, data=None):
    """等到 beats 次心跳后关闭 stdin；beats 为 0 时等进程自行退出"""
    p = subprocess.Popen([str(ROOT / "gui/tools/sim-env.sh"), "--scenario", scenario, "--quiet-server", "--", BACKEND],
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    p.stdin.write(params(password) if data is None else data)
    p.stdin.flush()
    if data is not None:
        p.stdin.close()
    out, seen, deadline = b"", 0, time.monotonic() + limit
    for line in p.stdout:
        out += line
        seen += HEARTBEAT in line
        if beats and seen == beats and not p.stdin.closed:
            p.stdin.close()
        if time.monotonic() > deadline:
            p.kill()
            return None, out
    return p.wait(timeout=10), out


CASES = {
    "success": (("success", b"test123", 2, 40), 0,
                [b"[Server: Success.]", b"Client: Send alive heartbeat.", b"[Exiting...]", b"[Logged off.]"]),
    "wrong_password": (("success", b"wrong", 0, 20), 1, [b"Authentication failed: Username or password invalid."]),
    "in_use": (("in_use", b"test123", 0, 20), 1, [b"Authentication failed: This account is in use."]),
    "no_response": (("no_response", b"test123", 0, 30), 1, [b"[Error! No Response]"]),
    "flaky": (("flaky", b"test123", 0, 60), 1, [b"[Client: No response to last heartbeat.]"]),
    "truncated": (("success", b"", 0, 20, b"SCUTLT1\0abc"), 2, [b"Invalid parameters."]),
}


def check(name):
    args, want_rc, want = CASES[name]
    rc, out = run(*args)
    missing = [w for w in want if w not in out]
    # 只认证一次：不能自行重试，也不能把密码写进日志
    bad = [w for w in (b"Restart authentication", b"Retry in", args[1] or b"\xff\xff") if w in out]
    ok = rc == want_rc and not missing and not bad
    if not ok:
        sys.stderr.write(out.decode("utf-8", "replace")[-3000:])
    print(f"{'ok  ' if ok else 'FAIL'} {name}: rc={rc} missing={missing} unexpected={bad}", flush=True)
    return ok


with concurrent.futures.ThreadPoolExecutor() as pool:
    sys.exit(0 if all(list(pool.map(check, CASES))) else 1)
