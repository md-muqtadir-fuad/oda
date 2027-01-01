# Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
"""The dark and the light theme (#20).

  1. first start (no settings file): dark; settings from before there was a theme: light
  2. dark: the window, every dialog, a message box and the menus are dark - screenshots in t5/shots
  3. Settings > Theme switches the open window at once, both ways, and is remembered
  4. the tray icon is the one for the color of the taskbar, whatever theme the window has

"Dark" and "light" are measured on the screenshots: the average brightness, and how much of
the picture is nearly white (a control that stayed light shows up there). In the dialogs every
control with text must also stand out from its background (a check box once went missing).
Run like the other window tests: a test build (ODA_TEST_CLASS) in tests/gui/build/,
with NO oda.exe next to it (the browser window would register the connection).
"""
import ctypes
import ctypes.wintypes as W
import os
import shutil
import subprocess
import sys
import time
import winreg

from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import uitest as U  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.abspath(os.path.join(HERE, "..", ".."))
EXE = os.path.join(HERE, "build", "oda-gui.exe")
FIX = os.path.abspath(os.path.join(HERE, "..", "fixture"))
T = os.path.join(HERE, "t5")
DATA, OUT, JOBS, SHOTS = (os.path.join(T, d) for d in ("data", "out", "jobs", "shots"))
IDM_BROWSERGUIDE, IDC_S_THEME = 40021, 1120
CB_SETCURSEL, CB_SHOWDROPDOWN = 0x014E, 0x014F
results = []


def ok(name, cond, detail=""):
    results.append(bool(cond))
    print(("PASS " if cond else "FAIL ") + name + ("  " + detail if detail else ""), flush=True)


def measure(hwnd, name):
    """(average brightness 0-255, percent of nearly white pixels) of a window's screenshot"""
    path = os.path.join(SHOTS, name + ".png")
    U.capture(hwnd, path)
    h = Image.open(path).convert("L").histogram()
    n = sum(h)
    return sum(i * c for i, c in enumerate(h)) / n, 100.0 * sum(h[225:]) / n


def dark(hwnd, name):
    avg, white = measure(hwnd, name)
    ok("%s is dark" % name, avg < 75 and white < 6, "average %.0f, nearly white %.1f%%" % (avg, white))


def light(hwnd, name):
    avg, white = measure(hwnd, name)
    ok("%s is light" % name, avg > 190 and white > 40, "average %.0f, nearly white %.1f%%" % (avg, white))


def unreadable(dlg, name):
    """Controls of a dialog whose text cannot be seen on its screenshot."""
    img = Image.open(os.path.join(SHOTS, name + ".png")).convert("L")
    o = W.RECT()
    U.user32.GetWindowRect(dlg, ctypes.byref(o))
    bad = []
    proto = ctypes.WINFUNCTYPE(W.BOOL, W.HWND, U.LPARAM)

    def cb(h, lp):
        r = W.RECT()
        U.user32.GetWindowRect(h, ctypes.byref(r))
        text = U.title(h)
        spin = U.class_name(h) == "msctls_updown32"
        if not U.user32.IsWindowVisible(h) or not (text or spin) or r.right - r.left < 4:
            return True
        # inside the control's border
        lo, hi = img.crop((r.left - o.left + 3, r.top - o.top + 3, r.right - o.left - 3, r.bottom - o.top - 3)).getextrema()
        if hi - lo < 90:
            bad.append((text or U.class_name(h), hi - lo))
        return True
    U.user32.EnumChildWindows(dlg, proto(cb), 0)
    return bad


def popup_menu(pid):
    found = []
    proto = ctypes.WINFUNCTYPE(W.BOOL, W.HWND, U.LPARAM)

    def cb(h, lp):
        if U.window_pid(h) == pid and U.class_name(h) == "#32768" and U.user32.IsWindowVisible(h):
            found.append(h)
        return True
    U.user32.EnumWindows(proto(cb), 0)
    return found[0] if found else None


def readable(dlg, name):
    bad = unreadable(dlg, name)
    ok("%s: every control can be read" % name, not bad, repr(bad) if bad else "")


def close_dialog(pid, dlg, button=U.IDCANCEL):
    U.user32.PostMessageW(dlg, U.WM_COMMAND, button, 0)
    U.wait_for(lambda: not U.user32.IsWindow(dlg), 5, what="dialog closed")


def saved(key):
    with open(os.path.join(DATA, "settings.txt"), encoding="utf-8") as f:
        return dict(ln.rstrip("\n").split("=", 1) for ln in f if "=" in ln).get(key)


def taskbar():
    """what Windows' Settings say about the taskbar (dark when they say nothing)"""
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize") as k:
            return "light" if winreg.QueryValueEx(k, "SystemUsesLightTheme")[0] else "dark"
    except OSError:
        return "dark"


def pick_theme(main, pid, index):
    U.command(main, "SETTINGS")
    sd = U.find_dialog(pid, "Settings", 5)
    U.user32.SendMessageW(U.user32.GetDlgItem(sd, IDC_S_THEME), CB_SETCURSEL, index, 0)
    close_dialog(pid, sd, 1)
    time.sleep(0.7)


