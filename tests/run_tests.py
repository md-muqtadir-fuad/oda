# Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
r"""Open Download Accelerator regression suite.

    python -I tests/run_tests.py [path\to\oda.exe] [-k substring]

Starts tests/server.py on a free port, runs the downloader against it in
many good and bad situations, and checks the results byte for byte.
Needs only Python 3.8+ (stdlib). openssl (optional) enables the encrypted
HLS test, gcc (optional) enables the Ctrl+C test.
"""
import hashlib
import json
import os
import random
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import traceback
import urllib.parse

# a failure report may quote Open Download Accelerator's progress bar: never crash on a
# console code page that cannot print it
for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(errors="replace")
    except Exception:
        pass

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import oskit  # noqa: E402

EXE = os.path.join(ROOT, oskit.prog("oda"))
ONLY = None
args = sys.argv[1:]
while args:
    a = args.pop(0)
    if a == "-k":
        ONLY = args.pop(0)
    else:
        EXE = os.path.abspath(a)

WORK = tempfile.mkdtemp(prefix="oda-tests-")
FIX = os.path.join(WORK, "fixture")
LOG = os.path.join(WORK, "requests.log")
os.makedirs(FIX)
ENV = dict(os.environ)
# Open Download Accelerator writes into its data folder (the native host marks the extension as seen):
# never the real %APPDATA%\Open Download Accelerator
ENV["ODA_DATA"] = os.path.join(WORK, "data")
# keep the real yt-dlp / ffmpeg out of the way so results are predictable
ENV["PATH"] = os.pathsep.join(p for p in ENV.get("PATH", "").split(os.pathsep)
                              if not os.path.isfile(os.path.join(p, oskit.prog("yt-dlp"))))
# ... including the tools Open Download Accelerator finds next to itself (the repo folder keeps
# a yt-dlp.exe): the tests run a private copy of the exe
_bin = os.path.join(WORK, "bin")
os.makedirs(_bin)
shutil.copy2(EXE, os.path.join(_bin, oskit.prog("oda")))
EXE_UNDER_TEST = EXE
EXE = os.path.join(_bin, oskit.prog("oda"))


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def make(name, size, seed=None):
    rnd = random.Random(seed if seed is not None else size)
    data = bytes(rnd.getrandbits(8) for _ in range(min(size, 65536)))
    with open(os.path.join(FIX, name), "wb") as f:
        left = size
        while left > 0:
            n = min(left, len(data))
            f.write(data[:n] if size <= 65536 else os.urandom(n))
            left -= n
    return os.path.join(FIX, name)


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def run(argv, timeout=120, **kw):
    t0 = time.time()
    p = subprocess.run([EXE] + argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       timeout=timeout, env=ENV, **kw)
    out = p.stdout.decode("utf-8", "replace")
    return p.returncode, out, time.time() - t0


def requests_log():
    if not os.path.exists(LOG):
        return []
    with open(LOG, encoding="utf-8") as f:
        return [json.loads(l) for l in f if l.strip()]


def clear_log():
    if os.path.exists(LOG):
        os.remove(LOG)


def outdir(name):
    d = os.path.join(WORK, "out", name)
    os.makedirs(d, exist_ok=True)
    return d


class Fail(Exception):
    pass


def check(cond, msg):
    if not cond:
        raise Fail(msg)


def same(a, b, what="file"):
    check(os.path.exists(a), "%s missing: %s" % (what, a))
    check(sha(a) == sha(b), "%s differs from the original: %s" % (what, a))


def leftovers(d):
    return [f for f in os.listdir(d) if f == oskit.WORK_DIR or f.endswith((".ulpart", ".ulstate", ".tmp"))]


# ----------------------------------------------------------------------
PORT = free_port()
BASE = "http://127.0.0.1:%d" % PORT
F30 = make("big30.bin", 30 * 1024 * 1024)
F3 = make("three.bin", 3 * 1000 * 1000 + 7)
SIZES = {n: make("s%d.bin" % n, n) for n in (1, 1023, 1 << 20, (2 << 20) - 1, (2 << 20) + 1, 5 * 1024 * 1024 + 3)}
srv = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "server.py"), str(PORT), FIX, LOG],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
for _ in range(50):
    try:
        socket.create_connection(("127.0.0.1", PORT), timeout=0.2).close()
        break
    except OSError:
        time.sleep(0.1)

TESTS = []


def test(fn):
    TESTS.append(fn)
    return fn


