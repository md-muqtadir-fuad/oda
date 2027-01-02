# Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
"""yt-dlp bridge / process-launch tests.   python -I t_ytdlp.py [name-substring ...]
Needs adv\\harness\\fake_ytdlp2.exe (gcc -O1 -municode fake_ytdlp2.c -o fake_ytdlp2.exe)."""
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import *  # noqa

FAKE = os.path.join(ADV, "harness", oskit.prog("fake_ytdlp2"))


def setup(name):
    d = fresh_dir("yt_" + name)
    for sub in ("srv", "out", "bin", "tools", "cwd"):
        os.makedirs(os.path.join(d, sub))
    exe = os.path.join(d, "bin", oskit.prog("oda"))       # private copy: nothing next to it
    shutil.copy(EXE, exe)
    return d, exe


def env_with_fake(d, out_text, extra=None):
    tools = os.path.join(d, "tools")
    shutil.copy(FAKE, os.path.join(tools, oskit.prog("yt-dlp")))
    op = os.path.join(d, "ytout.txt")
    open(op, "wb").write(out_text.encode("utf-8"))
    e = {"PATH": tools + os.pathsep + os.environ["PATH"], "FAKE_YTDLP_OUT": op,
         "FAKE_YTDLP_LOG": os.path.join(d, "ytlog.txt")}
    if extra:
        e.update(extra)
    return e


def t_vext_traversal():
    d, exe = setup("vext")
    srv = os.path.join(d, "srv")
    make_file_fast(os.path.join(srv, "v.bin"), 3000, 1)
    make_file_fast(os.path.join(srv, "a.bin"), 2000, 2)
    S = Server(srv)
    try:
        txt = ulvid([S.url("/f/v.bin"), S.url("/f/a.bin")], vext="x\\..\\..\\..\\ESCAPED_VIDEO.bin",
                    aext="m4a", title="Title", vid="abc")
        out = os.path.join(d, "out")
        rc, o, el, to = run(["--ytdlp", "-d", out, "https://example.com/watch"], os.path.join(d, "cwd"), 60,
                            env=env_with_fake(d, txt), exe=exe)
        esc = [os.path.join(r, f) for r, _, fs in os.walk(RUNS) for f in fs if "ESCAPED" in f]
        report("yt-dlp video ext with ..\\ (vext not sanitized)", not any(not p.startswith(out) for p in esc),
               "rc=%s files outside -d: %s" % (rc, [p for p in esc if not p.startswith(out)]))
        for p in esc:
            os.remove(p)
    finally:
        S.stop()


def t_title_newline():
    d, exe = setup("titlenl")
    srv = os.path.join(d, "srv")
    make_file_fast(os.path.join(srv, "real.bin"), 3000, 1)
    make_file_fast(os.path.join(srv, "other.bin"), 3000, 2)
    S = Server(srv)
    try:
        # the title itself contains a line break and a link: it must stay part of the title
        txt = ulvid([S.url("/f/real.bin")], title="Cool clip\n%s" % S.url("/f/other.bin"), vid="abc")
        out = os.path.join(d, "out")
        rc, o, el, to = run(["--ytdlp", "-d", out, "https://example.com/watch"], os.path.join(d, "cwd"), 60,
                            env=env_with_fake(d, txt), exe=exe)
        reqs = [l.split()[1] for l in S.requests()]
        report("title containing a newline + URL", not any("other.bin" in r for r in reqs),
               "rc=%s server saw: %s; files=%s" % (rc, reqs, os.listdir(out)))
    finally:
        S.stop()


def t_cmdline_roundtrip():
    """URL / -f / headers with quotes, backslashes and spaces must reach yt-dlp unchanged"""
    d, exe = setup("cmdline")
    cases = {
        "url": 'https://youtube.com/watch?v=a"b\\" --exec calc \\\\"',
        "fmt": 'best[height<=720]" --exec "calc',
        "hdr": 'X-A: a\\"b c\\\\',
    }
    rc, o, el, to = run(["-f", cases["fmt"], "-H", cases["hdr"], cases["url"]], os.path.join(d, "cwd"), 60,
                        env=env_with_fake(d, ""), exe=exe)
    log = open(os.path.join(d, "ytlog.txt"), encoding="utf-8").read().splitlines()
    argv = [l.split("=", 1)[1] for l in log if l.startswith("ARGV[")]
    ok = cases["url"] in argv and cases["fmt"] in argv and cases["hdr"] in argv and "--exec" not in argv
    report("yt-dlp argv round trip (quotes/backslashes)", ok, "argv=%s" % argv[1:])


