"""Pack the tiny Open Download Manager: the program and its browser extension, nothing else.

    python -I installer/build-tiny.py

Writes installer/out/Open-Download-Manager-Tiny-<version>.zip from odm.exe and odm-gui.exe in the
project folder (build.bat makes them). It must stay below 1 MB, or this fails.
"""
import os
import re
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
LIMIT = 1000 * 1000
TOP = "Open Download Manager/"


def main():
    with open(os.path.join(ROOT, "src", "odm.h"), encoding="utf-8") as f:
        version = re.search(r'#define UL_VERSION\s+"([^"]+)"', f.read()).group(1)
    files = [("odm-gui.exe", "odm-gui.exe"), ("odm.exe", "odm.exe"), ("LICENSE", "LICENSE.txt"),
             ("installer/tiny-readme.txt", "README.txt")]
    for folder, _, names in os.walk(os.path.join(ROOT, "extension")):
        for n in names:
            rel = os.path.relpath(os.path.join(folder, n), ROOT).replace("\\", "/")
            files.append((rel, rel))
    out = os.path.join(HERE, "out", "Open-Download-Manager-Tiny-%s.zip" % version)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for src, name in sorted(files, key=lambda x: x[1]):
            with open(os.path.join(ROOT, src), "rb") as f:
                data = f.read()
            if name.endswith(".txt"):                       # for Windows' editor
                data = data.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
            z.writestr(zipfile.ZipInfo(TOP + name, (2027, 1, 1, 0, 0, 0)), data, zipfile.ZIP_DEFLATED, 9)
    size = os.path.getsize(out)
    print("%s: %d files, %.0f KB" % (os.path.basename(out), len(files), size / 1000))
    if size >= LIMIT:
        sys.exit("too big: the tiny package must stay below 1 MB")


if __name__ == "__main__":
    main()