@test
def multi_connection_30mb():
    d = outdir("multi")
    rc, out, dt = run(["-c", "8", "-d", d, BASE + "/r/big30.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "big30.bin"), F30)
    check(not leftovers(d), "temp files left: %s" % leftovers(d))


@test
def edge_sizes():
    d = outdir("sizes")
    for n, src in SIZES.items():
        rc, out, _ = run(["-c", "8", "-d", d, BASE + "/r/s%d.bin" % n])
        check(rc == 0, "size %d: exit %d\n%s" % (n, rc, out))
        same(os.path.join(d, "s%d.bin" % n), src)


@test
def empty_file():
    d = outdir("empty")
    rc, out, _ = run(["-d", d, "-o", "empty.bin", BASE + "/empty"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    check(os.path.getsize(os.path.join(d, "empty.bin")) == 0, "not empty")


@test
def no_range_server():
    d = outdir("norange")
    rc, out, _ = run(["-c", "8", "-d", d, BASE + "/n/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "three.bin"), F3)


@test
def unknown_size_close_delimited():
    d = outdir("chunked")
    rc, out, _ = run(["-d", d, BASE + "/c/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "three.bin"), F3)


@test
def redirect_chain():
    d = outdir("redir")
    rc, out, _ = run(["-d", d, BASE + "/redir/5/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "three.bin"), F3)


@test
def redirect_loop_fails_fast():
    d = outdir("loop")
    rc, out, dt = run(["-d", d, "-R", "1", BASE + "/loop"], timeout=60)
    check(rc == 1, "expected failure, got %d" % rc)
    check("redirect" in out.lower(), "message should mention redirects:\n" + out)
    check(dt < 30, "took %.0fs" % dt)


@test
def cookie_not_leaked_across_hosts():
    d = outdir("xhost")
    clear_log()
    rc, out, _ = run(["-d", d, "-b", "sid=SECRET", BASE + "/xhost/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "three.bin"), F3)
    log = requests_log()
    first = [r for r in log if r["path"].startswith("/xhost/")]
    other = [r for r in log if r["host"].startswith("localhost")]
    check(first and first[0]["cookie"] == "sid=SECRET", "cookie not sent to its own host")
    check(other and all(r["cookie"] is None for r in other), "cookie leaked to another host: %s" % other)


@test
def cookies_file_scoping():
    d = outdir("jar")
    jar = os.path.join(WORK, "cookies.txt")
    with open(jar, "w") as f:
        f.write("# Netscape HTTP Cookie File\n")
        f.write("127.0.0.1\tFALSE\t/\tFALSE\t0\tgood\tyes\n")
        f.write("127.0.0.1\tFALSE\t/other\tFALSE\t0\twrongpath\tx\n")
        f.write(".example.com\tTRUE\t/\tFALSE\t0\tforeign\tx\n")
        f.write("127.0.0.1\tFALSE\t/\tTRUE\t0\tsecureonly\tx\n")
        f.write("127.0.0.1\tFALSE\t/\tFALSE\t1\texpired\tx\n")
    clear_log()
    rc, out, _ = run(["-d", d, "--cookies", jar, BASE + "/r/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    cookies = {r["cookie"] for r in requests_log()}
    check(cookies == {"good=yes"}, "wrong cookies sent: %s" % cookies)


@test
def connection_drops_are_survived():
    d = outdir("drop")
    rc, out, _ = run(["-c", "8", "-d", d, BASE + "/drop/big30.bin"], timeout=300)
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "big30.bin"), F30)


@test
def busy_server_503():
    d = outdir("busy")
    rc, out, _ = run(["-c", "4", "-d", d, BASE + "/busy/three.bin"], timeout=200)
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "three.bin"), F3)


@test
def hostile_filenames():
    d = outdir("names")
    cases = {
        "../../evil.txt": "evil.txt",
        "..\\..\\evil2.txt": "evil2.txt",
        "CON.txt": "_CON.txt",
        "a:b*c?.bin": "a_b_c_.bin",
        "   .hidden...   ": "hidden",
    }
    for given, expect in cases.items():
        rc, out, _ = run(["-d", d, BASE + "/cd/three.bin?name=" + __import__("urllib.parse").parse.quote(given)])
        check(rc == 0, "%r: exit %d\n%s" % (given, rc, out))
        check(os.path.exists(os.path.join(d, expect)), "%r should be saved as %r; got %s" % (given, expect, os.listdir(d)))
    outside = [f for f in os.listdir(os.path.join(WORK, "out")) if "evil" in f]
    check(not outside, "file escaped the download folder: %s" % outside)


@test
def unicode_filename():
    d = outdir("unicode")
    name = "বাংলা ভিডিও – test.bin"
    rc, out, _ = run(["-d", d, BASE + "/cdstar/three.bin?name=" + __import__("urllib.parse").parse.quote(name)])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, name), F3)


@test
def not_found_leaves_nothing():
    d = outdir("404")
    rc, out, _ = run(["-d", d, BASE + "/status/404"])
    check(rc == 1, "expected exit 1, got %d" % rc)
    check(os.listdir(d) == [], "files left behind: %s" % os.listdir(d))


@test
def html_page_is_not_saved():
    d = outdir("page")
    rc, out, _ = run(["-d", d, BASE + "/page"])
    check(rc == 1 and "web page" in out, "exit %d\n%s" % (rc, out))
    check(os.listdir(d) == [], "files left behind")


@test
def lying_content_length_fails_cleanly():
    d = outdir("lie")
    rc, out, dt = run(["-d", d, "-t", "5", "-R", "1", BASE + "/lie/three.bin"], timeout=120)
    check(rc == 1, "a short body must not count as success (exit %d)\n%s" % (rc, out))
    check(not os.path.exists(os.path.join(d, "three.bin")), "an incomplete file was saved as complete")


@test
def resume_after_hard_kill():
    d = outdir("kill")
    url = BASE + "/r/big30.bin?kbps=400"          # ~1.6 MB/s with 4 connections
    for attempt in range(3):
        p = subprocess.Popen([EXE, "-c", "4", "-d", d, url], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=ENV)
        time.sleep(2.5 + attempt)
        p.kill()
        p.wait()
        check(os.path.exists(oskit.work(os.path.join(d, "big30.bin")) + ".ulstate"), "no resume state after kill #%d" % (attempt + 1))
    rc, out, _ = run(["-c", "4", "-d", d, BASE + "/r/big30.bin"])
    check(rc == 0 and "resuming" in out, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "big30.bin"), F30)


@test
def changed_file_restarts():
    d = outdir("changed")
    src = make("changing.bin", 8 * 1024 * 1024, seed=1)
    url = BASE + "/r/changing.bin?kbps=300"
    p = subprocess.Popen([EXE, "-c", "4", "-d", d, url], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=ENV)
    time.sleep(4)
    p.kill()
    p.wait()
    time.sleep(1.1)                      # new mtime -> new ETag
    with open(src, "r+b") as f:          # same size, different bytes
        f.write(os.urandom(1 << 20))
    rc, out, _ = run(["-c", "4", "-d", d, url])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "changing.bin"), src)


# ---------------------------------------------------------------- nothing that is there gets lost
def begin(d, secs, *argv):
    """a download that is killed `secs` after it has begun"""
    log = os.path.join(WORK, "begin.txt")
    with open(log, "wb") as f:
        p = subprocess.Popen([EXE, "-d", d] + list(argv), stdout=f, stderr=subprocess.STDOUT, env=ENV)
    for _ in range(300):
        with open(log, "rb") as f:
            if b" connection" in f.read():
                break
        time.sleep(0.1)
    time.sleep(secs)
    p.kill()
    p.wait()


def files(d):
    return sorted(f for f in os.listdir(d) if os.path.isfile(os.path.join(d, f)))


def stream(name, n, tail="", maps=()):
    """FIX/NAME.m3u8 with n segments of its own; returns what the joined file must be"""
    lines, plain, last = ["#EXTM3U", "#EXT-X-TARGETDURATION:4"], b"", None
    for i in range(n):
        if i < len(maps) and maps[i]:
            data = ("map %s " % maps[i]).encode() * 20
            with open(os.path.join(FIX, name + maps[i]), "wb") as f:
                f.write(data)
            if maps[i] != last:
                plain += data
            last = maps[i]
            lines.append('#EXT-X-MAP:URI="%s%s"' % (name, maps[i]))
        data = os.urandom(40000 + i)
        plain += data
        with open(os.path.join(FIX, "%s%d.ts" % (name, i)), "wb") as f:
            f.write(data)
        lines += ["#EXTINF:4.0,", "%s%d.ts%s" % (name, i, tail)]
    with open(os.path.join(FIX, name + ".m3u8"), "w") as f:
        f.write("\n".join(lines + ["#EXT-X-ENDLIST"]) + "\n")
    return plain


@test
def a_file_that_appears_meanwhile_stays():
    """The user saves a file under the same name while a download is paused, or still running."""
    d = outdir("appears")
    url = BASE + "/r/three.bin?kbps=150"
    mine = os.path.join(d, "three.bin")
    begin(d, 2, "-c", "2", url)
    with open(mine, "wb") as f:
        f.write(b"my own work")
    rc, out, _ = run(["-c", "2", "-d", d, url])
    check(rc == 0 and "resuming" in out, "exit %d\n%s" % (rc, out))
    check(open(mine, "rb").read() == b"my own work", "the user's file was replaced")
    same(os.path.join(d, "three (1).bin"), F3)
    plain = stream("appear", 6, "?kbps=50")
    p = subprocess.Popen([EXE, "-c", "1", "-d", d, BASE + "/r/appear.m3u8"], stdout=subprocess.DEVNULL, env=ENV)
    time.sleep(2)
    with open(os.path.join(d, "appear.ts"), "wb") as f:
        f.write(b"my own film")
    check(p.wait(60) == 0, "the stream failed")
    check(open(os.path.join(d, "appear.ts"), "rb").read() == b"my own film", "the user's film was replaced")
    check(open(os.path.join(d, "appear (1).ts"), "rb").read() == plain, "the stream is not right: %s" % files(d))
    # --overwrite means it
    rc, out, _ = run(["--overwrite", "-d", d, BASE + "/r/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(mine, F3)


@test
def two_downloads_with_one_name():
    """Another link whose file has the same name leaves a paused download alone; both can go on."""
    d = outdir("onename")
    a, b = make("name-a.bin", 3000000, seed=71), make("name-b.bin", 3000000, seed=72)
    for f in (a, b):
        os.utime(f, (1700000000, 1700000000))        # same size, same time: the server gives both the same ETag
    ua, ub = (BASE + "/cd/%s?name=setup.zip&kbps=100" % os.path.basename(x) for x in (a, b))
    begin(d, 3, "-c", "2", ua.replace("/cd/", "/cdslow/"))
    begin(d, 3, "-c", "2", ub.replace("/cd/", "/cdslow/"))
    w = os.path.join(d, oskit.WORK_DIR)
    check({"setup.zip.ulpart", "setup (1).zip.ulpart"} <= set(os.listdir(w)), "unfinished: %s" % os.listdir(w))
    for u in (ub, ua):
        rc, out, _ = run(["-c", "2", "-d", d, u.replace("/cd/", "/cdslow/")])
        check(rc == 0 and "resuming" in out, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "setup.zip"), a)
    same(os.path.join(d, "setup (1).zip"), b)
    check(files(d) == ["setup (1).zip", "setup.zip"], files(d))


@test
def a_new_link_goes_on_with_the_old_part():
    """A link with a new token, or to another server, leads to the same file: what is there is used."""
    for i, link in enumerate((BASE + "/r/three.bin?token=new", BASE.replace("127.0.0.1", "localhost") + "/r/three.bin?token=new")):
        d = outdir("token%d" % i)
        begin(d, 3, "-c", "2", BASE + "/r/three.bin?kbps=200&token=old")
        rc, out, _ = run(["-c", "2", "-d", d, link])
        check(rc == 0 and "resuming" in out, "exit %d\n%s" % (rc, out))
        check(files(d) == ["three.bin"], files(d))
        same(os.path.join(d, "three.bin"), F3)


@test
def little_memory_means_fewer_connections():
    """32 connections do not fit: the download uses fewer of them, and is right."""
    if not oskit.WIN:
        return "skipped: Windows only"
    for mb in (16, 8):
        d = outdir("memory%d" % mb)
        rc, out = oskit.run_with_memory([EXE, "-c", "32", "-d", d, BASE + "/r/big30.bin?kbps=12000"], mb, 100, env=ENV)
        check(rc == 0, "%d MB: exit %d\n%s" % (mb, rc, out[-600:]))
        same(os.path.join(d, "big30.bin"), F30)


@test
def nothing_is_left_of_what_cannot_go_on():
    """The server cannot continue a file: a part of it is of no use and only fills the disk."""
    d = outdir("noresume")
    rc, out, _ = run(["-R", "0", "-t", "5", "-d", d, BASE + "/lie/three.bin"])
    check(rc == 1 and not files(d), "exit %d, %s\n%s" % (rc, files(d), out))
    check(not os.path.exists(os.path.join(d, oskit.WORK_DIR)), os.listdir(d))


@test
def one_link_started_three_times_at_once():
    for _ in range(3):
        d = outdir("thrice%d" % _)
        ps = [subprocess.Popen([EXE, "-d", d, BASE + "/r/three.bin?kbps=1500"], stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, env=ENV) for _ in range(3)]
        outs = [p.communicate(timeout=60)[0].decode("utf-8", "replace") for p in ps]
        check(not any(p.returncode for p in ps), "one failed:\n" + "\n".join(outs))
        for f in files(d):
            same(os.path.join(d, f), F3)
        check(files(d) and not os.path.exists(os.path.join(d, oskit.WORK_DIR)), os.listdir(d))


@test
def expired_link_keeps_what_is_there():
    """A paused download whose link has expired: the server answers 200 with a sign-in page."""
    d = outdir("expired")
    flag = os.path.join(FIX, "_expired")
    url = BASE + "/expiring/three.bin?kbps=200"
    begin(d, 2, "--direct", "-c", "2", url)
    part = oskit.work(os.path.join(d, "three.bin")) + ".ulpart"
    before = sha(part)
    open(flag, "w").close()
    try:
        rc, out, _ = run(["--direct", "-c", "2", "-d", d, url])
        check(rc == 1 and "expired" in out, "exit %d\n%s" % (rc, out))
        check(files(d) == [] and sha(part) == before, "the part is gone or changed: %s" % os.listdir(d))
    finally:
        os.remove(flag)
    rc, out, _ = run(["--direct", "-c", "2", "-d", d, url])
    check(rc == 0 and "resuming" in out, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "three.bin"), F3)


@test
def second_answers_are_checked():
    """A connection breaks; the next answer is a web page, or the file has become longer."""
    d = outdir("second")
    rc, out, _ = run(["-c", "4", "-d", d, BASE + "/pageonce/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "three.bin"), F3)
    os.remove(os.path.join(d, "three.bin"))
    rc, out, _ = run(["-d", d, BASE + "/longer/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "three.bin"), F3)
    # one piece of a stream is a page, with every try
    stream("paged", 3)
    with open(os.path.join(FIX, "paged.m3u8")) as f:
        text = f.read().replace("paged1.ts", "/page")
    with open(os.path.join(FIX, "paged.m3u8"), "w") as f:
        f.write(text)
    rc, out, _ = run(["-R", "1", "-d", d, BASE + "/r/paged.m3u8"])
    check(rc == 1 and "segment 2" in out and "paged.ts" not in files(d), "exit %d\n%s" % (rc, out))


@test
def hls_paused_stream_is_not_mixed_with_another():
    """player.m3u8?id=1 is paused, then ?id=2 is downloaded: two files, both right."""
    d = outdir("mix")
    plain = [stream("mixa", 6, "?kbps=40"), stream("mixb", 6, "?kbps=40")]

    def serve(k):
        shutil.copy(os.path.join(FIX, "mix%s.m3u8" % "ab"[k]), os.path.join(FIX, "player.m3u8"))
        return BASE + "/r/player.m3u8?id=%d" % k
    begin(d, 3, "-c", "1", serve(0))
    rc, out, _ = run(["-c", "3", "-d", d, serve(1)])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    check(open(os.path.join(d, "player (1).ts"), "rb").read() == plain[1], "the second is not right")
    rc, out, _ = run(["-c", "3", "-d", d, serve(0)])
    check(rc == 0 and "resuming" in out, "exit %d\n%s" % (rc, out))
    check(open(os.path.join(d, "player.ts"), "rb").read() == plain[0], "the first is not right")
    check(files(d) == ["player (1).ts", "player.ts"], files(d))


@test
def hls_several_init_segments():
    """A stream with an advertisement in front: each part follows its own #EXT-X-MAP."""
    d = outdir("maps")
    plain = stream("maps", 5, maps=["ad.mp4", "ad.mp4", "film.mp4", "", "film.mp4"])
    rc, out, _ = run(["-d", d, BASE + "/r/maps.m3u8"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    check(open(os.path.join(d, "maps.mp4"), "rb").read() == plain, "not joined right: %s" % files(d))


@test
def compressed_without_being_asked():
    d = outdir("gz")
    src = os.path.join(FIX, "table.csv")
    with open(src, "w") as f:
        f.write("a;b;c\n" * 50000)
    shutil.copy(src, os.path.join(FIX, "table.csv.gz"))
    rc, out, _ = run(["-d", d, BASE + "/gz/table.csv"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "table.csv"), src)
    rc, out, _ = run(["-d", d, BASE + "/gz/table.csv.gz"])      # a .gz file stays one
    check(rc == 0 and open(os.path.join(d, "table.csv.gz"), "rb").read(2) == b"\x1f\x8b", "exit %d\n%s" % (rc, out))


@test
def cookies_a_site_sets():
    d = outdir("cookies2")
    clear_log()
    rc, out, _ = run(["-d", d, BASE + "/cookies/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    got = [r["cookie"] for r in requests_log() if r["path"].startswith("/r/")]
    check(got and all(c == "first=1; third=3" for c in got), "cookies sent: %s" % [str(c)[:60] for c in got])
    # Domain=com must not reach another shop (the test server plays both, as a proxy)
    clear_log()
    rc, out, _ = run(["-d", d, "-o", "shop.bin", "-x", "127.0.0.1:%d" % PORT, "http://a.first-site.com/widecookie/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    check([r["cookie"] for r in requests_log() if "another-shop" in r["host"]] and
          not any(r["cookie"] for r in requests_log()), "sent: %s" % [(r["host"], r["cookie"]) for r in requests_log()])


@test
def names_that_read_backwards():
    """U+202E turns "photo<U+202E>gpj.exe" into "photoexe.jpg" on the screen."""
    d = outdir("backwards")
    rc, out, _ = run(["-d", d, BASE + "/cdstar/three.bin?name=" + urllib.parse.quote("photo\u202egpj\u2066.exe")])
    check(rc == 0 and files(d) == ["photogpj.exe"], "exit %d, %s" % (rc, ascii(files(d))))


@test
def clean_up_leaves_the_windows_list_alone():
    """oda --clean: what an unfinished download in the window's list has loaded stays."""
    d, data = outdir("cleanlist"), os.path.join(WORK, "data-clean")
    os.makedirs(data, exist_ok=True)
    begin(d, 1.5, BASE + "/r/three.bin?kbps=100")
    begin(d, 1.5, "-o", "other.bin", BASE + "/r/three.bin?kbps=100")
    with open(os.path.join(data, "downloads.txt"), "w", encoding="utf-8") as f:
        f.write("ODA-LIST 1\n[download]\nurl=x\nname=other.bin\nstate=done\nend\n"
                "[download]\nurl=y\nname=three.bin\npath=%s\nstate=paused\nend\n" % os.path.join(d, "three.bin"))
    p = subprocess.run([EXE, "-d", d, "--clean"], input=b"y\n", stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       env=dict(ENV, ODA_DATA=data), timeout=30)
    out = p.stdout.decode("utf-8", "replace")
    left = os.listdir(os.path.join(d, oskit.WORK_DIR))
    check(p.returncode == 0 and sorted(left) == ["three.bin.ulpart", "three.bin.ulstate"], "%s\n%s" % (left, out))


@test
def unfinished_data_is_out_of_sight():
    """Only finished files show up in the folder: partial files and segments are in a hidden
    folder, which is gone afterwards. What version 1.4.0 left next to the file is continued."""
    def start(d, url, *opts):
        p = subprocess.Popen([EXE, "-d", d] + list(opts) + [url], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=ENV)
        time.sleep(3.0)
        seen = os.listdir(d)
        p.kill()
        p.wait()
        check(seen == [oskit.WORK_DIR], "visible while downloading: %s" % seen)
        w = os.path.join(d, oskit.WORK_DIR)
        check(not oskit.WIN or os.stat(w).st_file_attributes & 2, "the folder is not hidden")
        for n in os.listdir(w):
            if n.endswith(".ullock"):                        # a killed program leaves it behind on Linux
                os.remove(os.path.join(w, n))
        return w, sorted(os.listdir(w))

    for old in (False, True):
        d = outdir("sight-old" if old else "sight")
        w, names = start(d, BASE + "/r/big30.bin?kbps=400", "-c", "4")
        check([n for n in names if not n.endswith(".tmp")] == ["big30.bin.ulpart", "big30.bin.ulstate"], "in the folder: %s" % names)
        if old:                                              # as 1.4.0 kept it
            for n in names:
                shutil.move(os.path.join(w, n), os.path.join(d, n))
            os.rmdir(w)
        rc, out, _ = run(["-c", "4", "-d", d, BASE + "/r/big30.bin"])
        check(rc == 0 and "resuming" in out, "exit %d\n%s" % (rc, out))
        same(os.path.join(d, "big30.bin"), F30)
        check(os.listdir(d) == ["big30.bin"], "afterwards: %s" % os.listdir(d))

        # a stream: segments in a folder of their own
        lines, plain = ["#EXTM3U", "#EXT-X-TARGETDURATION:4"], b""
        for i in range(8):
            data = os.urandom(40000 + i)
            plain += data
            with open(os.path.join(FIX, "vseg%d.ts" % i), "wb") as f:
                f.write(data)
            lines += ["#EXTINF:4.0,", "vseg%d.ts?kbps=50" % i]
        with open(os.path.join(FIX, "sight.m3u8"), "w") as f:
            f.write("\n".join(lines + ["#EXT-X-ENDLIST"]) + "\n")
        with open(os.path.join(WORK, "sight.ts"), "wb") as f:
            f.write(plain)
        d = outdir("sighthls-old" if old else "sighthls")
        w, names = start(d, BASE + "/r/sight.m3u8", "-c", "1")
        check(names == ["sight.ulhls"], "in the folder: %s" % names)
        have = [int(n[:-4]) for n in os.listdir(os.path.join(w, "sight.ulhls")) if n.endswith(".seg")]
        check(have, "no segment in 3 s")
        if old:
            shutil.move(os.path.join(w, "sight.ulhls"), os.path.join(d, "sight.ulhls"))
            os.rmdir(w)
        clear_log()
        rc, out, _ = run(["-d", d, BASE + "/r/sight.m3u8"])
        check(rc == 0, "exit %d\n%s" % (rc, out))
        same(os.path.join(d, "sight.ts"), os.path.join(WORK, "sight.ts"))
        check(os.listdir(d) == ["sight.ts"], "afterwards: %s" % os.listdir(d))
        asked = [r["path"] for r in requests_log()]
        again = [i for i in have if any("vseg%d.ts" % i in p for p in asked)]
        check(not again, "segments %s were there and were loaded again: %s" % (again, asked))


@test
def folder_without_permission():
    """The message gives the reason, not that a file in the hidden folder was not found."""
    with open(os.path.join(FIX, "locked.m3u8"), "w") as f:
        f.write("#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXTINF:4,\nthree.bin\n#EXT-X-ENDLIST\n")
    d = outdir("locked")
    if oskit.WIN:
        subprocess.check_call(["icacls", d, "/deny", "*S-1-1-0:(WD,AD)"], stdout=subprocess.DEVNULL)
    else:
        os.chmod(d, 0o500)
    try:
        if not oskit.WIN and os.access(d, os.W_OK):
            return "skipped (this user may write everywhere)"
        for name in ("three.bin", "locked.m3u8"):
            rc, out, _ = run(["-R", "0", "-d", d, BASE + "/r/" + name])
            check(rc == 1 and "(%d)" % (5 if oskit.WIN else 13) in out, "%s: exit %d\n%s" % (name, rc, out))
    finally:
        if oskit.WIN:
            subprocess.check_call(["icacls", d, "/remove:d", "*S-1-1-0"], stdout=subprocess.DEVNULL)
        else:
            os.chmod(d, 0o700)


@test
def many_at_once_in_one_folder():
    """Whoever ends last removes the hidden folder; nobody loses it while starting."""
    d = outdir("crowd")
    src = make("crowd.bin", 200000, seed=8)
    ps = []
    for k in range(40):
        ps.append(subprocess.Popen([EXE, "-R", "1", "-d", d, "-o", "f%d.bin" % k, BASE + "/r/crowd.bin"],
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=ENV))
        if len(ps) >= 8:
            p = ps.pop(0)
            out = p.communicate(timeout=60)[0].decode("utf-8", "replace")
            check(p.returncode == 0, "exit %d\n%s" % (p.returncode, out))
    for p in ps:
        out = p.communicate(timeout=60)[0].decode("utf-8", "replace")
        check(p.returncode == 0, "exit %d\n%s" % (p.returncode, out))
    check(sorted(os.listdir(d)) == sorted("f%d.bin" % k for k in range(40)), "in the folder: %s" % os.listdir(d))
    for k in range(40):
        same(os.path.join(d, "f%d.bin" % k), src)


@test
def clean_up_what_was_left_behind():
    """--clean: lists the unfinished data, deletes it after a "y", never a running download's or a finished file."""
    d = outdir("clean")
    wd = os.path.join(d, oskit.WORK_DIR)
    p = subprocess.Popen([EXE, "-c", "4", "-d", d, BASE + "/r/big30.bin?kbps=300"], stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL, env=ENV)
    try:
        part = os.path.join(wd, "big30.bin.ulpart")
        end = time.time() + 15
        while not os.path.exists(part) and time.time() < end:
            time.sleep(0.2)
        finished = ["keep.txt", "film.mp4", os.path.join("Video", "film.f-video.mp4")]
        gone = [os.path.join(oskit.WORK_DIR, n) for n in ("gone.mp4.ulpart", "gone.mp4.ulstate", "clip.f-video.mp4",
                "show 1.5.ulhls/000001.seg", "show 1.5.ulhls/stream.txt", "show 1.5.ullock")]
        gone += ["old.zip.ulpart", "old.zip.ulstate", "older.ulhls/000000.seg", os.path.join("Video", oskit.WORK_DIR, "x.ts")]
        for n in finished + gone:
            f = os.path.join(d, n)
            os.makedirs(os.path.dirname(f), exist_ok=True)
            with open(f, "wb") as h:
                h.write(b"x" * 3000)

        def clean(answer):
            r = subprocess.run([EXE, "--clean", "-d", d], input=answer, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               env=ENV, timeout=30)
            return r.returncode, r.stdout.decode("utf-8", "replace")
        for answer in (b"", b"n\n", b"y\n"):
            rc, out = clean(answer)
            check(rc == 0, "exit %d\n%s" % (rc, out))
            for n in ("gone", "clip", "show 1.5", "old", "older", "x"):
                check("\n  %s  (" % n in out.replace("\r", ""), "%s is not named:\n%s" % (n, out))
            check("big30" not in out and "keep" not in out and "film" not in out, out)
            left = [n for n in gone if os.path.exists(os.path.join(d, n))]
            check(left == ([] if answer.startswith(b"y") else gone), "answer %r, still there: %s" % (answer, left))
        check(all(os.path.exists(os.path.join(d, n)) for n in finished), "a finished file is gone: %s" % os.listdir(d))
        check(os.path.exists(part) and p.poll() is None, "the running download was disturbed")
        check(not os.path.exists(os.path.join(d, "Video", oskit.WORK_DIR)), "an empty folder is left")
        rc, out = clean(b"y\n")
        check(rc == 0 and "Nothing to clean up" in out, "exit %d\n%s" % (rc, out))
        check(p.wait(120) == 0, "the running download failed")
        same(os.path.join(d, "big30.bin"), F30)
        check(not os.path.exists(wd), "an empty folder is left")
    finally:
        if p.poll() is None:
            p.kill()


def ctrlc_helper():
    """Windows needs a small program to send a Ctrl+C; None = it cannot be built"""
    helper = os.path.join(WORK, "sendctrlc.exe")
    if oskit.WIN and not os.path.exists(helper):
        if not oskit.compiler():
            return None
        oskit.build_tool("sendctrlc", helper)
    return helper


@test
def ctrl_c_pause_and_resume():
    helper = ctrlc_helper()
    if not helper:
        return "skipped (no gcc)"
    d = outdir("ctrlc")
    p = oskit.popen_console([EXE, "-c", "4", "-d", d, BASE + "/r/big30.bin?kbps=1500"], env=ENV)
    time.sleep(3)
    oskit.ctrl_c(p, helper)
    try:
        rc = p.wait(15)
    except subprocess.TimeoutExpired:
        p.kill()
        raise Fail("did not stop within 15 s of Ctrl+C")
    check(rc == 2, "paused download should exit with 2, got %d" % rc)
    check(os.path.exists(oskit.work(os.path.join(d, "big30.bin")) + ".ulstate"), "no state saved on pause")
    rc, out, _ = run(["-c", "4", "-d", d, BASE + "/r/big30.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "big30.bin"), F30)


@test
def queue_with_one_failure():
    d = outdir("queue")
    lst = os.path.join(WORK, "list.txt")
    with open(lst, "w", encoding="utf-8-sig") as f:
        f.write("# comment\n%s/r/three.bin\n\n%s/status/404\n%s/r/s1023.bin\n" % (BASE, BASE, BASE))
    rc, out, _ = run(["-d", d, "-i", lst])
    check(rc == 1, "a failed item must make the exit code 1 (got %d)" % rc)
    same(os.path.join(d, "three.bin"), F3)
    same(os.path.join(d, "s1023.bin"), SIZES[1023])


@test
def sites_that_refuse_browser_names():
    """A site that turns away programs calling themselves a browser (429 or 403) is asked once more under
    Open Download Accelerator's own name - unless the user chose the name."""
    d = outdir("ownname")
    for code in ("429", "403"):
        clear_log()
        rc, out, dt = run(["-d", d, "-o", code + ".bin", BASE + "/nobrowser/three.bin?code=" + code])
        check(rc == 0, "%s: exit %d\n%s" % (code, rc, out))
        same(os.path.join(d, code + ".bin"), F3)
        names = [r["ua"] for r in requests_log()]
        check("Mozilla" in names[0] and names[1:] and all(n.startswith("OpenDownloadAccelerator/") for n in names[1:]),
              "names used: %r" % names)
    clear_log()
    rc, out, _ = run(["-d", d, "-o", "own.bin", "-U", "Mozilla-like/1", BASE + "/nobrowser/three.bin?code=403"])
    names = {r["ua"] for r in requests_log()}
    check(rc == 1 and names == {"Mozilla-like/1"}, "the user's own name was replaced: %r\n%s" % (names, out))
    clear_log()
    rc, out, _ = run(["-d", d, BASE + "/status/403"])
    n = len(requests_log())
    check(rc == 1 and "403" in out and n == 2, "a plain 403: exit %d, %d requests\n%s" % (rc, n, out))


@test
def waits_as_long_as_the_server_asks():
    """429 with Retry-After: 4 - the next try comes after 4 seconds, not after 1."""
    d = outdir("later")
    rc, out, dt = run(["-d", d, "-U", "test/1", BASE + "/later/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    check(4 <= dt < 15, "took %.1f s" % dt)
    same(os.path.join(d, "three.bin"), F3)


@test
def speed_limit():
    d = outdir("limit")
    rc, out, dt = run(["-c", "4", "-l", "1M", "-d", d, BASE + "/r/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    check(dt >= 2.3, "3 MB at 1 MB/s finished in %.1fs" % dt)
    same(os.path.join(d, "three.bin"), F3)


@test
def already_downloaded_is_skipped():
    d = outdir("again")
    run(["-d", d, BASE + "/r/three.bin"])
    rc, out, _ = run(["-d", d, BASE + "/r/three.bin"])
    check(rc == 0 and "Already downloaded" in out, out)
    check(sorted(os.listdir(d)) == ["three.bin"], "duplicate created: %s" % os.listdir(d))


@test
def file_is_dated_when_downloaded():
    """The server says 2019; the saved file must carry today's date (created and modified)."""
    d = outdir("dated")
    t0 = time.time()
    rc, out, _ = run(["-d", d, BASE + "/old/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    p = os.path.join(d, "three.bin")
    st = os.stat(p)
    check(abs(st.st_mtime - t0) < 120, "modified date is %s, not now" % time.ctime(st.st_mtime))
    check(abs(st.st_ctime - t0) < 120, "created date is %s, not now" % time.ctime(st.st_ctime))


@test
def already_downloaded_checks_the_version():
    """Re-run = skipped; a same-sized but different file on the server = downloaded again."""
    d = outdir("version")
    src = make("version.bin", 300000, seed=11)
    rc, out, _ = run(["-d", d, BASE + "/r/version.bin"])
    check(rc == 0, "first download: exit %d\n%s" % (rc, out))
    rc, out, _ = run(["-d", d, BASE + "/r/version.bin"])
    check(rc == 0 and "Already downloaded" in out, "re-run should be skipped:\n" + out)
    time.sleep(1.1)                                  # new mtime -> new ETag
    with open(src, "r+b") as f:
        f.write(os.urandom(1000))
    rc, out, _ = run(["-d", d, BASE + "/r/version.bin"])
    check(rc == 0 and "Already downloaded" not in out, "changed file must be downloaded again:\n" + out)
    same(os.path.join(d, "version (1).bin"), src)


@test
def http_trace_hides_secrets():
    """ODA_HTTP_TRACE logs the exchange but never cookie/authorization values."""
    d = outdir("trace")
    log = os.path.join(WORK, "http-trace.txt")
    env = dict(ENV, ODA_HTTP_TRACE=log)
    p = subprocess.run([EXE, "-d", d, "-b", "sid=TOPSECRET", "-H", "Authorization: Bearer ALSOSECRET",
                        BASE + "/r/three.bin"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, timeout=60)
    check(p.returncode == 0, "exit %d" % p.returncode)
    text = open(log, encoding="utf-8").read()
    check("GET /r/three.bin" in text and "< HTTP/1." in text, "trace incomplete:\n" + text[:500])
    check("Cookie: <" in text and "Authorization: <" in text, "secret headers not listed:\n" + text[:800])
    check("TOPSECRET" not in text and "ALSOSECRET" not in text, "a secret value leaked into the trace")


@test
def long_and_unicode_paths():
    d = os.path.join(outdir("long"), *(["very long folder name ঝ"] * 12))
    check(len(d) > 260, "path not long enough for the test")
    rc, out, _ = run(["-c", "4", "-d", d, BASE + "/r/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(oskit.long_path(os.path.join(d, "three.bin")), F3)


@test
def hls_aes128():
    if shutil.which("openssl") is None:
        return "skipped (no openssl)"
    hdir = os.path.join(FIX, "hls")
    os.makedirs(hdir, exist_ok=True)
    key = bytes(range(16))
    with open(os.path.join(FIX, "hls.key"), "wb") as f:
        f.write(key)
    plain = b""
    lines = ["#EXTM3U", "#EXT-X-TARGETDURATION:4", "#EXT-X-MEDIA-SEQUENCE:7",
             '#EXT-X-KEY:METHOD=AES-128,URI="/r/hls.key"']
    for i in range(6):
        seg = os.urandom(50000 + i * 777)
        plain += seg
        src = os.path.join(WORK, "seg%d.bin" % i)
        with open(src, "wb") as f:
            f.write(seg)
        subprocess.run(["openssl", "enc", "-aes-128-cbc", "-K", key.hex(), "-iv", "%032x" % (7 + i),
                        "-in", src, "-out", os.path.join(FIX, "hseg%d.ts" % i)], check=True)
        lines += ["#EXTINF:4.0,", "hseg%d.ts" % i]
    lines.append("#EXT-X-ENDLIST")
    with open(os.path.join(FIX, "aes.m3u8"), "w") as f:
        f.write("\n".join(lines) + "\n")
    expected = os.path.join(WORK, "hls-expected.bin")
    with open(expected, "wb") as f:
        f.write(plain)
    d = outdir("hls")
    rc, out, _ = run(["-d", d, BASE + "/r/aes.m3u8"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "aes.ts"), expected)


@test
def hls_names_and_cleanup():
    """'clip.mp4.m3u8' is saved as 'clip.ts' (not 'clip.mp4.ts'), no cache folder is left
    behind, and the same link again never overwrites the first file."""
    lines = ["#EXTM3U", "#EXT-X-TARGETDURATION:4"]
    plain = b""
    for i in range(4):
        data = os.urandom(40000 + i * 333)
        plain += data
        with open(os.path.join(FIX, "cseg%d.ts" % i), "wb") as f:
            f.write(data)
        lines += ["#EXTINF:4.0,", "cseg%d.ts" % i]
    lines.append("#EXT-X-ENDLIST")
    with open(os.path.join(FIX, "clip.mp4.m3u8"), "w") as f:
        f.write("\n".join(lines) + "\n")
    expected = os.path.join(WORK, "clip-expected.bin")
    with open(expected, "wb") as f:
        f.write(plain)
    d = outdir("hlsnames")
    rc, out, _ = run(["-d", d, BASE + "/r/clip.mp4.m3u8"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "clip.ts"), expected)
    check(os.listdir(d) == ["clip.ts"],
          "the segment cache folder was left behind: %s" % os.listdir(d))
    first = sha(os.path.join(d, "clip.ts"))
    with open(os.path.join(FIX, "cseg0.ts"), "wb") as f:      # the stream changed meanwhile
        f.write(os.urandom(40000))
    rc, out, _ = run(["-d", d, BASE + "/r/clip.mp4.m3u8"])
    check(rc == 0, "second run: exit %d\n%s" % (rc, out))
    check(sha(os.path.join(d, "clip.ts")) == first, "the first download was overwritten")
    check(os.path.exists(os.path.join(d, "clip (1).ts")),
          "the second run should be 'clip (1).ts': %s" % os.listdir(d))
    bad = [f for f in os.listdir(d) if f == oskit.WORK_DIR or f.endswith(".ulhls") or ".mp4." in f]
    check(not bad, "leftovers / double extensions: %s" % bad)


@test
def hls_output_name():
    """-o names a stream too; its type still comes from what the stream holds."""
    for n in range(2):
        with open(os.path.join(FIX, "named%d.seg" % n), "wb") as f:
            f.write(b"G" * 188 * 50)
    with open(os.path.join(FIX, "named.m3u8"), "w") as f:
        f.write("#EXTM3U\n#EXT-X-TARGETDURATION:6\n" + "".join("#EXTINF:6,\nnamed%d.seg\n" % n for n in range(2)) +
                "#EXT-X-ENDLIST\n")
    d = outdir("hlsname")
    for given in ("My film", "video 1.5.mp4", "x.m3u8"):
        rc, out, _ = run(["-d", d, "-o", given, BASE + "/r/named.m3u8"])
        check(rc == 0, "exit %d\n%s" % (rc, out))
    check(sorted(os.listdir(d)) == ["My film.ts", "named.ts", "video 1.5.ts"], os.listdir(d))


@test
def hls_same_name_at_the_same_time():
    """Two different streams with the same file name downloaded at the same time (a CDN
    that names every video '1080p.av1.mp4.m3u8'): each gets its own name and segment
    folder - the second must not delete the first one's segments ('disk full?' at the join)."""
    lines = ["#EXTM3U", "#EXT-X-TARGETDURATION:4"]
    plain = b""
    for i in range(6):
        data = os.urandom(40000 + i)
        plain += data
        with open(os.path.join(FIX, "dseg%d.ts" % i), "wb") as f:
            f.write(data)
        lines += ["#EXTINF:4.0,", "dseg%d.ts?kbps=100" % i]     # slow: the two runs overlap
    lines.append("#EXT-X-ENDLIST")
    with open(os.path.join(FIX, "dup.m3u8"), "w") as f:
        f.write("\n".join(lines) + "\n")
    expected = os.path.join(WORK, "dup-expected.bin")
    with open(expected, "wb") as f:
        f.write(plain)
    d = outdir("hlsdup")
    # two links -> two streams to Open Download Accelerator (different playlist URLs), same name "dup"
    a = subprocess.Popen([EXE, "-c", "1", "-d", d, BASE + "/r/dup.m3u8"], stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, env=ENV)
    time.sleep(1.0)
    b = subprocess.Popen([EXE, "-c", "1", "-d", d, BASE + "/redir/1/dup.m3u8"], stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, env=ENV)
    out_a = a.communicate(timeout=120)[0].decode("utf-8", "replace")
    out_b = b.communicate(timeout=120)[0].decode("utf-8", "replace")
    check(a.returncode == 0, "first run: exit %d\n%s" % (a.returncode, out_a))
    check(b.returncode == 0, "second run: exit %d\n%s" % (b.returncode, out_b))
    same(os.path.join(d, "dup.ts"), expected, "first download")
    same(os.path.join(d, "dup (1).ts"), expected, "second download")
    check(not [f for f in os.listdir(d) if f == oskit.WORK_DIR or f.endswith((".ulhls", ".ulpart"))], "leftovers: %s" % os.listdir(d))


@test
def hls_same_name_started_together():
    """Eight streams with one name started at the same moment ("start all"): the name is taken
    before anything else is loaded, so each gets its own; none stops with an error."""
    with open(os.path.join(FIX, "tseg.ts"), "wb") as f:
        f.write(b"G" * 188 * 400)
    with open(os.path.join(FIX, "tmedia.m3u8"), "w") as f:
        f.write("#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXTINF:4,\ntseg.ts\n#EXTINF:4,\ntseg.ts?kbps=100\n#EXT-X-ENDLIST\n")
    with open(os.path.join(FIX, "together.m3u8"), "w") as f:
        f.write("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=800000\ntmedia.m3u8\n")
    d = outdir("hlstogether")
    ps = [subprocess.Popen([EXE, "-d", d, BASE + "/r/together.m3u8?n=%d" % i], stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, env=ENV) for i in range(8)]
    outs = [p.communicate(timeout=120)[0].decode("utf-8", "replace") for p in ps]
    bad = [o for p, o in zip(ps, outs) if p.returncode != 0]
    check(not bad, "%d of 8 failed:\n%s" % (len(bad), bad[0] if bad else ""))
    check(sorted(os.listdir(d)) == sorted(["together.ts"] + ["together (%d).ts" % i for i in range(1, 8)]), os.listdir(d))
    check(all(os.path.getsize(os.path.join(d, n)) == 188 * 800 for n in os.listdir(d)), "a file is not complete")


@test
def update_check_against_github():
    """--check-update against a fake GitHub API (#11): a newer release and its setup are found;
    the same or an older version is "latest"; a broken answer fails cleanly; a setup link
    outside the project's releases is ignored."""
    def check_update(path):
        env = dict(ENV, ODA_UPDATE_URL=BASE + path)
        p = subprocess.run([EXE, "--check-update"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, timeout=60)
        return p.returncode, p.stdout.decode("utf-8", "replace")
    rc, out = check_update("/release/9.9.9")
    check(rc == 0 and "9.9.9 is available" in out and (BASE + "/r/three.bin") in out, "newer: %d\n%s" % (rc, out))
    own = subprocess.check_output([EXE, "--version"], env=ENV).decode().split()[-1]
    rc, out = check_update("/release/" + own)
    check(rc == 0 and "latest version" in out, "same: %d\n%s" % (rc, out))
    rc, out = check_update("/release/1.2.9")
    check(rc == 0 and "latest version" in out, "older: %d\n%s" % (rc, out))
    rc, out = check_update("/release-bad")
    check(rc == 1 and "Could not check" in out, "broken answer: %d\n%s" % (rc, out))
    rc, out = check_update("/release/9.9.9?evil=1")
    check(rc == 0 and "9.9.9 is available" in out and "setup:" not in out, "foreign setup link: %d\n%s" % (rc, out))


def zone_of(path):
    """The mark Windows keeps with a downloaded file ("" = none)."""
    try:
        with open(path + ":Zone.Identifier", encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


@test
def finished_files_get_the_attachment_check():
    """Windows' attachment check (antivirus + "from the internet" mark) runs on finished files;
    the address kept with the file has no password or query in it."""
    if not oskit.WIN:
        return "skipped (Windows only)"
    d = outdir("scan")
    open(os.path.join(d, "probe"), "w").close()
    try:
        with open(os.path.join(d, "probe:x"), "w"):
            pass
    except OSError:
        return "skipped (no NTFS streams here)"
    url = "http://user:hunter2@127.0.0.1:%d/r/three.bin?token=SECRET" % PORT
    rc, out, _ = run(["-d", d, "-o", "three.bin", url])
    check(rc == 0, "failed:\n" + out)
    same(os.path.join(d, "three.bin"), F3)
    z = zone_of(os.path.join(d, "three.bin"))
    check("ZoneId=3" in z, "no internet mark: %r" % z)
    check("SECRET" not in z and "hunter2" not in z, "the mark leaks a secret: %r" % z)
    # and the "already downloaded" check still knows the file
    rc, out, _ = run(["-d", d, "-o", "three.bin", url])
    check(rc == 0 and os.listdir(d).count("three.bin") == 1 and not os.path.exists(os.path.join(d, "three (1).bin")),
          "downloaded again:\n" + out)
    # a folder whose path is too long for Windows' check: checked under a short second name
    deep = os.path.join(d, *(["very long folder name"] * 12))
    rc, out, _ = run(["-d", deep, "-o", "three.bin", url])
    check(rc == 0, "failed:\n" + out)
    check("ZoneId=3" in zone_of(oskit.long_path(os.path.join(deep, "three.bin"))), "no internet mark on a long path:\n" + out)
    check(os.listdir(oskit.long_path(deep)) == ["three.bin"] and
          not [f for r, _, fs in os.walk(oskit.long_path(d)) for f in fs if f.startswith("oda-check")], "the second name was left behind")


@test
def categories_sort_by_type():
    """--categories: a video into Video\\, a document into Documents\\, an unknown type into
    the folder itself, a stream into Video\\; without the option everything stays put (#1)."""
    d = outdir("cats")
    for name in ("movie.mp4", "report.pdf", "data.xyz"):
        rc, out, _ = run(["-d", d, "--categories", BASE + "/cd/three.bin?name=" + name])
        check(rc == 0, "%s: exit %d\n%s" % (name, rc, out))
    same(os.path.join(d, "Video", "movie.mp4"), F3, "video")
    same(os.path.join(d, "Documents", "report.pdf"), F3, "document")
    same(os.path.join(d, "data.xyz"), F3, "unknown type")
    lines = ["#EXTM3U", "#EXT-X-TARGETDURATION:4"]
    for i in range(3):
        with open(os.path.join(FIX, "catseg%d.ts" % i), "wb") as f:
            f.write(os.urandom(20000))
        lines += ["#EXTINF:4.0,", "catseg%d.ts" % i]
    lines.append("#EXT-X-ENDLIST")
    with open(os.path.join(FIX, "catstream.m3u8"), "w") as f:
        f.write("\n".join(lines) + "\n")
    rc, out, _ = run(["-d", d, "--categories", BASE + "/r/catstream.m3u8"])
    check(rc == 0, "stream: exit %d\n%s" % (rc, out))
    check(os.path.exists(os.path.join(d, "Video", "catstream.ts")), "stream not in Video: %s" % os.listdir(d))
    d2 = outdir("nocats")
    rc, out, _ = run(["-d", d2, BASE + "/cd/three.bin?name=movie.mp4"])
    check(rc == 0 and os.listdir(d2) == ["movie.mp4"], "without --categories: %s" % os.listdir(d2))


@test
def hls_wrong_key_fails():
    """A wrong AES-128 key fails the download instead of saving garbage as finished."""
    if shutil.which("openssl") is None:
        return "skipped (no openssl)"
    key = bytes(range(16))
    with open(os.path.join(FIX, "wrong.key"), "wb") as f:
        f.write(bytes(range(16, 32)))
    lines = ["#EXTM3U", "#EXT-X-TARGETDURATION:4",
             '#EXT-X-KEY:METHOD=AES-128,URI="/r/wrong.key",IV=0x00000000000000000000000000000001']
    for i in range(3):
        src = os.path.join(WORK, "wk%d.bin" % i)
        with open(src, "wb") as f:
            f.write(os.urandom(30000 + i))
        subprocess.run(["openssl", "enc", "-aes-128-cbc", "-K", key.hex(), "-iv", "%032x" % 1,
                        "-in", src, "-out", os.path.join(FIX, "wkseg%d.ts" % i)], check=True)
        lines += ["#EXTINF:4.0,", "wkseg%d.ts" % i]
    lines.append("#EXT-X-ENDLIST")
    with open(os.path.join(FIX, "wrongkey.m3u8"), "w") as f:
        f.write("\n".join(lines) + "\n")
    d = outdir("hlswrongkey")
    rc, out, _ = run(["-d", d, BASE + "/r/wrongkey.m3u8"])
    check(rc != 0, "a wrong key must fail the download\n%s" % out)
    check("decryption failed" in out, "no decryption error reported:\n%s" % out)
    check(not os.path.exists(os.path.join(d, "wrongkey.ts")), "garbage was saved as the result")


@test
def disposition_parameter_names_are_exact():
    """'xfilename=' and a 'filename=' inside another quoted value are not the file name."""
    d = outdir("cdexact")
    h = 'attachment; xfilename="evil.exe"; title="a filename=bad.exe b"; filename="good.bin"'
    rc, out, _ = run(["-d", d, BASE + "/cdraw/three.bin?h=" + urllib.parse.quote(h)])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "good.bin"), F3)
    check(os.listdir(d) == ["good.bin"], "unexpected files: %s" % os.listdir(d))


@test
def planted_tool_in_download_folder_is_never_run():
    """A downloaded 'yt-dlp.exe' sitting in the current folder must not be executed."""
    if not oskit.compiler():
        return "skipped (no gcc)"
    d = outdir("planted")
    exe = os.path.join(d, oskit.prog("yt-dlp"))
    oskit.build_tool("marker", exe)
    shutil.copy(exe, os.path.join(d, oskit.prog("ffmpeg")))
    rc, out, _ = run([BASE + "/page"], cwd=d)            # a web page -> would look for yt-dlp
    check(not os.path.exists(exe + ".ran"), "the planted yt-dlp.exe was executed!")
    check("web page" in out, "expected the 'web page' message:\n" + out)


@test
def stale_state_after_no_range_run():
    """ranges -> killed; server stops supporting ranges -> killed; ranges again."""
    d = outdir("stale")
    src = make("toggle.bin", 6 * 1024 * 1024, seed=7)
    url = BASE + "/toggle/toggle.bin?kbps=300"
    flag = os.path.join(FIX, "_norange")
    try:
        for norange in (False, True):
            if norange:
                open(flag, "w").close()
            p = subprocess.Popen([EXE, "-c", "4", "-d", d, url], stdout=subprocess.DEVNULL,
                                 stderr=subprocess.DEVNULL, env=ENV)
            time.sleep(3)
            p.kill()
            p.wait()
    finally:
        if os.path.exists(flag):
            os.remove(flag)
    rc, out, _ = run(["-c", "4", "-d", d, BASE + "/toggle/toggle.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "toggle.bin"), src)


@test
def pause_while_connection_stalled():
    """Ctrl+C while some connections hang must stop quickly and cleanly."""
    helper = ctrlc_helper()
    if not helper:
        return "skipped (no gcc)"
    d = outdir("stall")
    p = oskit.popen_console([EXE, "-c", "4", "-t", "60", "-d", d, BASE + "/stall/big30.bin"], env=ENV)
    time.sleep(4)
    t0 = time.time()
    oskit.ctrl_c(p, helper)
    try:
        rc = p.wait(20)
    except subprocess.TimeoutExpired:
        p.kill()
        raise Fail("still running 20 s after Ctrl+C (blocked on a stalled connection)")
    dt = time.time() - t0
    check(rc == 2, "expected exit 2 (paused), got %d (0x%08x)" % (rc, rc & 0xFFFFFFFF))
    check(dt < 8, "pausing took %.1f s" % dt)
    check(os.path.exists(oskit.work(os.path.join(d, "big30.bin")) + ".ulstate"), "no state saved")


@test
def stuck_connection_does_not_hold_up_the_download():
    """One connection goes silent: the others take its part over, nobody waits for the timeout (#17)."""
    d = outdir("stuck")
    rc, out, dt = run(["-c", "4", "-t", "60", "-d", d, BASE + "/stuck/big30.bin?kbps=3000"], timeout=90)
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "big30.bin"), F30)
    check(dt < 25, "took %.1f s: waited for the stuck connection" % dt)


@test
def very_slow_line_still_gets_there():
    """1 KB/s per connection is slow, not stuck: work must not be passed around without end (#17)."""
    d = outdir("slowline")
    src = make("tiny.bin", 1100 * 1024, seed=5)
    clear_log()
    p = subprocess.Popen([EXE, "-c", "2", "-t", "60", "-d", d, BASE + "/drip/tiny.bin"], stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL, env=ENV)
    try:
        p.wait(90)
    except subprocess.TimeoutExpired:
        p.kill()
        raise Fail("no end in sight after 90 s")
    same(os.path.join(d, "tiny.bin"), src)
    n = len([r for r in requests_log() if r["path"].startswith("/drip/")])
    check(n < 12, "%d requests for two connections" % n)


@test
def server_that_goes_silent_ends_in_an_error():
    """Every connection hangs: the download fails after its retries, with the progress kept."""
    d = outdir("silent")
    rc, out, dt = run(["-c", "4", "-t", "5", "-R", "1", "-d", d, BASE + "/silent/big30.bin"], timeout=120)
    check(rc == 1 and "failed" in out, "exit %d\n%s" % (rc, out))
    check(os.path.exists(oskit.work(os.path.join(d, "big30.bin")) + ".ulstate"), "no state saved")


@test
def server_that_limits_connections():
    """Two at a time, 503 for more: the refused ones leave the others alone and stop asking (#17)."""
    d = outdir("limit")
    clear_log()
    rc, out, dt = run(["-c", "8", "-d", d, BASE + "/limit/big30.bin?kbps=4000"], timeout=90)
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "big30.bin"), F30)
    n = len([r for r in requests_log() if r["path"].startswith("/limit/")])
    check(n < 30, "%d requests to a server that lets two in" % n)


@test
def credentials_not_forwarded_across_hosts():
    d = outdir("auth")
    clear_log()
    rc, out, _ = run(["-d", d, "-H", "Authorization: Bearer SECRET", "-H", "X-Keep: yes",
                      BASE + "/xhost/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    log = requests_log()
    first = [r for r in log if r["path"].startswith("/xhost/")]
    other = [r for r in log if r["host"].startswith("localhost")]
    check(first and first[0]["auth"] == "Bearer SECRET", "Authorization not sent to its own host")
    check(other and all(r["auth"] is None for r in other), "Authorization leaked to another host")


@test
def site_cookie_carries_within_a_download():
    """A cookie the server sets on a redirect is sent with every later request of that
    download (all connections); one it deletes (Max-Age=0) is not."""
    d = outdir("sitecookie")
    clear_log()
    rc, out, _ = run(["-d", d, "-c", "4", BASE + "/setcookie/three.bin"])
    check(rc == 0, "exit %d\n%s" % (rc, out))
    same(os.path.join(d, "three.bin"), F3)
    gated = [r for r in requests_log() if r["path"].startswith("/needcookie/")]
    check(len(gated) >= 2, "expected several requests to the gated file, saw %d" % len(gated))
    check(all("ulgate=open" in (r["cookie"] or "") for r in gated), "the site cookie was not sent every time")
    check(not any("ulgone" in (r["cookie"] or "") for r in gated), "a deleted cookie was sent")


@test
def empty_input_list_is_an_error():
    lst = os.path.join(WORK, "empty-list.txt")
    with open(lst, "w") as f:
        f.write("# nothing here\n\n")
    rc, out, _ = run(["-i", lst], timeout=20, stdin=subprocess.DEVNULL)
    check(rc == 1 and "no links" in out, "exit %d\n%s" % (rc, out))


@test
def native_host_protocol():
    """Talk to oda.exe the way Chrome does (4-byte length + JSON)."""
    import struct

    def exchange(payloads):
        p = subprocess.Popen([EXE, "chrome-extension://ednpijjpophhlcbidanppgjliblinjga/"],
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=ENV)
        data = b"".join(struct.pack("<I", len(x)) + x for x in payloads)
        out, _ = p.communicate(data, timeout=30)
        res = []
        while len(out) >= 4:
            n = struct.unpack("<I", out[:4])[0]
            res.append(json.loads(out[4:4 + n]))
            out = out[4 + n:]
        return p.returncode, res

    rc, res = exchange([b'{"action":"ping"}', b'{"action":"nope"}', b'not json',
                        json.dumps({"action": "download", "url": "javascript:alert(1)"}).encode()])
    check(res[0].get("ok") is True and "version" in res[0], "ping failed: %s" % res)
    check(res[1].get("ok") is False and res[2].get("ok") is False, "bad requests must be refused: %s" % res)
    check(res[3].get("ok") is False, "javascript: link must be refused: %s" % res)
    # verify: a captured browser download is only accepted when Open Download Accelerator can
    # really get the file (refusals are answered before any job is created)
    rc, res = exchange([json.dumps({"action": "download", "url": BASE + "/status/403", "verify": True}).encode(),
                        json.dumps({"action": "download", "url": BASE + "/page", "filename": "report.pdf",
                                    "verify": True}).encode()])
    check(res[0].get("ok") is False and res[0].get("status") == 403, "403 must be refused: %s" % res[0])
    check(res[1].get("ok") is False and "web page" in res[1].get("error", ""), "a login page must be refused: %s" % res[1])
    # the answer to a form: asking for the link alone gives something else than the browser's file
    ask = {"action": "download", "url": BASE + "/form/report.zip", "filename": "report.zip", "verify": True}
    rc, res = exchange([json.dumps(dict(ask, **more)).encode() for more in (
        {}, {"size": 1200000, "mime": "application/zip"}, {"mime": "application/zip"},
        {"url": BASE + "/r/three.bin", "filename": "three.bin", "size": 2999999})])
    check(not any(r.get("ok") for r in res) and len(res) == 4, "another file must be refused: %s" % res)
    # the video's qualities (#9): without yt-dlp a clear "no", never a hang; other links refused
    rc, res = exchange([json.dumps({"action": "formats", "url": BASE + "/videopage/clip.mp4"}).encode(),
                        json.dumps({"action": "formats", "url": "file:///C:/Windows/win.ini"}).encode()])
    check(res[0].get("ok") is False and "yt-dlp" in res[0].get("error", ""), "formats without yt-dlp: %s" % res[0])
    check(res[1].get("ok") is False, "formats of a file: link must be refused: %s" % res[1])
    # an oversized length prefix must not crash or hang the host
    p = subprocess.Popen([EXE, "chrome-extension://x/"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=ENV)
    p.communicate(struct.pack("<I", 0x7FFFFFFF) + b"{}", timeout=10)
    check(p.returncode is not None, "host hung on a huge length")


@test
def data_of_an_earlier_name_is_taken_over():
    """Called U-loader up to 1.3.0, Open Download Manager in 1.4.0: that data folder is copied once, never changed."""
    if not oskit.WIN:
        return "skipped (Windows only)"
    take_over_data("U-loader", "ULOADER-LIST 1", [])
    take_over_data("Open Download Manager", "ODM-LIST 1", ["U-loader"])      # the newest name counts


def take_over_data(old_name, first_line, older):
    import struct
    appdata = os.path.join(WORK, "appdata " + old_name)
    old, new = os.path.join(appdata, old_name), os.path.join(appdata, "Open Download Accelerator")
    files = {"settings.txt": b"# window settings\ndir=D:\\x\n", "downloads.txt": first_line.encode() * 5000}
    for name in older:
        os.makedirs(os.path.join(appdata, name))
        with open(os.path.join(appdata, name, "older.txt"), "w") as f:
            f.write(name)
    os.makedirs(os.path.join(old, "a folder"))
    for n, data in files.items():
        with open(os.path.join(old, n), "wb") as f:
            f.write(data)
    env = {k: v for k, v in ENV.items() if k not in ("ODA_DATA", "ODM_DATA", "ULOADER_DATA")}
    env["APPDATA"] = appdata
    msg = b'{"action":"ping"}'

    def ping():                                      # writes browser.txt into the data folder
        p = subprocess.Popen([EXE, "chrome-extension://ednpijjpophhlcbidanppgjliblinjga/"],
                             stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=env)
        return p, struct.pack("<I", len(msg)) + msg
    running = [ping() for _ in range(6)]             # all at once: one copies, nobody sees half of it
    for p, data in running:
        p.communicate(data, timeout=30)
    for folder in (old, new):
        for n, data in files.items():
            check(open(os.path.join(folder, n), "rb").read() == data, "%s differs in %s" % (n, folder))
    check(os.path.exists(os.path.join(new, "browser.txt")), "the new folder is not used")
    check(sorted(os.listdir(old)) == ["a folder", "downloads.txt", "settings.txt"], "old folder changed: %s" % os.listdir(old))
    check(sorted(os.listdir(new)) == ["browser.txt", "downloads.txt", "settings.txt"], "new folder: %s" % os.listdir(new))
    check(sorted(os.listdir(appdata)) == sorted(["Open Download Accelerator", old_name] + older), "left over: %s" % os.listdir(appdata))
    # only once: what is deleted in the new folder does not come back
    os.remove(os.path.join(new, "downloads.txt"))
    p, data = ping()
    p.communicate(data, timeout=30)
    check(not os.path.exists(os.path.join(new, "downloads.txt")), "copied a second time")


# ----------------------------------------------------------------------
def main():
    print("Open Download Accelerator tests: %s (run as a private copy)\nwork dir: %s\n" % (EXE_UNDER_TEST, WORK))
    passed = failed = skipped = 0
    for fn in TESTS:
        if ONLY and ONLY not in fn.__name__:
            continue
        t0 = time.time()
        try:
            note = fn()
            if isinstance(note, str) and note.startswith("skipped"):
                skipped += 1
                print("  SKIP  %-36s %s" % (fn.__name__, note))
            else:
                passed += 1
                print("  PASS  %-36s %5.1fs" % (fn.__name__, time.time() - t0))
        except Exception as e:  # noqa: BLE001 - report everything
            failed += 1
            msg = str(e) if isinstance(e, Fail) else traceback.format_exc()
            print("  FAIL  %-36s %5.1fs\n        %s" % (fn.__name__, time.time() - t0,
                                                       msg.strip().replace("\n", "\n        ")[:3000]))
        sys.stdout.flush()
    srv.kill()
    print("\n%d passed, %d failed, %d skipped" % (passed, failed, skipped))
    if not failed:
        shutil.rmtree(WORK, ignore_errors=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