def t_planted_ytdlp():
    """a hostile server names its file yt-dlp.exe; the next video/HTML link runs it"""
    d, exe = setup("planted")
    srv = os.path.join(d, "srv")
    shutil.copy(FAKE, os.path.join(srv, "payload.exe"))
    S = Server(srv)
    try:
        import urllib.parse
        cwd = os.path.join(d, "cwd")
        u1 = S.url("/f/payload.exe?cd=" + urllib.parse.quote('attachment; filename="%s"' % oskit.prog("yt-dlp")))
        u2 = S.url("/html")
        e = {"PATH": os.environ["PATH"]}
        rc, o, el, to = run([u1, u2], cwd, 60, env=e, exe=exe)
        ran = os.path.exists(os.path.join(cwd, oskit.prog("yt-dlp") + ".ran"))
        report("downloaded yt-dlp.exe in cwd gets executed", not ran,
               "rc=%s files in cwd=%s ; %s" % (rc, sorted(os.listdir(cwd)), tail(o, 2)))
    finally:
        S.stop()


def t_quality_args():
    """-q 720 asks yt-dlp for at most 720p, -q audio for the sound only (#3)"""
    d, exe = setup("quality")
    seen = {}
    for q in ("720", "audio"):
        log = os.path.join(d, "ytlog.txt")
        if os.path.exists(log):
            os.remove(log)
        run(["-q", q, "https://www.youtube.com/watch?v=x"], os.path.join(d, "cwd"), 60, env=env_with_fake(d, ""), exe=exe)
        argv = [l.split("=", 1)[1] for l in open(log, encoding="utf-8").read().splitlines() if l.startswith("ARGV[")]
        seen[q] = argv[argv.index("-f") + 1] if "-f" in argv else None
    ok = seen["720"] and "height<=720" in seen["720"] and seen["audio"] and seen["audio"].startswith("ba")
    report("quality reaches yt-dlp (-q 720, -q audio)", bool(ok), "formats=%s" % seen)


def t_two_videos_one_name():
    """two different videos under the same name (-o, or the same title): the second one is not "already downloaded"
    and does not take the first one's place; the same video again is"""
    d, exe = setup("onename")
    srv = os.path.join(d, "srv")
    for i, n in enumerate(("aaa.bin", "bbb.bin")):
        make_file_fast(os.path.join(srv, n), 50000, i + 1)
    S = Server(srv)
    try:
        for label, title, opts in (("-o lecture", "Title %s", ["-o", "lecture"]), ("the same title", "Video by someone", [])):
            out = os.path.join(d, "out-" + label.split()[-1])

            def get(vid):
                one = ulvid([S.url("/f/%s.bin" % vid)], ext="mp4", title=title % vid if "%s" in title else title, vid=vid)
                return run(["--ytdlp", "-d", out] + opts + ["https://example.com/watch?v=" + vid], os.path.join(d, "cwd"), 60,
                           env=env_with_fake(d, one), exe=exe)[:2]

            def have():
                return sorted(sha(os.path.join(out, f)) for f in os.listdir(out) if os.path.isfile(os.path.join(out, f)))
            want = [sha(os.path.join(srv, n)) for n in ("aaa.bin", "bbb.bin")]
            get("aaa")
            first = have()
            rc, o = get("bbb")
            both = have()
            rc2, o2 = get("bbb")
            report("two videos, %s: both are kept" % label, first == want[:1] and rc == 0 and both == sorted(want),
                   "rc=%s %s %s" % (rc, sorted(os.listdir(out)), tail(o, 2)))
            report("... the second one again: already there", rc2 == 0 and have() == sorted(want) and "lready" in str(o2),
                   "rc=%s %s %s" % (rc2, sorted(os.listdir(out)), tail(o2, 2)))
    finally:
        S.stop()


