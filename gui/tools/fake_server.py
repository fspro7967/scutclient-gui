#!/usr/bin/env python3
"""fake_server.py — 假的 802.1X(EAP-MD5) 交换机 + Dr.com UDP 认证服务器。

仅用 Python 标准库，用于在 sim-env.sh 搭建的网络命名空间中与真实 scutclient 后端对测。
需要 CAP_NET_RAW/CAP_NET_ADMIN（在 `unshare -Urn` 的命名空间中以“root”运行即可）。

802.1X（AF_PACKET, ETH_P_PAE=0x888e，绑定到 --iface）：
  EAPOL-Start          → EAP Request/Identity
  Response/Identity    → EAP Request/MD5-Challenge（16 字节随机 challenge）
  Response/MD5         → 校验 MD5(id + password + challenge)：
                           对 → EAP Success
                           错 → Request/Notification "userid error3" → EAP Failure
  EAPOL-Logoff         → EAP Failure
Dr.com UDP（--ip 的地址，端口 61440）：
  07 .. .. .. 01 START_ALIVE   → 07 id 10 00 02 ...（[8..11] challenge）
  07 .. .. .. 03 MISC_INFO     → 07 id 30 00 04 ...（[16..31] tail）
  07 .. .. .. 0b/01            → 0b/02（[16..19] flux）
  07 .. .. .. 0b/03            → 0b/04；会话中第一次 0b/04 之后再发一个 4d 38 服务器信息包
  ff ...（alive heartbeat）    → 07 id 10 00 02 ...（RESPONSE_FOR_ALIVE）

场景（--scenario）：
  success       正常
  bad_password  MD5 总是判错（Notification "userid error3" + Failure）
  in_use        Notification "In use" + Failure
  net_time      Notification "Authentication Fail ErrCode=16" + Failure（不允许上网时段）
  no_response   什么都不回
  flaky         每个会话的第 --flaky-after 次 alive heartbeat 不回应（客户端会重拨）
  link_down     不把服务端网卡 up（客户端看到 link down），其余同 no_response
日志打印到 stderr。
"""

import argparse
import ctypes
import hashlib
import os
import select
import signal
import socket
import struct
import subprocess
import sys
import time

ETH_P_PAE = 0x888E
PACKET_OUTGOING = 4
SIOCGIFHWADDR = 0x8927
DRCOM_PORT = 61440

EAP_REQUEST, EAP_RESPONSE, EAP_SUCCESS, EAP_FAILURE = 1, 2, 3, 4
EAP_TYPE_IDENTITY, EAP_TYPE_NOTIFICATION, EAP_TYPE_MD5 = 1, 2, 4
EAPOL_EAP, EAPOL_START, EAPOL_LOGOFF = 0, 1, 2

SCENARIOS = ("success", "bad_password", "in_use", "net_time", "no_response", "flaky", "link_down")

QUIET = False


def log(msg):
    if not QUIET:
        sys.stderr.write("[fake-server %s] %s\n" % (time.strftime("%H:%M:%S"), msg))
        sys.stderr.flush()


def mac_str(b):
    return ":".join("%02x" % x for x in b)


def set_pdeathsig():
    """父进程（sim-env.sh）退出时自动收到 SIGTERM，避免遗留进程把命名空间钉住。"""
    try:
        libc = ctypes.CDLL(None, use_errno=True)
        libc.prctl(1, signal.SIGTERM)  # PR_SET_PDEATHSIG
    except Exception:
        pass


def wait_iface(name, timeout):
    deadline = time.monotonic() + timeout
    while True:
        try:
            return socket.if_nametoindex(name)
        except OSError:
            if time.monotonic() > deadline:
                raise SystemExit("fake_server: interface %s did not appear within %ss" % (name, timeout))
            time.sleep(0.05)


def run(cmd):
    subprocess.run(cmd, check=True)


def get_hwaddr(sock, ifname):
    import fcntl
    ifreq = struct.pack("256s", ifname.encode()[:15])
    res = fcntl.ioctl(sock.fileno(), SIOCGIFHWADDR, ifreq)
    return res[18:24]


class Session:
    """每个客户端 MAC 一份 EAP/Dr.com 状态。"""

    def __init__(self):
        self.eap_id = 0
        self.challenge = b""
        self.challenge_id = 0
        self.username = b""
        self.info_sent = False
        self.alive_count = 0
        self.flaked = False


