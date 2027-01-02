# Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
"""What the tests do differently on Windows and Linux (import it with tests/ in sys.path)."""
import os
import shutil
import signal
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
WIN = os.name == "nt"
WORK_DIR = ".oda-temp"


def work(path):
    """where the unfinished data of a download is: work("d/a.bin") + ".ulpart" """
    return os.path.join(os.path.dirname(path), WORK_DIR, os.path.basename(path))


def prog(name):
    """"oda" -> "oda.exe" on Windows"""
    return name + ".exe" if WIN else name


def compiler():
    return shutil.which("gcc") or (None if WIN else shutil.which("cc"))


def build_tool(name, out):
    """tests/tools/<name>.c -> out"""
    subprocess.run([compiler(), "-O2", os.path.join(HERE, "tools", name + ".c"), "-o", out], check=True)


def popen_console(argv, hidden=False, **kw):
    """A program a Ctrl+C can be sent to. "Ignore Ctrl+C" is inherited: when the tests were
    started from a tool that set it, oda would never see the Ctrl+C."""
    if not WIN:
        return subprocess.Popen(argv, preexec_fn=lambda: signal.signal(signal.SIGINT, signal.SIG_DFL), **kw)
    import ctypes
    ctypes.windll.kernel32.SetConsoleCtrlHandler(None, False)
    if hidden:
        si = subprocess.STARTUPINFO()
        si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        si.wShowWindow = 0
        kw["startupinfo"] = si
    return subprocess.Popen(argv, creationflags=subprocess.CREATE_NEW_CONSOLE, **kw)


def ctrl_c(p, helper):
    """helper: tests/tools/sendctrlc.c, built (Windows). Returns 0 when it was sent."""
    if WIN:
        return subprocess.run([helper, str(p.pid)], timeout=15).returncode
    os.kill(p.pid, signal.SIGINT)
    return 0


def run_with_memory(argv, mb, timeout, **kw):
    """a program that may use `mb` MB and no more (Windows) -> exit code, output"""
    import ctypes
    import ctypes.wintypes as W

    class Basic(ctypes.Structure):
        _fields_ = [("a", ctypes.c_int64 * 2), ("flags", W.DWORD), ("b", ctypes.c_size_t * 2), ("c", W.DWORD),
                    ("d", ctypes.c_size_t), ("e", W.DWORD * 2)]

    class Limits(ctypes.Structure):
        _fields_ = [("basic", Basic), ("io", ctypes.c_uint64 * 6), ("process", ctypes.c_size_t), ("job", ctypes.c_size_t),
                    ("peak", ctypes.c_size_t * 2)]
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateJobObjectW.restype = W.HANDLE
    job = W.HANDLE(k.CreateJobObjectW(None, None))
    lim = Limits()
    lim.basic.flags, lim.process = 0x100 | 0x2000, mb << 20      # the memory of the process; it ends with the job
    if not k.SetInformationJobObject(job, 9, ctypes.byref(lim), ctypes.sizeof(lim)):
        raise OSError(ctypes.get_last_error(), "SetInformationJobObject")
    p = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **kw)
    k.AssignProcessToJobObject(job, W.HANDLE(int(p._handle)))
    try:
        out = p.communicate(timeout=timeout)[0]
    finally:
        k.CloseHandle(job)
    return p.returncode, out.decode("utf-8", "replace")


def long_path(p):
    """p, usable by Python when it is longer than 260 characters"""
    return "\\\\?\\" + p if WIN else p


def proc_stats(pid):
    """(open handles, private memory in KB, threads), None = it has ended"""
    if not WIN:
        try:
            with open("/proc/%d/status" % pid) as f:
                st = dict(l.split(":", 1) for l in f if ":" in l)
            return (len(os.listdir("/proc/%d/fd" % pid)), int(st["RssAnon"].split()[0]), int(st["Threads"]))
        except (OSError, KeyError):
            return None
    import ctypes
    import ctypes.wintypes as wt
    k32 = ctypes.windll.kernel32

    class PMC(ctypes.Structure):
        _fields_ = [("cb", wt.DWORD), ("PageFaultCount", wt.DWORD)] + \
                   [(n, ctypes.c_size_t) for n in ("PeakWorkingSetSize", "WorkingSetSize", "QuotaPeakPagedPoolUsage",
                                                   "QuotaPagedPoolUsage", "QuotaPeakNonPagedPoolUsage",
                                                   "QuotaNonPagedPoolUsage", "PagefileUsage", "PeakPagefileUsage")]
    h = k32.OpenProcess(0x1000 | 0x0400 | 0x0010, False, pid)
    if not h:
        return None
    hc = wt.DWORD()
    k32.GetProcessHandleCount(h, ctypes.byref(hc))
    c = PMC()
    c.cb = ctypes.sizeof(c)
    ctypes.windll.psapi.GetProcessMemoryInfo(h, ctypes.byref(c), c.cb)
    k32.CloseHandle(h)
    # thread count via toolhelp
    TH32CS_SNAPTHREAD = 4

    class TE(ctypes.Structure):
        _fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ThreadID", wt.DWORD),
                    ("th32OwnerProcessID", wt.DWORD), ("tpBasePri", ctypes.c_long), ("tpDeltaPri", ctypes.c_long),
                    ("dwFlags", wt.DWORD)]
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)
    te = TE()
    te.dwSize = ctypes.sizeof(te)
    n = 0
    ok = k32.Thread32First(snap, ctypes.byref(te))
    while ok:
        if te.th32OwnerProcessID == pid:
            n += 1
        ok = k32.Thread32Next(snap, ctypes.byref(te))
    k32.CloseHandle(snap)
    return hc.value, c.PagefileUsage // 1024, n