def t_output_name_without_extension():
    """-o clip gets the video's extension; two streams are merged into a name ffmpeg can tell the format of"""
    d, exe = setup("outname")
    srv = os.path.join(d, "srv")
    for i, n in enumerate(("v.bin", "a.bin")):
        make_file_fast(os.path.join(srv, n), 3000, i)
    S = Server(srv)
    try:
        out = os.path.join(d, "out")
        one = ulvid([S.url("/f/v.bin")], ext="mp4", title="T", vid="1")
        for given in ("one", "two.webm", "three.bin"):
            run(["--ytdlp", "-d", out, "-o", given, "https://example.com/watch"], os.path.join(d, "cwd"), 60,
                env=env_with_fake(d, one), exe=exe)
        files = sorted(os.listdir(out))
        report("-o without an extension: the video's is added", files == ["one.mp4", "three.bin", "two.webm"], files)

        two = ulvid([S.url("/f/v.bin"), S.url("/f/a.bin")], ext="mp4", vext="mp4", aext="m4a", title="T", vid="1")
        env = env_with_fake(d, two)
        shutil.copy(FAKE, os.path.join(d, "tools", oskit.prog("ffmpeg")))
        merged = []
        for given in ("clip", "clip.v2", "clip.MKV"):
            run(["--ytdlp", "-d", out, "-o", given, "https://example.com/watch"], os.path.join(d, "cwd"), 60, env=env, exe=exe)
            log = open(os.path.join(d, "ytlog.txt"), encoding="utf-8").read().splitlines()     # ffmpeg ran last
            merged.append(log[-1].replace("/", "\\").rsplit("\\", 1)[-1])
        report("-o for a merged video: an extension ffmpeg knows", merged == ["clip.mp4", "clip.v2.mp4", "clip.MKV"], merged)
    finally:
        S.stop()