class FakeServer:
    def __init__(self, args):
        self.args = args
        self.scenario = args.scenario
        self.password = args.password.encode()
        self.username = args.username.encode()
        self.sessions = {}
        self.udp_id = 0
        self.udp_client_session = None  # 当前在线的 Session（Dr.com 阶段）

        self.psock = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(ETH_P_PAE))
        self.psock.bind((args.iface, ETH_P_PAE))
        self.mac = get_hwaddr(self.psock, args.iface)

        self.usock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.usock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.usock.bind(("0.0.0.0", DRCOM_PORT))  # 网卡可能是 down 的(link_down)，绑定通配地址
        log("listening: 802.1X on %s (%s), Dr.com UDP on %s:%d, scenario=%s, user=%s"
            % (args.iface, mac_str(self.mac), args.ip.split("/")[0], DRCOM_PORT, self.scenario,
               args.username))

    @property
    def silent(self):
        return self.scenario in ("no_response", "link_down")

    # ------------------------------------------------------------ 802.1X
    def send_eap(self, dst, code, eap_id, eap_type=None, data=b""):
        if eap_type is None:
            eap = struct.pack("!BBH", code, eap_id, 4)
        else:
            eap = struct.pack("!BBHB", code, eap_id, 5 + len(data), eap_type) + data
        frame = dst + self.mac + struct.pack("!H", ETH_P_PAE) + struct.pack("!BBH", 1, EAPOL_EAP, len(eap)) + eap
        if len(frame) < 60:
            frame += b"\x00" * (60 - len(frame))
        self.psock.send(frame)

    def next_id(self, sess):
        sess.eap_id = (sess.eap_id + 1) & 0xFF
        return sess.eap_id

    def fail(self, src, sess, notification):
        if notification:
            log("-> Request/Notification %r" % notification)
            self.send_eap(src, EAP_REQUEST, self.next_id(sess), EAP_TYPE_NOTIFICATION, notification.encode())
        log("-> EAP Failure")
        self.send_eap(src, EAP_FAILURE, self.next_id(sess))

    def handle_8021x(self, frame):
        if len(frame) < 18:
            return
        dst, src = frame[0:6], frame[6:12]
        if src == self.mac:
            return
        eapol_type = frame[15]
        sess = self.sessions.setdefault(src, Session())
        if eapol_type == EAPOL_START:
            log("<- EAPOL-Start from %s (dst %s)" % (mac_str(src), mac_str(dst)))
            if self.silent:
                return
            self.sessions[src] = sess = Session()
            log("-> Request/Identity")
            self.send_eap(src, EAP_REQUEST, self.next_id(sess), EAP_TYPE_IDENTITY)
        elif eapol_type == EAPOL_LOGOFF:
            log("<- EAPOL-Logoff from %s" % mac_str(src))
            if self.silent:
                return
            if self.udp_client_session is sess:
                self.udp_client_session = None
            log("-> EAP Failure")
            self.send_eap(src, EAP_FAILURE, self.next_id(sess))
        elif eapol_type == EAPOL_EAP and len(frame) >= 23:
            code, eap_id, _eap_len, eap_type = struct.unpack("!BBHB", frame[18:23])
            if code != EAP_RESPONSE:
                return
            if self.silent:
                log("<- EAP Response type %d (ignored, silent scenario)" % eap_type)
                return
            if eap_type == EAP_TYPE_IDENTITY:
                sess.username = frame[23:].split(b"\x00", 1)[0]
                log("<- Response/Identity user=%r" % sess.username.decode(errors="replace"))
                sess.challenge = os.urandom(16)
                sess.challenge_id = self.next_id(sess)
                log("-> Request/MD5-Challenge id=%d" % sess.challenge_id)
                self.send_eap(src, EAP_REQUEST, sess.challenge_id, EAP_TYPE_MD5, b"\x10" + sess.challenge)
            elif eap_type == EAP_TYPE_MD5:
                digest = frame[24:40]
                user = frame[40:].split(b"\x00", 1)[0]
                expected = hashlib.md5(bytes([sess.challenge_id]) + self.password + sess.challenge).digest()
                ok = (eap_id == sess.challenge_id and digest == expected and user == self.username)
                log("<- Response/MD5 user=%r id=%d digest %s" % (user.decode(errors="replace"), eap_id,
                                                                 "OK" if ok else "MISMATCH"))
                if self.scenario == "in_use":
                    self.fail(src, sess, "In use")
                elif self.scenario == "net_time":
                    self.fail(src, sess, "Authentication Fail ErrCode=16")
                elif self.scenario == "bad_password" or not ok:
                    self.fail(src, sess, "userid error3")
                else:
                    log("-> EAP Success")
                    self.send_eap(src, EAP_SUCCESS, self.next_id(sess))
                    self.udp_client_session = sess
            else:
                log("<- EAP Response type %d (unhandled)" % eap_type)

    # ------------------------------------------------------------ Dr.com UDP
    def udp_send(self, addr, data):
        self.usock.sendto(data, addr)

    def drcom_pkt(self, length, head):
        p = bytearray(length)
        p[0:len(head)] = head
        return p

    def response_for_alive(self):
        self.udp_id = (self.udp_id + 1) & 0xFF
        p = self.drcom_pkt(16, bytes([0x07, self.udp_id, 0x10, 0x00, 0x02]))
        p[8:12] = os.urandom(4)
        return bytes(p)

    def handle_udp(self, data, addr):
        if not data:
            return
        sess = self.udp_client_session
        if self.silent:
            log("<- UDP %d bytes from %s (ignored, silent scenario)" % (len(data), addr[0]))
            return
        if sess is None:
            sess = Session()  # 未认证的 UDP 也照样回，方便调试
        if data[0] == 0xFF:
            sess.alive_count += 1
            log("<- alive heartbeat #%d" % sess.alive_count)
            if (self.scenario == "flaky" and not sess.flaked and sess.alive_count >= self.args.flaky_after):
                sess.flaked = True
                log("   (flaky) dropping this heartbeat")
                return
            log("-> MISC_RESPONSE_FOR_ALIVE")
            self.udp_send(addr, self.response_for_alive())
            return
        if data[0] != 0x07 or len(data) < 5:
            log("<- UDP unknown packet %s" % data[:8].hex())
            return
        t = data[4]
        if t == 0x01:
            log("<- MISC_START_ALIVE")
            log("-> MISC_RESPONSE_FOR_ALIVE")
            self.udp_send(addr, self.response_for_alive())
        elif t == 0x03:
            log("<- MISC_INFO (%d bytes)" % len(data))
            p = self.drcom_pkt(48, bytes([0x07, data[1], 0x30, 0x00, 0x04]))
            p[16:32] = os.urandom(16)
            log("-> MISC_RESPONSE_INFO")
            self.udp_send(addr, bytes(p))
        elif t == 0x0B and len(data) >= 6:
            sub = data[5]
            if sub == 0x01:
                log("<- MISC_HEART_BEAT_01")
                p = self.drcom_pkt(40, bytes([0x07, data[1], 0x28, 0x00, 0x0B, 0x02, 0xDC, 0x02]))
                p[16:20] = os.urandom(4)
                log("-> MISC_HEART_BEAT_02")
                self.udp_send(addr, bytes(p))
            elif sub == 0x03:
                log("<- MISC_HEART_BEAT_03")
                p = self.drcom_pkt(40, bytes([0x07, data[1], 0x28, 0x00, 0x0B, 0x04, 0xDC, 0x02]))
                log("-> MISC_HEART_BEAT_04")
                self.udp_send(addr, bytes(p))
                if not sess.info_sent and self.args.message:
                    sess.info_sent = True
                    text = self.args.message.encode("utf-8") + b"\x00"
                    p = bytes([0x4D, 0x38, len(text) & 0xFF, 0x00]) + text
                    log("-> server information %r" % self.args.message)
                    self.udp_send(addr, p)
            else:
                log("<- MISC_HEART_BEAT sub-type 0x%02x (unhandled)" % sub)
        else:
            log("<- Dr.com type 0x%02x (unhandled)" % t)

    # ------------------------------------------------------------ main loop
    def serve(self):
        while True:
            r, _, _ = select.select([self.psock, self.usock], [], [])
            if self.psock in r:
                try:
                    frame, addr = self.psock.recvfrom(2048)
                except OSError as e:  # 例如网卡 down 时的 ENETDOWN（一次性的 socket 错误）
                    log("802.1X socket error: %s" % e)
                    time.sleep(0.1)
                else:
                    if addr[2] != PACKET_OUTGOING:
                        self.handle_8021x(frame)
            if self.usock in r:
                try:
                    data, addr = self.usock.recvfrom(2048)
                except OSError as e:
                    log("UDP socket error: %s" % e)
                    time.sleep(0.1)
                else:
                    self.handle_udp(data, addr)


