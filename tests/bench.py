# Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
"""Download speed benchmark (#17): time to finish, connections opened and requests per file.

    python -I tests/bench.py oda.exe [other.exe ...] [-k SCENARIO] [-n RUNS] [-c CONNECTIONS]

A local server imitates a distant one:
  * every new connection costs round trips before it answers (1 for TCP, 2 more with TLS), every request one;
  * a connection starts slow and doubles its speed each round trip up to its limit, as TCP does; a kept
    connection stays fast;
  * connections can have different speed limits, and the server can refuse more than N at a time.
Each scenario is run with every program given, in turns, and the middle of RUNS times is shown. Nothing
outside 127.0.0.1 is contacted. Every file is checked byte for byte.
"""
import hashlib
import os
import random
import shutil
import socket
import statistics
import subprocess
import sys
import tempfile
import threading
import time

MB = 1 << 20
# rates: MB/s of the 1st, 2nd, ... connection (repeated); rtt in seconds
SCENARIOS = {
    "even":    dict(size=48, rates=[2.0], rtt=0.08, tls=True),
    "uneven":  dict(size=48, rates=[3.0, 2.0, 0.6, 0.25], rtt=0.08, tls=True),
    "far":     dict(size=32, rates=[2.0, 1.0], rtt=0.25, tls=True),
    "near":    dict(size=192, rates=[25.0], rtt=0.005, tls=False),
    "limit4":  dict(size=32, rates=[2.0], rtt=0.05, tls=True, max_conns=4),
    "small":   dict(size=3, rates=[2.0], rtt=0.08, tls=True),
}


class Server:
    def __init__(self, sc, data):
        self.sc, self.data = sc, data
        self.conns = self.requests = self.refused = self.busy = self.sent = 0
        self.t0 = time.perf_counter()
        self.lock = threading.Lock()
        self.sock = socket.socket()
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(128)
        self.port = self.sock.getsockname()[1]
        self.stop = False
        threading.Thread(target=self.accept, daemon=True).start()

    def accept(self):
        while not self.stop:
            try:
                s, _ = self.sock.accept()
            except OSError:
                return
            with self.lock:
                n = self.conns
                self.conns += 1
            threading.Thread(target=self.serve, args=(s, n), daemon=True).start()

    def serve(self, s, n):
        sc = self.sc
        answering = False
        rtt, cap = sc["rtt"], sc["rates"][n % len(sc["rates"])] * MB
        try:
            s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            time.sleep(rtt * (3 if sc["tls"] else 1))
            rate, buf = 14600 / rtt, b""
            while True:
                while b"\r\n\r\n" not in buf:
                    d = s.recv(65536)
                    if not d:
                        return
                    buf += d
                head, buf = buf.split(b"\r\n\r\n", 1)
                time.sleep(rtt)
                size, a, b, ranged = len(self.data), 0, len(self.data) - 1, False
                for ln in head.split(b"\r\n")[1:]:
                    if ln.lower().startswith(b"range:"):
                        lo, hi = ln.split(b"=", 1)[1].strip().split(b"-")
                        a, b, ranged = int(lo), min(int(hi) if hi else b, size - 1), True
                with self.lock:                      # as web servers count: requests being answered
                    self.requests += 1
                    busy = bool(sc.get("max_conns")) and self.busy >= sc["max_conns"]
                    self.refused += busy
                    self.busy += not busy
                if os.environ.get("BENCH_TRACE"):
                    print("%6.2f conn %2d %s %6.2f-%6.2f MB" % (time.perf_counter() - self.t0, n, "refused" if busy else "       ",
                                                                a / MB, (b + 1) / MB))
                if busy:
                    s.sendall(b"HTTP/1.1 503 Busy\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
                    return
                s.sendall(b"HTTP/1.1 %s\r\nContent-Type: application/octet-stream\r\nAccept-Ranges: bytes\r\n"
                          b"ETag: \"b1\"\r\nContent-Length: %d\r\n%s\r\n" % (
                              b"206 Partial Content" if ranged else b"200 OK", b - a + 1,
                              b"Content-Range: bytes %d-%d/%d\r\n" % (a, b, size) if ranged else b""))
                pos, step = a, max(rtt, 0.02)
                due = time.perf_counter()
                answering = True
                while pos <= b:
                    k = min(int(rate * step) + 1, b - pos + 1)
                    s.sendall(memoryview(self.data)[pos:pos + k])
                    pos += k
                    self.sent += k
                    due += k / rate
                    w = due - time.perf_counter()
                    if w > 0:
                        time.sleep(w)
                    elif w < -0.2:
                        due = time.perf_counter()
                    rate = min(rate * 2 ** (step / rtt), cap)
                answering = False
                with self.lock:
                    self.busy -= 1
        except OSError:
            pass
        finally:
            s.close()
            if answering:
                if os.environ.get("BENCH_TRACE"):
                    print("%6.2f conn %2d cut at %.2f MB" % (time.perf_counter() - self.t0, n, pos / MB))
                with self.lock:
                    self.busy -= 1


def main():
    args, exes, only, runs, conns = sys.argv[1:], [], None, 3, 8
    while args:
        a = args.pop(0)
        if a == "-k": only = args.pop(0)
        elif a == "-n": runs = int(args.pop(0))
        elif a == "-c": conns = int(args.pop(0))
        else: exes.append(os.path.abspath(a))
    if not exes:
        sys.exit(__doc__)
    work = tempfile.mkdtemp(prefix="oda-bench-")
    env = dict(os.environ)
    for name in ("ODA_DATA", "ODM_DATA", "ULOADER_DATA"):        # the others: for comparing with an older version
        env[name] = os.path.join(work, "data")
    block = random.Random(17).getrandbits(8 * MB).to_bytes(MB, "little")
    bad = 0
    print("%-8s %-28s %8s %8s %6s %9s %8s" % ("", "", "seconds", "spread", "conns", "requests", "extra MB"))
    try:
        for name, sc in SCENARIOS.items():
            if only and only not in name:
                continue
            data = b"".join(i.to_bytes(4, "big") + block[4:] for i in range(sc["size"]))
            want = hashlib.sha256(data).digest()
            res = {e: [] for e in exes}
            for run in range(runs):
                for e in exes:
                    srv, out = Server(sc, data), os.path.join(work, "out")
                    shutil.rmtree(out, ignore_errors=True)
                    t0 = time.perf_counter()
                    p = subprocess.run([e, "-c", str(conns), "-d", out, "http://127.0.0.1:%d/f.bin" % srv.port], env=env,
                                       stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
                    dt = time.perf_counter() - t0
                    srv.stop = True
                    srv.sock.close()
                    f = os.path.join(out, "f.bin")
                    if p.returncode or not os.path.exists(f) or hashlib.sha256(open(f, "rb").read()).digest() != want:
                        bad += 1
                        print("FAIL %s %s rc=%d\n%s" % (name, e, p.returncode, p.stdout.decode("utf-8", "replace")[-600:]))
                        continue
                    res[e].append((dt, srv.conns, srv.requests, (srv.sent - len(data)) / MB))
            for e in exes:
                if res[e]:
                    col = list(zip(*res[e]))
                    print("%-8s %-28s %8.2f %8.2f %6d %9d %8.1f" % (
                        name, os.path.join(*e.split(os.sep)[-2:])[-28:], statistics.median(col[0]), max(col[0]) - min(col[0]),
                        statistics.median(col[1]), statistics.median(col[2]), statistics.median(col[3])), flush=True)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
