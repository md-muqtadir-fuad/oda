# Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
"""Nothing that is already there gets lost: every row goes on with its own data, other files stay, a damaged list is kept.

  1. two downloads of the same name, Exit, start again, the second one resumed first: each goes on with its own part
  2. a file of the same name that appears meanwhile is left alone
  3. a link that stopped working while the download was paused: what is there is kept
  4. a download list that is empty, damaged or saved by an editor
  5. links that keep arriving, and the program is ended by force: all but the last ones are in the list

Run like the other window tests: a test build (ODA_TEST_CLASS) in tests/gui/build/.
"""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import uitest as U  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
EXE = os.path.join(HERE, "build", "oda-gui.exe")
T = os.path.join(HERE, "t8")
SRV, JOBS = os.path.join(T, "srv"), os.path.join(T, "jobs")
SIZE = 4000000
results = []


def ok(name, cond, detail=""):
    results.append(bool(cond))
    print(("PASS " if cond else "FAIL ") + name + ("  " + str(detail) if detail else ""), flush=True)


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


class Window:
    """one test window with its own data and download folder"""

    def __init__(self, name):
        self.data, self.out = os.path.join(T, name, "data"), os.path.join(T, name, "out")
        os.makedirs(self.data)
        os.makedirs(self.out)
        with open(os.path.join(self.data, "settings.txt"), "w", encoding="utf-8") as f:
            f.write("dir=%s\nupdates=0\nbrowser_guide=0\nclipboard=0\ncategories=0\n" % self.out)

    def start(self):
        self.p = U.start_gui(EXE, self.data)
        self.main = U.find_main()
        time.sleep(0.8)
        assert U.window_pid(self.main) == self.p.pid
        return self

    def add(self, url, **kv):
        job = os.path.join(JOBS, "%d.txt" % time.time_ns())
        U.send_job(self.main, U.write_job(job, url=url, dir=self.out, connections=4, **kv))

    def rows(self):
        return U.read_list(self.data)

    def states(self):
        return [r.get("state") for r in self.rows()]

    def wait(self, *states, timeout=90):
        """until the rows have these states, in the order of the list file"""
        try:
            U.wait_for(lambda: self.states() == list(states), timeout, what=str(states))
        except Exception:
            print("  states: %s, not %s" % (self.states(), states))

    def begun(self, n, timeout=30):
        """until n downloads have something on the disk"""
        work = os.path.join(self.out, ".oda-temp")
        U.wait_for(lambda: os.path.isdir(work) and sum(f.endswith(".ulstate") for f in os.listdir(work)) == n, timeout, what="%d started" % n)
        time.sleep(1.5)

    def files(self):
        return sorted(f for f in os.listdir(self.out) if f != ".oda-temp")

    def exit(self):
        U.command(self.main, "EXIT")
        try:
            self.p.wait(20)
        finally:
            self.kill()

    def kill(self):
        if self.p.poll() is None:
            self.p.kill()
            self.p.wait()


def requests(log, since=0):
    with open(log, encoding="utf-8", errors="replace") as f:
        return [json.loads(line) for line in f.read().splitlines()[since:]]