def main():
    global QUIET
    ap = argparse.ArgumentParser(description="Fake 802.1X + Dr.com UDP server for scutclient testing")
    ap.add_argument("--iface", default="scutsrv", help="server-side interface (default scutsrv)")
    ap.add_argument("--ip", default="10.9.0.1/24", help="server IP/prefix (default 10.9.0.1/24)")
    ap.add_argument("--scenario", default="success", choices=SCENARIOS)
    ap.add_argument("--username", default="test")
    ap.add_argument("--password", default="test123")
    ap.add_argument("--message", default="欢迎使用校园网（模拟服务器）",
                    help="server information text sent after going online ('' to disable)")
    ap.add_argument("--flaky-after", type=int, default=2,
                    help="flaky: drop the N-th alive heartbeat of each session (default 2)")
    ap.add_argument("--setup", action="store_true",
                    help="wait for --iface to appear, then assign --ip and bring it (and lo) up with `ip`")
    ap.add_argument("--wait-timeout", type=float, default=10.0)
    ap.add_argument("--ready-file", help="touch this file once sockets are ready")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()
    QUIET = args.quiet

    set_pdeathsig()
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))

    if args.setup:
        wait_iface(args.iface, args.wait_timeout)
        run(["ip", "link", "set", "lo", "up"])
        run(["ip", "addr", "add", args.ip, "dev", args.iface])
        if args.scenario != "link_down":
            run(["ip", "link", "set", args.iface, "up"])
        else:
            log("link_down scenario: leaving %s down" % args.iface)

    server = FakeServer(args)
    if args.ready_file:
        with open(args.ready_file, "w") as f:
            f.write(str(os.getpid()))
    try:
        server.serve()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
