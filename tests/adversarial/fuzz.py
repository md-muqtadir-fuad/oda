#!/usr/bin/env python3
# Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
"""Random and damaged input for everything that reads from the internet or from files:

    python tests/adversarial/fuzz.py [rounds] [seed]

Builds fuzz.c, fuzz_torrent.c and (Linux) fuzz_http.c with the sources and runs them at the same
time; exit code 0 = no crash and no wrong result. On Linux AddressSanitizer and UBSan watch, and
./build-linux.sh has to have run once before (it fetches and compiles Mbed TLS; WORK as there).
"""
import glob
import os
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.dirname(HERE))
import oskit  # noqa: E402

SHARED = ["util", "http", "ftp", "engine", "hls", "extract", "torrent", "task", "host"]
POSIX = ["inflate", "os", "tls", "win32", "winhttp"]
# the sources a test contains itself, so that it can call what is private in them
TESTS = {"fuzz": ["util", "http", "engine", "hls", "extract", "task", "host", "os"],
         "fuzz_torrent": ["torrent"]}
if not oskit.WIN:
    TESTS["fuzz_http"] = ["winhttp", "inflate"]


def build(name, out):
    src = [os.path.join(HERE, name + ".c")]
    src += [os.path.join(ROOT, "src", s + ".c") for s in SHARED if s not in TESTS[name]]
    cmd = [oskit.compiler(), "-g", "-O1", "-std=gnu11", "-w"]
    if oskit.WIN:
        cmd += ["-fsanitize=undefined", "-fsanitize-undefined-trap-on-error"] + src
        cmd += ["-static", "-l" + " -l".join("winhttp bcrypt ws2_32 shell32 ole32 oleaut32 uuid advapi32".split())]
        cmd = " ".join('"%s"' % c if " " in c and not c.startswith("-l") else c for c in cmd) + ' -o "%s"' % out
    else:
        work = os.environ.get("WORK", os.path.join(ROOT, "build", "linux"))
        tls = os.environ.get("MBEDTLS") or (sorted(glob.glob(os.path.join(work, "mbedtls-*", ""))) or [""])[-1]
        objs = glob.glob(os.path.join(work, "obj-here", "tls-*.o"))
        if not objs:
            sys.exit("run ./build-linux.sh first")
        src += [os.path.join(ROOT, "src", "posix", s + ".c") for s in POSIX if s not in TESTS[name]]
        cmd += ["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-fno-omit-frame-pointer", "-D_GNU_SOURCE",
                "-D_FILE_OFFSET_BITS=64", "-I" + os.path.join(ROOT, "src", "posix"), "-I" + os.path.join(tls, "include"),
                "-I" + os.path.join(tls, "library"), "-DMBEDTLS_CONFIG_FILE=<mbedtls_config.h>"] + src + objs + ["-pthread", "-o", out]
    return subprocess.Popen(cmd)


def main():
    rounds, seed = (sys.argv[1:] + ["20000", str(int(time.time()))][len(sys.argv) - 1:])[:2]
    with tempfile.TemporaryDirectory() as tmp:
        exe = {n: os.path.join(tmp, oskit.prog(n)) for n in TESTS}
        if any([p.wait() for p in [build(n, exe[n]) for n in TESTS]]):
            sys.exit("does not build")
        print("%s rounds, seed %s" % (rounds, seed), flush=True)
        env = dict(os.environ, ODA_DATA=tmp, HOME=tmp, ASAN_OPTIONS="detect_leaks=0")
        run = {n: subprocess.Popen([exe[n], rounds, seed], env=env, cwd=tmp, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
               for n in TESTS}
        bad = 0
        for n, p in run.items():
            out = p.communicate()[0].decode("utf-8", "replace").strip().split("\n")
            bad += p.returncode != 0
            print("%s  %s: %s" % ("FAIL" if p.returncode else "PASS", n, out[-1]))
            if p.returncode:
                print("\n".join("      " + x for x in out[:60]))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
