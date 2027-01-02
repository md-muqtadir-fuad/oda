# Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
"""Open Download Accelerator test server: one HTTP server that can misbehave on purpose.

    python -I tests/server.py PORT ROOTDIR LOGFILE

Every request is logged to LOGFILE as one JSON object per line
(path, Range, Cookie, Host, User-Agent).

Paths (FILE is a file name inside ROOTDIR):
  /r/FILE            byte ranges supported         (?kbps=N throttles each connection)
  /n/FILE            ignores Range, always 200
  /c/FILE            no Content-Length, body ends when the connection closes
  /redir/N/FILE      N redirects, then /r/FILE
  /xhost/FILE        redirect to http://localhost:PORT/r/FILE (a different host)
  /loop              redirects to itself forever
  /drop/FILE         ranges, but every response is cut off after 100-300 KB
  /busy/FILE         every 2nd request answers 503
  /nobrowser/FILE    /r/FILE, but ?code=N (429) for a User-Agent that says Mozilla
  /later/FILE        /r/FILE, but the first request answers 429 with Retry-After: 4
  /cd/FILE?name=X    Content-Disposition: attachment; filename="X"
  /cdstar/FILE?name=X  Content-Disposition with filename*=UTF-8''X
  /cdraw/FILE?h=X    Content-Disposition: X (exactly as given)
  /setcookie/FILE    302 to /needcookie/FILE with Set-Cookie: ulgate=open
  /needcookie/FILE   /r/FILE, but 403 without the ulgate cookie
  /empty             a zero-byte file (ranges supported)
  /page              an HTML page
  /status/CODE       answers with that status code
  /lie/FILE          claims a Content-Length 1000 bytes larger than the file
  /expiring/FILE     /r/FILE, but a sign-in page (200) while ROOT/_expired exists
  /pageonce/FILE     /r/FILE, but the first answer breaks off and the second is a web page
  /longer/FILE       no ranges; the first answer is half the file and breaks off, then all of it
  /gz/FILE           compressed (Content-Encoding: gzip), whatever was asked for
  /cookies/FILE      302 to /r/FILE with three cookies, the second one of 6000 letters
  /widecookie/FILE   302 to http://www.another-shop.com/r/FILE with a cookie for Domain=com
  /form/FILE         a JSON message: the file is only the answer to a form
"""
import gzip
import hashlib
import json
import os
import random
import re
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT, ROOT, LOG = int(sys.argv[1]), sys.argv[2], sys.argv[3]
_lock = threading.Lock()
_seen = {}                    # per path: requests that hung (stuck), being answered (limit)
_busy_counter = [0]