def look_at_everything(p, main, check, prefix):
    """every window Open Download Accelerator has, with `check` (dark or light)"""
    check(main, prefix + "main")
    U.command(main, "ADD")
    d = U.find_dialog(p.pid, "Add download", 5)
    time.sleep(0.5)
    check(d, prefix + "add")
    readable(d, prefix + "add")
    close_dialog(p.pid, d)
    U.command(main, "SETTINGS")
    d = U.find_dialog(p.pid, "Settings", 5)
    time.sleep(0.6)
    check(d, prefix + "settings")
    readable(d, prefix + "settings")
    close_dialog(p.pid, d)
    U.command(main, IDM_BROWSERGUIDE)
    d = U.find_dialog(p.pid, "Add Open Download Accelerator to your browser", 5)
    time.sleep(0.4)
    check(d, prefix + "browser")
    readable(d, prefix + "browser")
    close_dialog(p.pid, d)
    U.user32.PostMessageW(main, 0x007B, U.listview(main), -1)            # WM_CONTEXTMENU
    m = U.wait_for(lambda: popup_menu(p.pid), 5, what="context menu")
    time.sleep(0.5)
    check(m, prefix + "menu")
    U.user32.PostMessageW(m, U.WM_KEYDOWN, 0x1B, 0)
    U.wait_for(lambda: not popup_menu(p.pid), 5, what="menu closed")
    U.command(main, "DELETEFILE")
    d = U.find_dialog(p.pid, "Open Download Accelerator", 5)
    time.sleep(0.4)
    check(d, prefix + "message")
    readable(d, prefix + "message")
    ok(prefix + "message: its text can be read", len(U.dlg_text(d, 0xFFFF) or "") > 10, repr(U.dlg_text(d, 0xFFFF)))
    n = U.item_count(main)
    close_dialog(p.pid, d)
    ok(prefix + "message: Cancel changes nothing", U.item_count(main) == n)


def main():
    shutil.rmtree(T, ignore_errors=True)
    for d in (DATA, OUT, JOBS, SHOTS):
        os.makedirs(d)
    port = U.free_port()
    srv = subprocess.Popen([sys.executable, "-I", os.path.join(PROJ, "tests", "server.py"), str(port), FIX,
                            os.path.join(T, "srv.log")], stderr=subprocess.DEVNULL)
    base = "http://127.0.0.1:%d" % port
    time.sleep(0.8)
    # nothing here asks GitHub or runs yt-dlp
    trace = os.path.join(T, "trace.txt")
    env = {"ODA_UPDATE_URL": base + "/release/1.0.0", "ODA_TRACE": trace,
           "PATH": os.pathsep.join(d for d in os.environ.get("PATH", "").split(os.pathsep)
                                   if not os.path.isfile(os.path.join(d, "yt-dlp.exe")))}
    procs = []

    def start():
        p = U.start_gui(EXE, DATA, env_extra=env)
        procs.append(p)
        m = U.find_main()
        time.sleep(2)            # until everything is drawn, also on a busy computer
        return p, m

    def stop(p, m):
        U.command(m, "EXIT")
        p.wait(15)

    try:
        # 1. who gets which theme
        p, m = start()
        d = U.find_dialog(p.pid, "Add Open Download Accelerator to your browser", 8)      # the first start shows it
        time.sleep(0.4)
        dark(d, "first-start-browser")
        close_dialog(p.pid, d)
        dark(m, "first-start-main")
        stop(p, m)
        ok("first start: dark is the default", saved("theme") == "dark", repr(saved("theme")))
        with open(trace, encoding="utf-8", errors="replace") as f:
            tray = [ln.split("tray icon for a ")[1].split()[0] for ln in f if "tray icon for a " in ln]
        ok("the tray icon fits the taskbar", tray == [taskbar()], "%r, taskbar is %s" % (tray, taskbar()))
        with open(os.path.join(DATA, "settings.txt"), "w", encoding="utf-8") as f:
            f.write("dir=%s\nupdates=0\nbrowser_guide=0\n" % OUT)
        p, m = start()
        light(m, "old-settings-main")

        # downloads in different states
        for name, path in (("holiday.mp4", "/r/big.bin"), ("setup.exe", "/status/404"),
                           ("ubuntu.iso", "/r/big30.bin?kbps=120"), ("archive.zip", "/r/big30.bin?kbps=60")):
            U.send_job(m, U.write_job(os.path.join(JOBS, name + ".txt"), url=base + path, dir=OUT, name=name, connections=4))
            time.sleep(0.4)
        time.sleep(3)

        # 2. + 3. light, then dark in the running window, then back
        look_at_everything(p, m, light, "light-")
        pick_theme(m, p.pid, 0)
        ok("switched to dark and remembered", saved("theme") == "dark", repr(saved("theme")))
        look_at_everything(p, m, dark, "dark-")
        U.command(m, "LIMITER")                                          # a pressed toolbar button
        time.sleep(0.8)
        dark(m, "dark-main-limiter")
        U.command(m, "LIMITER")
        stop(p, m)
        p, m = start()
        dark(m, "dark-after-restart")
        pick_theme(m, p.pid, 1)
        light(m, "light-again-main")
        ok("switched to light and remembered", saved("theme") == "light", repr(saved("theme")))
        pick_theme(m, p.pid, 2)
        ok("same as Windows is remembered", saved("theme") == "windows", repr(saved("theme")))
        stop(p, m)
    finally:
        for pr in procs:
            if pr.poll() is None:
                pr.kill()
        srv.kill()
    print("\n%d/%d checks passed" % (sum(results), len(results)))
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
