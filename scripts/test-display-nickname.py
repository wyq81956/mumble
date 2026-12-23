#!/usr/bin/env python3
"""Regression test for UserState.display_nickname (default field 1001).

Stdlib-only (Python 3.11+). Starts an isolated local mumble-server on 127.0.0.1 (random free port,
fresh SQLite DB, temporary certificates), tests two TLS clients, and cleans up only its own child
process and temporary directory.

Example:
    python scripts/test-display-nickname.py --server build/src/murmur/mumble-server.exe \
        --openssl "C:/Program Files/Git/usr/bin/openssl.exe"
"""
from __future__ import annotations
import argparse, os, shutil, socket, ssl, struct, subprocess, sys, tempfile, threading, time, traceback
from contextlib import suppress
from pathlib import Path

if sys.version_info < (3, 11): raise SystemExit("This script requires Python 3.11+")
VERSION, AUTHENTICATE, PING, REJECT, SERVER_SYNC, USER_REMOVE, USER_STATE, PERMISSION_DENIED = 0, 2, 3, 4, 5, 8, 9, 12
MAX_FRAME, U_NAME, V_NAME, NICK1 = 0x7FFFFF, "NickUserA", "NickUserB", "CoolNick_42"
Fields = dict[int, list[int | bytes]]
Event = tuple[int, Fields]

class TestFailure(Exception): pass

def enc_varint(v: int) -> bytes:
    if not 0 <= v < (1 << 64): raise ValueError(f"varint out of range: {v}")
    out = bytearray()
    while v >= 0x80: out.append((v & 0x7F) | 0x80); v >>= 7
    return bytes(out) + bytes([v])
def dec_varint(data: bytes, pos: int):
    res = shift = 0
    while shift < 70:
        if pos >= len(data): raise ValueError("truncated varint")
        b, pos = data[pos], pos + 1
        res |= (b & 0x7F) << shift
        if not b & 0x80: return res, pos
        shift += 7
    raise ValueError("varint too long")
def parse_pb(data: bytes) -> Fields:
    fields, pos = {}, 0
    while pos < len(data):
        tag, pos = dec_varint(data, pos)
        num, wire = tag >> 3, tag & 7
        if num == 0: raise ValueError("field number 0")
        if wire == 0: val, pos = dec_varint(data, pos)
        elif wire in (1, 2, 5):
            if wire == 2: size, pos = dec_varint(data, pos)
            else: size = 8 if wire == 1 else 4
            if pos + size > len(data): raise ValueError("truncated field")
            val = data[pos:pos + size] if wire == 2 else struct.unpack_from("<Q" if wire == 1 else "<I", data, pos)[0]
            pos += size
        else: raise ValueError(f"unsupported wire type {wire}")
        fields.setdefault(num, []).append(val)
    return fields

def pb_varint(n, v): return enc_varint(n << 3) + enc_varint(v)
def pb_str(n, v): b = v.encode("utf-8"); return enc_varint(n << 3 | 2) + enc_varint(len(b)) + b
def ival(f, n, d=None): return int(f[n][-1]) if n in f else d
def sval(f, n, d=None): v = f[n][-1] if n in f else None; return v.decode("utf-8", "replace") if isinstance(v, bytes) else d
def nick_of(f, nf): return sval(f, nf, "") or ""
def fmt_state(f, nf): return f"session={ival(f, 1)}, name={sval(f, 3)!r}, uid={ival(f, 4)}, has_nick={nf in f}, nick={nick_of(f, nf)[:40]!r}"
def fmt_events(ev, nf): return "[" + ", ".join(f"UserState({fmt_state(f, nf)})" if t == USER_STATE else f"type={t}" for t, f in ev[-10:]) + "]"