def same_name(base, log, order):
    """order: which row of the list is resumed first after the restart"""
    w = Window("same%d" % order[0]).start()
    try:
        for n in ("a.bin", "b.bin"):
            w.add(base + "/cdslow/%s?name=movie.mkv&kbps=100" % n)
            time.sleep(1)
        w.begun(2)
        w.exit()
        before = len(requests(log))
        w.start()
        lv = U.listview(w.main)
        for done, row in enumerate(order, 1):
            U.key(lv, U.VK_HOME)
            U.key(lv, U.VK_DOWN, row)
            time.sleep(0.3)
            U.command(w.main, "RESUME")
            U.wait_for(lambda: w.states().count("done") == done, 90, what="%d done" % done)
        got = [[sha(os.path.join(w.out, f)) for f in w.files()].count(sha(os.path.join(SRV, n))) for n in ("a.bin", "b.bin")]
        ok("two downloads of one name, started again, row %d first: both are right" % (order[0] + 1), got == [1, 1] and len(w.files()) == 2,
           "%s %s" % (got, w.files()))
        # started over, the connections would begin at every quarter of the file
        again = [r["range"] for r in requests(log, before) if int((r["range"] or "bytes=0-")[6:].split("-")[0]) in
                 [SIZE * i // 4 for i in (1, 2, 3)]]
        left = [f for _, _, fs in os.walk(w.out) for f in fs if f.endswith((".ulpart", ".ulstate"))]
        ok("... and each one went on with its own part", not left and not again, "%s %s" % (left, again))
        w.exit()
    finally:
        w.kill()


def own_file(base):
    w = Window("own").start()
    try:
        w.add(base + "/cdslow/a.bin?name=report.pdf&kbps=250")
        w.begun(1)
        mine = os.path.join(w.out, "report.pdf")
        with open(mine, "w") as f:
            f.write("my own work")
        w.wait("done")
        with open(mine, "rb") as f:
            kept = f.read() == b"my own work"
        other = [f for f in w.files() if f != "report.pdf"]
        ok("a file that appears meanwhile stays", kept and len(other) == 1 and sha(os.path.join(w.out, other[0])) == sha(os.path.join(SRV, "a.bin")), w.files())
        row = w.rows()[0]
        ok("... and the row knows the new name", other and os.path.basename(row.get("path", "")) == other[0], row.get("path"))
        w.exit()
    finally:
        w.kill()


def expired(base):
    w = Window("expired").start()
    flag = os.path.join(SRV, "_expired")
    try:
        w.add(base + "/expiring/a.bin?kbps=150", mode="direct")
        w.begun(1)
        U.command(w.main, "PAUSE")
        w.wait("paused")
        open(flag, "w").close()
        U.command(w.main, "RESUME")
        U.wait_for(lambda: w.states() == ["error"], 60, what="error")
        work = os.path.join(w.out, ".oda-temp")
        ok("the link stopped working: an error, and what is there stays", not w.files() and any(f.endswith(".ulpart") for f in os.listdir(work)),
           "%s %s %s" % (w.files(), os.listdir(work), w.rows()[0].get("status")))
        os.remove(flag)
        U.command(w.main, "RESUME")
        w.wait("done")
        ok("... and it goes on when the link works again", [sha(os.path.join(w.out, f)) for f in w.files()] == [sha(os.path.join(SRV, "a.bin"))], w.files())
        w.exit()
    finally:
        w.kill()
        if os.path.exists(flag):
            os.remove(flag)


def damaged_list():
    def record(i, where):
        return ("[download]\nurl=http://127.0.0.1:9/%d.bin\nname=%d.bin\npath=%s\ndir=%s\nmode=1\nconnections=4\nquality=0\n"
                "state=paused\ntotal=100\ndone=50\nadded=1\nend\n" % (i, i, os.path.join(where, "%d.bin" % i), where)).encode()

    for what, damage, rows, backup in (
            ("only zeros (power cut)", lambda good: b"\0" * len(good), 3, True),
            ("zeros at the end", lambda good: good[:len(good) * 2 // 3] + b"\0" * (len(good) // 3), 3, True),
            ("the first line damaged, no backup", lambda good: b"ODA-LXST 1\n" + good[11:], 3, False),
            ("saved by an editor (a mark in front)", lambda good: b"\xef\xbb\xbf" + good.replace(b"\n", b"\r\n"), 3, None)):
        w = Window("list%d" % len(results))
        good = b"ODA-LIST 1\n" + b"".join(record(i, w.out) for i in range(3))
        path = os.path.join(w.data, "downloads.txt")
        if backup:
            with open(path, "wb") as f:
                f.write(good)
            w.start()                                             # a start that can read the list keeps a copy
            w.exit()
        bad = damage(good)
        with open(path, "wb") as f:
            f.write(bad)
        w.start()
        try:
            n = U.item_count(w.main)
            w.exit()
            kept = [f for f in os.listdir(w.data) if f.startswith("downloads.txt.bad")]
            same = [open(os.path.join(w.data, f), "rb").read() == bad for f in kept]
            ok("download list, %s: all rows are there" % what, n == rows and len(w.rows()) == rows, "%d rows, %s" % (n, sorted(os.listdir(w.data))))
            if backup is not None:
                ok("... and the damaged file is kept", same == [True], kept)
        finally:
            w.kill()


def killed_while_links_arrive():
    w = Window("arriving").start()
    try:
        U.command(w.main, "PAUSEALL")
        t, n = time.time(), 0
        while time.time() - t < 4:                                # never a pause of 0.6 s
            w.add("http://127.0.0.1:9/%d.bin" % n)
            n += 1
            time.sleep(0.1)
        w.kill()
        ok("ended by force while links arrive: they are in the list", len(w.rows()) >= n * 2 // 3, "%d of %d" % (len(w.rows()), n))
    finally:
        w.kill()


def main():
    shutil.rmtree(T, ignore_errors=True)
    for d in (SRV, JOBS):
        os.makedirs(d)
    for n in ("a.bin", "b.bin"):
        with open(os.path.join(SRV, n), "wb") as f:
            f.write(os.urandom(SIZE))
    port, log = U.free_port(), os.path.join(T, "srv.log")
    srv = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "..", "server.py"), str(port), SRV, log])
    base = "http://127.0.0.1:%d" % port
    time.sleep(0.8)
    try:
        same_name(base, log, (1, 0))
        same_name(base, log, (0, 1))
        own_file(base)
        expired(base)
        damaged_list()
        killed_while_links_arrive()
    finally:
        srv.kill()
    print("\n%d/%d checks passed" % (sum(results), len(results)))
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