def log(handler):
    rec = {
        "path": handler.path,
        "range": handler.headers.get("Range"),
        "cookie": handler.headers.get("Cookie"),
        "host": handler.headers.get("Host"),
        "ua": handler.headers.get("User-Agent"),
        "referer": handler.headers.get("Referer"),
        "auth": handler.headers.get("Authorization"),
    }
    with _lock:
        with open(LOG, "a", encoding="utf-8") as f:
            f.write(json.dumps(rec) + "\n")


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    # ------------------------------------------------------------------
    def simple(self, code, body=b"", ctype="text/plain", extra=None):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if body:
            self.wfile.write(body)

    def redirect(self, location):
        self.send_response(302)
        self.send_header("Location", location)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def send_file(self, path, ranges=True, kbps=0, cut=None, lie=0, close_delimited=False, extra=None,
                  ctype="application/octet-stream", stall_after=None):
        if not os.path.isfile(path):
            self.simple(404, b"not found")
            return
        size = os.path.getsize(path)
        start, end, status = 0, size - 1, 200
        m = re.match(r"bytes=(\d+)-(\d*)$", self.headers.get("Range") or "")
        if ranges and m:
            start = int(m.group(1))
            end = int(m.group(2)) if m.group(2) else size - 1
            end = min(end, size - 1)
            if start >= size:
                self.simple(416, b"", extra={"Content-Range": "bytes */%d" % size})
                return
            status = 206
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        if ranges:
            self.send_header("Accept-Ranges", "bytes")
        if close_delimited:
            self.send_header("Connection", "close")
            self.close_connection = True
        else:
            self.send_header("Content-Length", str(end - start + 1 + lie))
        if status == 206:
            self.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, size))
        self.send_header("ETag", '"%x-%x"' % (size, int(os.path.getmtime(path))))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        left = end - start + 1
        sent = 0
        delay = (65536 / (kbps * 1024)) if kbps else 0
        try:
            with open(path, "rb") as f:
                f.seek(start)
                while left > 0:
                    chunk = f.read(min(65536, left))
                    if not chunk:
                        break
                    if cut is not None and sent + len(chunk) > cut:
                        self.wfile.write(chunk[: max(0, cut - sent)])
                        self.wfile.flush()
                        self.close_connection = True
                        return
                    self.wfile.write(chunk)
                    sent += len(chunk)
                    left -= len(chunk)
                    if stall_after is not None and sent >= stall_after:
                        self.wfile.flush()
                        time.sleep(600)            # hang: the client must not wait for us
                        return
                    if delay:
                        time.sleep(delay)
        except (ConnectionResetError, ConnectionAbortedError, BrokenPipeError):
            self.close_connection = True

    # ------------------------------------------------------------------
    def do_GET(self):
        log(self)
        url = urllib.parse.urlsplit(self.path)
        q = urllib.parse.parse_qs(url.query)
        parts = [urllib.parse.unquote(p) for p in url.path.split("/") if p]
        kbps = int(q.get("kbps", ["0"])[0] or 0)

        def fpath(name):
            return os.path.join(ROOT, os.path.basename(name))

        if not parts:
            return self.simple(404)
        head = parts[0]
        if head == "r" and len(parts) == 2:
            return self.send_file(fpath(parts[1]), kbps=kbps)
        if head == "n" and len(parts) == 2:
            return self.send_file(fpath(parts[1]), ranges=False, kbps=kbps)
        if head == "c" and len(parts) == 2:
            return self.send_file(fpath(parts[1]), ranges=False, close_delimited=True, kbps=kbps)
        if head == "redir" and len(parts) == 3:
            n = int(parts[1])
            nxt = "/redir/%d/%s" % (n - 1, parts[2]) if n > 1 else "/r/%s" % parts[2]
            return self.redirect(nxt)
        if head == "xhost" and len(parts) == 2:
            return self.redirect("http://localhost:%d/r/%s" % (PORT, parts[1]))
        if head == "release" and len(parts) == 2:
            # GitHub's "latest release" answer for version parts[1] (?evil=1: a setup link elsewhere)
            # (?setup=FILE&size=N: the setup is ROOT/FILE of that size; its SHA-256 is
            # announced as GitHub does, ?sha=bad: a wrong one, ?sha=none: none)
            ver = parts[1]
            sname = q.get("setup", ["three.bin"])[0]
            setup = ("https://evil.example/Open-Download-Accelerator-Setup-%s.exe" % ver if q.get("evil")
                     else "http://127.0.0.1:%d/r/%s" % (PORT, sname))
            ssize = int(q.get("size", ["3000007"])[0])
            sha = q.get("sha", ["good"])[0]
            extra = {"digest": "sha256:" + "0" * 64} if sha == "bad" else {}
            if sha == "good" and os.path.isfile(fpath(sname)):
                with open(fpath(sname), "rb") as f:
                    extra = {"digest": "sha256:" + hashlib.sha256(f.read()).hexdigest()}
            names = ["Open-Download-Accelerator-Setup-%s.exe" % ver] + ["oda-%s-linux-%s.tar.gz" % (ver, a) for a in ("x86_64", "arm64")]
            body = json.dumps({
                "tag_name": "v" + ver, "html_url": "http://127.0.0.1:%d/page" % PORT,
                "author": {"html_url": "https://github.com/someone"},
                "assets": [{"name": "notes.txt", "browser_download_url": "http://127.0.0.1:%d/r/x" % PORT, "size": 1},
                           *({"name": n, "browser_download_url": setup, "size": ssize, **extra} for n in names)],
            }).encode()
            return self.simple(200, body, ctype="application/json")
        if head == "release-bad":
            return self.simple(200, b'{"tag_name": ', ctype="application/json")
        if head == "setcookie" and len(parts) == 2:
            # a gate: sets a cookie on the redirect, the file needs it
            self.send_response(302)
            self.send_header("Location", "/needcookie/%s" % parts[1])
            self.send_header("Set-Cookie", "ulgate=open; Path=/; HttpOnly")
            self.send_header("Set-Cookie", "ulgone=x; Max-Age=0")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if head == "needcookie" and len(parts) == 2:
            if "ulgate=open" not in (self.headers.get("Cookie") or ""):
                return self.simple(403, b"no cookie")
            return self.send_file(fpath(parts[1]), kbps=kbps)
        if head == "loop":
            return self.redirect("/loop")
        if head == "drop" and len(parts) == 2:
            return self.send_file(fpath(parts[1]), cut=random.randint(100, 300) * 1024, kbps=kbps)
        if head == "busy" and len(parts) == 2:
            with _lock:
                _busy_counter[0] += 1
                odd = _busy_counter[0] % 2
            if odd:
                return self.simple(503, b"busy", extra={"Retry-After": "1"})
            return self.send_file(fpath(parts[1]), kbps=kbps)
        if head == "nobrowser" and len(parts) == 2:
            if "Mozilla" in (self.headers.get("User-Agent") or ""):
                return self.simple(int(q.get("code", ["429"])[0]), b"no robots that say they are browsers")
            return self.send_file(fpath(parts[1]), kbps=kbps)
        if head == "later" and len(parts) == 2:
            with _lock:
                first = self.path not in _seen
                _seen[self.path] = 1
            if first:
                return self.simple(429, b"later", extra={"Retry-After": "4"})
            return self.send_file(fpath(parts[1]), kbps=kbps)
        if head in ("cd", "cdslow", "cdstar", "cdraw") and len(parts) == 2:
            name = q.get("name", ["x.bin"])[0]
            if head == "cdraw":
                cd = q.get("h", [""])[0]
            elif head in ("cd", "cdslow"):
                cd = 'attachment; filename="%s"' % name.replace('"', '\\"')
            else:
                cd = "attachment; filename*=UTF-8''%s" % urllib.parse.quote(name, safe="")
            return self.send_file(fpath(parts[1]), extra={"Content-Disposition": cd}, kbps=kbps if head == "cdslow" else 0)
        if head == "empty":
            return self.simple(200, b"", ctype="application/octet-stream")
        if head == "page":
            return self.simple(200, b"<html><body>hello</body></html>", ctype="text/html; charset=utf-8")
        if head == "videopage" and len(parts) == 2:
            html = ('<html><body><video src="/v/%s" preload="auto" muted autoplay></video>'
                    '<a id="dl" href="/r/%s">file</a></body></html>' % (parts[1], parts[1]))
            return self.simple(200, html.encode(), ctype="text/html; charset=utf-8")
        if head == "tagpage" and len(parts) == 2:
            # a player like YouTube's: controls overlay sits on top of the video (?w=&h= size)
            w = int(q.get("w", ["640"])[0])
            h = int(q.get("h", [str(w * 9 // 16)])[0])
            # ?right=1: the player touches the right edge of the window (thumbnail grids)
            pos = "position:absolute;right:0;top:40px;" if q.get("right") else "position:relative;"
            # ?bg=: the page's background; "none" leaves it out; ?scheme=: its color scheme
            bg = re.sub(r"[^a-z0-9]", "", q.get("bg", ["111111"])[0])
            look = "" if bg == "none" else "background:#" + bg
            scheme = re.sub(r"[^a-z ]", "", q.get("scheme", ["normal"])[0])
            html = ('<html style="color-scheme:' + scheme + '"><head><title>Video page</title></head><body style="margin:40px;' + look + '">'
                    '<div style="' + pos + 'width:%dpx;height:%dpx">'
                    '<video id="v" src="/v/%s" style="width:%dpx;height:%dpx;background:#000" muted></video>'
                    '<div id="overlay" style="position:absolute;inset:0;background:transparent"></div>'
                    '</div><p style="color:#ccc">Hover the video.</p></body></html>' % (w, h, parts[1], w, h))
            return self.simple(200, html.encode(), ctype="text/html; charset=utf-8")
        if head == "v" and len(parts) == 2:
            return self.send_file(fpath(parts[1]), extra={"X-Kind": "video"}, ctype="video/mp4")
        if head == "status" and len(parts) == 2:
            return self.simple(int(parts[1]), b"status")
        if head == "old" and len(parts) == 2:
            # a file the server says was last modified in 2019
            return self.send_file(fpath(parts[1]), extra={"Last-Modified": "Tue, 01 Jan 2019 00:00:00 GMT"})
        if head == "expiring" and len(parts) == 2:
            if os.path.exists(os.path.join(ROOT, "_expired")):
                return self.simple(200, b"<!DOCTYPE html><html><body>Please sign in</body></html>", ctype="text/html")
            return self.send_file(fpath(parts[1]), kbps=kbps)
        if head in ("pageonce", "longer") and len(parts) == 2:
            first = (self.headers.get("Range") or "bytes=0-").startswith("bytes=0-")
            with _lock:
                n = _seen[self.path] = _seen.get(self.path, 0) + (1 if first else 0)
            if head == "pageonce":
                if first and n == 2:                # no length: it could be anything
                    self.send_response(200)
                    self.send_header("Content-Type", "text/html")
                    self.send_header("Connection", "close")
                    self.end_headers()
                    self.wfile.write(b"<html><body>Too many downloads, try again later</body></html>" * 20)
                    self.close_connection = True
                    return
                return self.send_file(fpath(parts[1]), cut=100000 if first and n == 1 else None, kbps=kbps)
            if n > 1:
                return self.send_file(fpath(parts[1]), ranges=False)
            with open(fpath(parts[1]), "rb") as f:
                half = f.read()[:os.path.getsize(fpath(parts[1])) // 2]
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(half)))
            self.end_headers()
            self.wfile.write(half[:100000])
            self.close_connection = True
            return
        if head == "gz" and len(parts) == 2:
            with open(fpath(parts[1]), "rb") as f:
                body = gzip.compress(f.read())
            return self.simple(200, body, ctype="text/csv", extra={"Content-Encoding": "gzip"})
        if head in ("cookies", "widecookie") and len(parts) == 2:
            self.send_response(302)
            if head == "cookies":
                self.send_header("Location", "/r/%s" % parts[1])
                for c in ("first=1", "long=" + "x" * 6000, "third=3"):
                    self.send_header("Set-Cookie", c + "; Path=/")
            else:
                self.send_header("Location", "http://www.another-shop.com/r/%s" % parts[1])
                self.send_header("Set-Cookie", "secret=1; Path=/; Domain=com")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if head == "form" and len(parts) == 2:
            return self.simple(200, b'{"error": "use the form"}', ctype="application/json")
        if head == "lie" and len(parts) == 2:
            return self.send_file(fpath(parts[1]), ranges=False, lie=1000)
        if head == "toggle" and len(parts) == 2:
            # range support switched off while ROOT/_norange exists
            ranges = not os.path.exists(os.path.join(ROOT, "_norange"))
            return self.send_file(fpath(parts[1]), ranges=ranges, kbps=kbps)
        if head == "stall" and len(parts) == 2:
            # ranges; any request not starting at 0 sends 64 KB and then hangs
            m = re.match(r"bytes=(\d+)-", self.headers.get("Range") or "")
            if m and int(m.group(1)) > 0:
                return self.send_file(fpath(parts[1]), cut=None, kbps=0, stall_after=65536)
            return self.send_file(fpath(parts[1]), kbps=kbps or 300)
        if head == "drip" and len(parts) == 2:
            # fast up to the last 24 KB of the file's first and second half, those at 1 KB/s
            path = fpath(parts[1])
            size = os.path.getsize(path)
            m = re.match(r"bytes=(\d+)-(\d*)", self.headers.get("Range") or "bytes=0-")
            a, b = int(m.group(1)), int(m.group(2) or size - 1)
            self.send_response(206)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Range", "bytes %d-%d/%d" % (a, b, size))
            self.send_header("Content-Length", str(b - a + 1))
            self.send_header("ETag", '"drip"')
            self.end_headers()
            with open(path, "rb") as f:
                f.seek(a)
                while a <= b:
                    slow = a % (size // 2) >= size // 2 - 24576
                    n = min(1024 if slow else 8192, b - a + 1)
                    try:
                        self.wfile.write(f.read(n))
                        self.wfile.flush()
                    except OSError:
                        self.close_connection = True
                        return
                    a += n
                    if slow:
                        time.sleep(1)
            return
        if head == "silent" and len(parts) == 2:
            # the first answer stops after 64 KB, later requests are never answered
            m = re.match(r"bytes=(\d+)-", self.headers.get("Range") or "")
            if m and int(m.group(1)) > 0:
                time.sleep(600)
                return
            return self.send_file(fpath(parts[1]), stall_after=65536)
        if head == "stuck" and len(parts) == 2:
            # one connection (the first that does not start at 0) sends 64 KB and then hangs; the others work
            m = re.match(r"bytes=(\d+)-", self.headers.get("Range") or "")
            with _lock:
                hang = bool(m) and int(m.group(1)) > 0 and not _seen.get(self.path)
                if hang:
                    _seen[self.path] = 1
            return self.send_file(fpath(parts[1]), kbps=0 if hang else kbps, stall_after=65536 if hang else None)
        if head == "limit" and len(parts) == 2:
            # at most two requests at a time, 503 for more
            with _lock:
                busy = _seen.get(self.path, 0) >= 2
                if not busy:
                    _seen[self.path] = _seen.get(self.path, 0) + 1
            if busy:
                return self.simple(503, b"busy")
            try:
                return self.send_file(fpath(parts[1]), kbps=kbps)
            finally:
                with _lock:
                    _seen[self.path] -= 1
        return self.simple(404, b"unknown test path")


if __name__ == "__main__":
    ThreadingHTTPServer.daemon_threads = True
    ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