def t_clean_up_while_joining():
    """--clean in another window while ffmpeg joins picture and sound: both are in use"""
    d, exe = setup("cleanjoin")
    srv = os.path.join(d, "srv")
    for i, n in enumerate(("v.bin", "a.bin")):
        make_file_fast(os.path.join(srv, n), 3000, i)
    S = Server(srv)
    try:
        out = os.path.join(d, "out")
        env = env_with_fake(d, ulvid([S.url("/f/v.bin"), S.url("/f/a.bin")], ext="mp4", vext="mp4", aext="m4a", title="T", vid="1"))
        env["FAKE_YTDLP_MS"] = "4000"
        ff = os.path.join(d, "tools", oskit.prog("ffmpeg"))
        shutil.copy(FAKE, ff)
        p = subprocess.Popen([exe, "--ytdlp", "-d", out, "-o", "clip", "https://example.com/watch"], cwd=os.path.join(d, "cwd"),
                             env=dict(os.environ, **env), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        end = time.time() + 40
        while not os.path.exists(ff + ".ran") and time.time() < end:
            time.sleep(0.1)
        work = os.path.join(out, oskit.WORK_DIR)
        before = sorted(os.listdir(work))
        r = subprocess.run([exe, "--clean", "-d", out], input=b"y\n", stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30)
        text = r.stdout.decode("utf-8", "replace")
        after = sorted(os.listdir(work))
        joining = p.poll() is None
        p.wait(60)
        report("--clean leaves files alone that ffmpeg is joining", joining and len(before) == 2 and after == before
               and "running right now" in text, "before=%s after=%s joining=%s\n%s" % (before, after, joining, text))
    finally:
        S.stop()


def t_formats_heights():
    """the native host's "formats" answer: the heights yt-dlp lists, highest first, once each (#9)"""
    import json
    import struct
    d, exe = setup("formats")
    env = dict(os.environ)
    env.update(env_with_fake(d, "WARNING: something\nULHEIGHTS\t[144, null, 1080, 720, 1080, 360, 99999]\n"))
    msg = json.dumps({"action": "formats", "url": "https://www.youtube.com/watch?v=x"}).encode()
    p = subprocess.Popen([exe, "chrome-extension://ednpijjpophhlcbidanppgjliblinjga/"], stdin=subprocess.PIPE,
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env, cwd=os.path.join(d, "cwd"))
    out, _ = p.communicate(struct.pack("<I", len(msg)) + msg, timeout=60)
    reply = json.loads(out[4:4 + struct.unpack("<I", out[:4])[0]]) if len(out) >= 4 else None
    report("native host lists the video's qualities", reply == {"ok": True, "heights": [1080, 720, 360, 144]},
           "reply=%s" % reply)


def t_outdated_ytdlp_updates_and_retries():
    """a video yt-dlp can no longer find: Open Download Accelerator runs yt-dlp -U and tries once more (#10);
    when -U finds nothing newer, it gives up instead of looping"""
    d, exe = setup("selfupdate")
    srv = os.path.join(d, "srv")
    make_file_fast(os.path.join(srv, "v.bin"), 5000, 7)
    S = Server(srv)
    try:
        upd = os.path.join(d, "update.txt")
        open(upd, "w").write("Updating to stable@2099.01.01 ...\nUpdated yt-dlp to stable@2099.01.01 from yt-dlp/yt-dlp\n")
        out2 = os.path.join(d, "ytout2.txt")
        open(out2, "wb").write(ulvid([S.url("/f/v.bin")], ext="bin", title="fixed", vid="1").encode())
        extra = {"FAKE_YTDLP_RC": "1", "FAKE_YTDLP_UPDATE_OUT": upd, "FAKE_YTDLP_OUT2": out2}
        broken = "ERROR: [youtube] x: Requested format is not available\n"
        out = os.path.join(d, "out")
        rc, o, el, to = run(["--ytdlp", "-d", out, "https://www.youtube.com/watch?v=x"], os.path.join(d, "cwd"), 60,
                            env=env_with_fake(d, broken, extra), exe=exe)
        got = os.path.exists(os.path.join(out, "fixed [1].bin"))
        report("outdated yt-dlp: updated and retried", rc == 0 and got and "updating it and trying again" in o,
               "rc=%s files=%s %s" % (rc, os.listdir(out) if os.path.isdir(out) else None, tail(o, 3)))

        # nothing newer: one -U, then the error - no loop
        d2, exe2 = setup("selfupdate_none")
        rc, o, el, to = run(["--ytdlp", "-d", os.path.join(d2, "out"), "https://www.youtube.com/watch?v=x"],
                            os.path.join(d2, "cwd"), 60, env=env_with_fake(d2, broken, {"FAKE_YTDLP_RC": "1"}), exe=exe2)
        report("yt-dlp already current: no retry loop", rc == 1 and not to and o.count("updating it and trying again") == 1,
               "rc=%s %.1fs %s" % (rc, el, tail(o, 3)))
    finally:
        S.stop()


def t_unsolved_puzzle_updates_ytdlp():
    """yt-dlp finds the video but cannot solve YouTube's puzzle although Deno is there: update yt-dlp and look
    again; with nothing newer, take what was found - and never tell the user to install Deno"""
    puzzle = ("WARNING: [youtube] x: n challenge solving failed: Some formats may be missing. "
              "Ensure you have a supported JavaScript runtime and challenge solver script distribution installed.\n")
    for newer in (True, False):
        d, exe = setup("puzzle_%s" % newer)
        srv = os.path.join(d, "srv")
        make_file_fast(os.path.join(srv, "v.bin"), 5000, 7)
        S = Server(srv)
        try:
            upd = os.path.join(d, "update.txt")
            open(upd, "w").write("Updated yt-dlp to stable@2099.01.01 from yt-dlp/yt-dlp\n" if newer else
                                 "yt-dlp is up to date (stable@2099.01.01 from yt-dlp/yt-dlp)\n")
            out2 = os.path.join(d, "ytout2.txt")
            open(out2, "wb").write(ulvid([S.url("/f/v.bin")], ext="bin", title="second", vid="1").encode())
            env = env_with_fake(d, puzzle + ulvid([S.url("/f/v.bin")], ext="bin", title="first", vid="1"),
                                {"FAKE_YTDLP_UPDATE_OUT": upd, "FAKE_YTDLP_OUT2": out2})
            shutil.copy(FAKE, os.path.join(d, "tools", oskit.prog("deno")))
            out = os.path.join(d, "out")
            rc, o, el, to = run(["--ytdlp", "-d", out, "https://www.youtube.com/watch?v=x"], os.path.join(d, "cwd"), 60,
                                env=env, exe=exe)
            files = os.listdir(out) if os.path.isdir(out) else None
            report("unsolved YouTube puzzle, %s yt-dlp" % ("a newer" if newer else "no newer"),
                   rc == 0 and files == ["second [1].bin" if newer else "first [1].bin"] and
                   "nstall Deno" not in o and ("A newer yt-dlp usually helps" in o) == (not newer),
                   "rc=%s files=%s %s" % (rc, files, tail(o, 3)))
        finally:
            S.stop()


TESTS = [t_unsolved_puzzle_updates_ytdlp, t_vext_traversal, t_title_newline, t_cmdline_roundtrip, t_planted_ytdlp, t_quality_args, t_formats_heights,
         t_two_videos_one_name, t_output_name_without_extension, t_clean_up_while_joining,
         t_outdated_ytdlp_updates_and_retries]

if __name__ == "__main__":
    sel = sys.argv[1:]
    for t in TESTS:
        if sel and not any(s in t.__name__ for s in sel):
            continue
        try:
            t()
        except Exception as ex:
            import traceback
            traceback.print_exc()
            report(t.__name__, False, "harness exception: %r" % ex)
    print("\n%d tests, %d failed" % (len(RESULTS), len([r for r in RESULTS if not r[1]])))
