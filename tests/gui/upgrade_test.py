# Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
"""First start after the program was renamed (U-loader up to version 1.3.0, Open Download Manager in 1.4.0).

  1. the old settings and download list show up in the window
  2. they are in the new folder from then on; the old folder is unchanged
  3. the next start uses the new folder, not the old one again

Run like the other window tests: a test build (ODA_TEST_CLASS) in tests/gui/build/,
with NO oda.exe next to it. %APPDATA% is a scratch folder here.
"""
import os
import shutil
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import uitest as U  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
EXE = os.path.join(HERE, "build", "oda-gui.exe")
T = os.path.join(HERE, "t7")
APPDATA = os.path.join(T, "appdata")
NEW = os.path.join(APPDATA, "Open Download Accelerator")
results = []


def ok(name, cond, detail=""):
    results.append(bool(cond))
    print(("PASS " if cond else "FAIL ") + name + ("  " + detail if detail else ""), flush=True)


def read(*path):
    with open(os.path.join(*path), "rb") as f:
        return f.read()


def upgrade_from(old_name, first_line):
    OLD = os.path.join(APPDATA, old_name)
    print("--- from " + old_name)
    shutil.rmtree(T, ignore_errors=True)
    os.makedirs(OLD)
    listing = first_line + "\n"
    for i, state in enumerate(("done", "paused", "error")):
        listing += "[download]\nurl=http://127.0.0.1:9/%d.bin\nname=%d.bin\ndir=%s\nmode=1\nstate=%s\ntotal=1000\ndone=500\nend\n" % (
            i, i, T, state)
    files = {"downloads.txt": listing.encode(),
             "settings.txt": ("# window settings\ndir=%s\nconnections=5\nupdates=0\nbrowser_guide=0\n" % T).encode()}
    for n, data in files.items():
        with open(os.path.join(OLD, n), "wb") as f:
            f.write(data)
    env = {"APPDATA": APPDATA, "ODA_DATA": "", "ODM_DATA": "", "ULOADER_DATA": ""}

    def start():
        p = U.start_gui(EXE, T, env_extra=env)
        m = U.find_main()
        time.sleep(0.8)
        assert U.window_pid(m) == p.pid
        return p, m

    p, m = start()
    try:
        ok("the old downloads are in the list", U.item_count(m) == 3, str(U.item_count(m)))
        ok("the window has the new name", U.title(m) == "Open Download Accelerator", U.title(m))
        U.command(m, "EXIT")
        p.wait(15)
        ok("the old folder is unchanged", sorted(os.listdir(OLD)) == sorted(files) and all(read(OLD, n) == d for n, d in files.items()))
        ok("the new list has the new first line", read(NEW, "downloads.txt").startswith(b"ODA-LIST 1"))
        ok("the settings came along", b"connections=5" in read(NEW, "settings.txt") and b"theme=light" in read(NEW, "settings.txt"))
        with open(os.path.join(NEW, "downloads.txt"), "wb") as f:
            f.write(b"ODA-LIST 1\n")
        p, m = start()
        ok("the next start uses the new folder", U.item_count(m) == 0, str(U.item_count(m)))
        U.command(m, "EXIT")
        p.wait(15)
    finally:
        if p.poll() is None:
            p.kill()


def main():
    upgrade_from("U-loader", "ULOADER-LIST 1")
    upgrade_from("Open Download Manager", "ODM-LIST 1")
    print("\n%d/%d checks passed" % (sum(results), len(results)))
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