class Client:
    def __init__(self, port, cert, key, username, label, nf):
        self.addr, self.cert, self.key, self.nf = ("127.0.0.1", port), cert, key, nf
        self.username, self.label, self.profile = username, label, {}
        self.sock, self.thread, self.events = None, None, []
        self.cv, self.closed, self.closing = threading.Condition(), False, False
        self.close_reason, self.last_sent = "", 0.0
        self.session = self.user_id = None
    def _read(self):
        def rx(n):
            buf = bytearray()
            while len(buf) < n:
                chunk = self.sock.recv(n - len(buf))
                if not chunk: raise EOFError("peer closed connection")
                buf += chunk
            return bytes(buf)
        try:
            while True:
                mtype, size = struct.unpack("!HI", rx(6))
                if size > MAX_FRAME: raise ValueError(f"oversized frame {size}")
                body = rx(size)
                try: f = parse_pb(body)
                except ValueError: f = {}
                with self.cv: self.events.append((mtype, f)); self.cv.notify_all()
        except Exception as exc:
            with self.cv:
                self.closed, self.close_reason = True, "local close" if self.closing else f"{type(exc).__name__}: {exc}"
                self.cv.notify_all()
    def send(self, mtype, payload):
        if self.sock is None or (self.closed and not self.closing): raise TestFailure(f"{self.label}: closed, cannot send {mtype}")
        self.sock.sendall(struct.pack("!HI", mtype, len(payload)) + payload)
        self.last_sent = time.monotonic()
    def keepalive(self):
        if not self.closed and time.monotonic() - self.last_sent > 8.0:
            with suppress(OSError, TestFailure): self.send(PING, pb_varint(1, time.time_ns() // 1_000_000))
    def close(self):
        self.closing = True
        if self.sock is not None:
            with suppress(OSError): self.sock.shutdown(socket.SHUT_RDWR)
            with suppress(OSError): self.sock.close()
        if self.thread and self.thread is not threading.current_thread(): self.thread.join(timeout=3)
        with self.cv: self.cv.notify_all()
    def cursor(self): return len(self.events)
    def since(self, cur): return list(self.events[cur:])
    def wait(self, pred, timeout, since=0, desc="message"):
        deadline, idx = time.monotonic() + timeout, since
        while True:
            with self.cv:
                while idx < len(self.events):
                    t, f = self.events[idx]
                    idx += 1
                    if t == REJECT: raise TestFailure(f"{self.label}: Reject type={ival(f, 1, 0)} reason={sval(f, 2, '')!r}")
                    if pred(t, f): return f
                if self.closed and not self.closing: raise TestFailure(f"{self.label}: closed ({self.close_reason}) waiting for {desc}; recent={fmt_events(self.events, self.nf)}")
                rem = deadline - time.monotonic()
                if rem <= 0: raise TestFailure(f"{self.label}: timeout ({timeout:.1f}s) waiting for {desc}; recent={fmt_events(self.events, self.nf)}")
                self.cv.wait(min(rem, 0.25))
            self.keepalive()
    def auth(self, timeout):
        raw = socket.create_connection(self.addr, timeout=timeout)
        raw.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        ctx.check_hostname, ctx.verify_mode, ctx.minimum_version = False, ssl.CERT_NONE, ssl.TLSVersion.TLSv1_2
        ctx.load_cert_chain(str(self.cert), str(self.key))
        try: self.sock = ctx.wrap_socket(raw, server_hostname="127.0.0.1")
        except Exception: raw.close(); raise
        self.sock.settimeout(None)
        self.last_sent = time.monotonic()
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.thread.start()
        vf = self.wait(lambda t, f: t == VERSION, timeout, desc="server Version")
        ver = b"".join(pb_varint(n, ival(vf, n, 0)) for n in (5, 1) if n in vf) or pb_varint(5, (1 << 48) | (4 << 32))
        self.send(VERSION, ver + pb_str(2, "display-nickname-regression"))
        self.send(AUTHENTICATE, pb_str(1, self.username))
        sync = self.wait(lambda t, f: t == SERVER_SYNC and 1 in f, timeout, desc="ServerSync")
        self.session = ival(sync, 1)
        self.profile = self.wait(lambda t, f: t == USER_STATE and ival(f, 1) == self.session and sval(f, 3) == self.username, timeout, desc=f"self profile ({self.username})")
        self.user_id = ival(self.profile, 4)

class Env:
    def __init__(self, args, exe, openssl, tmp):
        self.args, self.exe, self.openssl, self.tmp = args, exe, openssl, tmp
        self.port, self.nf = free_port(), args.field_number
        self.proc, self.log_file, self.clients, self.last_sent = None, None, [], {}
    def log_tail(self, limit=12000):
        parts = [f"--- {n} ---\n" + (self.tmp / n).read_bytes()[-limit:].decode("utf-8", "replace").strip() for n in ("murmur.log", "console.log") if (self.tmp / n).exists()]
        return "\n".join(parts) or "(no server logs)"
    def check_server(self):
        if self.proc and self.proc.poll() is not None: raise TestFailure(f"mumble-server exited with code {self.proc.returncode}\n{self.log_tail()}")
    def sleep(self, seconds):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            self.check_server()
            for c in self.clients: c.keepalive()
            time.sleep(min(0.2, max(0.0, end - time.monotonic())))
    def close(self):
        for c in self.clients: c.close()
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            try: self.proc.wait(timeout=10)
            except subprocess.TimeoutExpired: self.proc.kill(); self.proc.wait(timeout=10)
        if self.log_file: self.log_file.close()

def resolve_openssl(value):
    if value:
        p = Path(value).expanduser()
        cands = [str(p / "openssl.exe"), str(p / "usr/bin/openssl.exe")] if p.is_dir() else [str(p)]
        cands.append(shutil.which(str(value)))
    else:
        pf = Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "Git"
        cands = [shutil.which("openssl"), str(pf / "usr/bin/openssl.exe"), str(pf / "bin/openssl.exe")]
    for cand in filter(None, cands):
        exe = str(cand) if Path(cand).is_file() else shutil.which(cand)
        try:
            if exe and subprocess.run([exe, "version"], capture_output=True, timeout=15).returncode == 0: return exe
        except (OSError, subprocess.SubprocessError): pass
    raise TestFailure(f"openssl executable not found or not runnable; tried: {cands}")
def make_cert(openssl, work, stem, cn, eku, san):
    key, crt = work / f"{stem}.key", work / f"{stem}.crt"
    res = subprocess.run([openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-subj", f"/CN={cn}",
                          "-addext", f"extendedKeyUsage={eku}", "-addext", f"subjectAltName={san}",
                          "-keyout", str(key), "-out", str(crt), "-days", "2"], capture_output=True, text=True, timeout=30)
    if res.returncode != 0 or not key.is_file() or not crt.is_file(): raise TestFailure(f"openssl failed for {stem}:\n{res.stderr}\n{res.stdout}")
    return crt, key
def free_port():
    for _ in range(50):
        with socket.socket() as tcp:
            tcp.bind(("127.0.0.1", 0))
            try:
                with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp: udp.bind(("127.0.0.1", tcp.getsockname()[1]))
                return tcp.getsockname()[1]
            except OSError: continue
    raise TestFailure("could not find a free TCP+UDP port on 127.0.0.1")
def start_server(env, sc, sk):
    ini = env.tmp / "murmur.ini"
    ini.write_text("\n".join([
        "host=127.0.0.1", f"port={env.port}", f'database="{(env.tmp / "fresh.sqlite").as_posix()}"', "dbDriver=sqlite",
        "sqlite_wal=0", "serverpassword=", "users=50", "certrequired=true", "bonjour=false", "ice=", "icesecret=",
        "logsys=", f'logfile="{(env.tmp / "murmur.log").as_posix()}"', 'welcometext="display nickname regression test"',
        "registername=", "registerpassword=", "registerhostname=", "registerlocation=", "registerurl=",
        f'sslCert="{sc.as_posix()}"', f'sslKey="{sk.as_posix()}"']) + "\n", encoding="utf-8")
    env.log_file = open(env.tmp / "console.log", "wb")
    env.proc = subprocess.Popen([str(env.exe), "--ini", str(ini)], cwd=str(env.tmp), stdin=subprocess.DEVNULL, stdout=env.log_file, stderr=subprocess.STDOUT)
def connect_client(env, cert, key, user, label, startup=False):
    budget = env.args.startup_timeout if startup else env.args.timeout
    deadline = time.monotonic() + budget
    while True:
        env.check_server()
        c = Client(env.port, cert, key, user, label, env.nf)
        try:
            c.auth(env.args.timeout)
            env.clients.append(c)
            return c
        except TestFailure:
            c.close(); raise
        except OSError as exc:
            c.close()
            if time.monotonic() >= deadline: raise TestFailure(f"{label}: TLS connect failed within {budget:.0f}s: {exc}") from exc
            time.sleep(0.25)
def send_state(env, c, session, nick=None, extra=b""):
    wait = env.last_sent.get(c, 0.0) + env.args.user_state_interval - time.monotonic()
    if wait > 0: env.sleep(wait)
    c.send(USER_STATE, pb_varint(1, session) + extra + (pb_str(env.nf, nick) if nick is not None else b""))
    env.last_sent[c] = time.monotonic()
def reconnect(env, old, obs, cert, key, user, label):
    old_session, ocur = old.session, obs.cursor()
    old.close()
    if not obs.closed and old_session is not None:
        try: obs.wait(lambda t, f: t == USER_REMOVE and ival(f, 1) == old_session, 3.0, since=ocur, desc=f"UserRemove({old_session})")
        except TestFailure:
            if obs.closed: raise TestFailure(f"{obs.label} closed unexpectedly while reconnecting {label}")
    return connect_client(env, cert, key, user, label)
def wait_state(c, session, timeout, since=0, nick=None):
    pred = (lambda t, f: t == USER_STATE and ival(f, 1) == session and 3 in f) if nick is None else (
        lambda t, f: t == USER_STATE and ival(f, 1) == session and c.nf in f and nick_of(f, c.nf) == nick)
    return c.wait(pred, timeout, since=since, desc=f"UserState(session={session}, nick={nick!r})")
def expect_denied(env, sender, targets, session, nick, desc):
    curs = {c: c.cursor() for c in targets}
    send_state(env, sender, session, nick)
    env.sleep(env.args.quiet_window)
    for ob in targets:
        ev = ob.since(curs[ob])
        bad = [f for t, f in ev if t == USER_STATE and ival(f, 1) == session and env.nf in f and nick_of(f, env.nf) == nick]
        if bad: raise TestFailure(f"{desc}: {ob.label} got forbidden {fmt_state(bad[-1], env.nf)}; recent={fmt_events(ev, env.nf)}")
    if not any(t == PERMISSION_DENIED for t, _ in sender.since(curs[sender])):
        raise TestFailure(f"{desc}: not answered with PermissionDenied to {sender.label}")

def run_tests(env):
    c1, k1 = make_cert(env.openssl, env.tmp, "client1", "display-test-client1", "clientAuth", "DNS:client1")
    c2, k2 = make_cert(env.openssl, env.tmp, "client2", "display-test-client2", "clientAuth", "DNS:client2")
    sc, sk = make_cert(env.openssl, env.tmp, "server", "localhost", "serverAuth", "IP:127.0.0.1,DNS:localhost")
    start_server(env, sc, sk)
    timeout, nf = env.args.timeout, env.nf
    ok = lambda msg: print(f"[ok] {msg}", flush=True)
    def check_names():
        for cl in env.clients:
            bad = [f for t, f in cl.since(0) if t == USER_STATE and sval(f, 3) not in (None, U_NAME, V_NAME)]
            if bad: raise TestFailure(f"{cl.label}: username changed: {fmt_state(bad[0], nf)}")
    def check_profile(c, uid, nick):
        if c.user_id != uid or nf not in c.profile or nick_of(c.profile, nf) != nick: raise TestFailure(f"{c.label}: expected uid={uid}, nick={nick!r}; profile {fmt_state(c.profile, nf)}")

    # 1. Unregistered user cannot set display nickname.
    u = connect_client(env, c1, k1, U_NAME, "U(initial)", startup=True)
    v = connect_client(env, c2, k2, V_NAME, "V(observer)")
    if u.user_id is not None or v.user_id is not None: raise TestFailure("fresh certs unexpectedly started registered")
    expect_denied(env, u, [u, v], u.session, "UnregNick", "unregistered self change")
    v = reconnect(env, v, u, c2, k2, V_NAME, "V(after-unreg)")
    if nick_of(wait_state(v, u.session, timeout), nf) != "": raise TestFailure("unregistered attempt changed U's nickname")
    ok("unregistered user cannot set display nickname")
    # 2. Self-registration succeeds and receives explicit empty nickname.
    uc, vc = u.cursor(), v.cursor()
    send_state(env, u, u.session, extra=pb_varint(4, 0))
    reg = u.wait(lambda t, f: t == USER_STATE and ival(f, 1) == u.session and ival(f, 4, 0) > 0, timeout, since=uc, desc="U registration user_id")
    uid = u.user_id = ival(reg, 4)
    vreg = v.wait(lambda t, f: t == USER_STATE and ival(f, 1) == u.session and ival(f, 4) == uid, timeout, since=vc, desc="U registration broadcast to V")
    if not all(nf in f and nick_of(f, nf) == "" for f in (reg, vreg)): raise TestFailure(f"registration lacks explicit empty nickname: {fmt_state(reg, nf)}")
    env.sleep(0.4)
    bad = [f for cl, cur in ((u, uc), (v, vc)) for t, f in cl.since(cur) if t == USER_STATE and ival(f, 1) == u.session and nick_of(f, nf) != ""]
    if bad: raise TestFailure(f"non-empty nick after registration: {fmt_state(bad[0], nf)}")
    ok("self-registration succeeds and receives empty nickname")
    # 3. Valid nickname syncs to self and online V; username unchanged.
    uc, vc = u.cursor(), v.cursor()
    send_state(env, u, u.session, NICK1)
    for cl, cur in ((u, uc), (v, vc)):
        if sval(wait_state(cl, u.session, timeout, cur, NICK1), 3, U_NAME) != U_NAME: raise TestFailure("nickname sync altered name")
    check_names()
    ok("nickname syncs to self and already-online second user, username unchanged")
    # 4. Cross-user modification is rejected after the other user also registers.
    vc = v.cursor()
    send_state(env, v, v.session, extra=pb_varint(4, 0))
    v.user_id = ival(v.wait(lambda t, f: t == USER_STATE and ival(f, 1) == v.session and ival(f, 4, 0) > 0, timeout, since=vc, desc="V user_id"), 4)
    expect_denied(env, v, [u, v], u.session, "SpoofedByOther", "registered cross-user change")
    ok("registered other user's modification request did not change my nickname")
    # 5. Late joiner sees the nickname and original username.
    v = reconnect(env, v, u, c2, k2, V_NAME, "V(late-joiner)")
    lp = wait_state(v, u.session, timeout)
    if nick_of(lp, nf) != NICK1 or sval(lp, 3) != U_NAME: raise TestFailure(f"late joiner saw wrong profile: {fmt_state(lp, nf)}")
    ok("nickname (and original username) visible to late joiner")
    # 6. Persistence across disconnect/reconnect with the same client certificate.
    u = reconnect(env, u, v, c1, k1, U_NAME, "U(reconnect-persist)")
    check_profile(u, uid, NICK1)
    if sval(wait_state(v, u.session, timeout, nick=NICK1), 3) != U_NAME: raise TestFailure("reconnected U username mismatch on V")
    check_names()
    ok("nickname persists across disconnect/reconnect (same user_id, username unchanged)")
    # 7. Overlong and invalid-character nicknames are rejected and leave NICK1 intact.
    samples = env.args.invalid_nickname or ["Bad\nNick", "Bad\x01Nick", "Bad\u202eNick"]
    overlong = "A" * (env.args.max_length + 1)
    for desc, bad in [(f"invalid characters {s!r}", s) for s in samples] + [(f"overlong ({len(overlong)} chars)", overlong)]:
        expect_denied(env, u, [u, v], u.session, bad, desc)
    ok(f"rejected overlong ({len(overlong)} chars) and {len(samples)} invalid-character nicknames")
    u = reconnect(env, u, v, c1, k1, U_NAME, "U(after-rejections)")
    check_profile(u, uid, NICK1)
    wait_state(v, u.session, timeout, nick=NICK1)
    ok("nickname remains unchanged after rejected overlong/invalid attempts")
    # 8. Clearing with empty string is valid: broadcasts empty nick and persists empty.
    uc, vc = u.cursor(), v.cursor()
    send_state(env, u, u.session, "")
    for cl, cur in ((u, uc), (v, vc)):
        if ival(wait_state(cl, u.session, timeout, cur, ""), 4) != uid: raise TestFailure("clear broadcast has wrong user_id")
    ok("clearing with empty string broadcasts empty display nickname")
    u = reconnect(env, u, v, c1, k1, U_NAME, "U(after-clear)")
    check_profile(u, uid, "")
    vp = wait_state(v, u.session, timeout)
    if nf not in vp or nick_of(vp, nf) != "" or sval(vp, 3) != U_NAME: raise TestFailure(f"bad profile on V after clear: {fmt_state(vp, nf)}")
    check_names()
    ok("cleared nickname persists as empty across reconnect")

def parse_args(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--server", required=True, help="Path to local mumble-server binary")
    p.add_argument("--openssl", help="Path to openssl executable (auto-detected if omitted)")
    p.add_argument("--field-number", type=int, default=1001, help="display_nickname field number (default: 1001)")
    p.add_argument("--max-length", type=int, default=32, help="Max nickname code points; overlong uses N+1 (default: 32)")
    p.add_argument("--invalid-nickname", action="append", help="Invalid sample to test (repeatable; replaces defaults)")
    p.add_argument("--timeout", type=float, default=10.0, help="Timeout per protocol wait in seconds (default: 10)")
    p.add_argument("--startup-timeout", type=float, default=60.0, help="Server startup timeout in seconds (default: 60)")
    p.add_argument("--quiet-window", type=float, default=1.5, help="Negative-assertion window in seconds (default: 1.5)")
    p.add_argument("--user-state-interval", type=float, default=1.1, help="Min seconds between UserState sends per client (default: 1.1)")
    args = p.parse_args(argv)
    if not 1 <= args.field_number < (1 << 29): p.error("--field-number must be a valid protobuf field number")
    for name in ("timeout", "startup_timeout", "quiet_window"):
        if getattr(args, name) <= 0: p.error(f"--{name.replace('_', '-')} must be positive")
    if args.user_state_interval < 0 or args.max_length < 1: p.error("--user-state-interval must be >= 0 and --max-length must be >= 1")
    return args

def main(argv=None):
    args = parse_args(argv)
    server = Path(args.server).expanduser()
    if not server.is_file():
        print(f"FAIL: --server file not found: {server}", file=sys.stderr)
        return 2
    try:
        openssl = resolve_openssl(args.openssl)
        with tempfile.TemporaryDirectory(prefix="mumble-display-nickname-", ignore_cleanup_errors=True) as tmp_dir:
            env = Env(args, server.resolve(), openssl, Path(tmp_dir))
            try:
                run_tests(env)
            except Exception as exc:
                if not isinstance(exc, TestFailure): traceback.print_exc()
                print(f"\nFAIL: {exc}\n\nServer logs (excerpt):\n{env.log_tail()}", file=sys.stderr)
                return 1
            finally:
                env.close()
    except TestFailure as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 2
    print("PASS: all display_nickname regression checks passed")
    return 0

if __name__ == "__main__":
    sys.exit(main())
