/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/*
 * Linux: random and damaged web answers and compressed data for src/posix/winhttp.c and
 * inflate.c, over a real socket pair. Nothing may crash or hang. Built and run by fuzz.py.
 */
#include "../../src/posix/winhttp.c"
#include "../../src/posix/inflate.c"
#include <sys/socket.h>

static uint64_t rs = 88172645463325252ULL;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)rs; }
static int rr(int n) { return n > 0 ? (int)(rnd() % (uint32_t)n) : 0; }
static long violations, whole, unpacked;
#define VIOL(...) do { if (violations++ < 20) { printf("VIOLATION: " __VA_ARGS__); printf("\n"); } } while (0)

static const char *t[] = { "HTTP/1.1 200 OK\r\n", "HTTP/1.1 206 x\r\n", "HTTP/1.0 200\r\n", "HTTP/1.1 100 Continue\r\n\r\n", "HTTP/1.1 99999999999 x\r\n", "HTTP/1.1 304 x\r\n", "HTTP/2 200\r\n",
    "\r\n", "\n", "\r", " ", "\t", ":", ";", "Content-Length: ", "Content-Length: 5\r\n", "Content-Length: -5\r\n", "Content-Length: 99999999999999999999\r\n", "5", "0", "Transfer-Encoding: chunked\r\n",
    "Connection: close\r\n", "Connection: keep-alive\r\n", "Content-Encoding: gzip\r\n", "Content-Encoding: deflate\r\n", "Content-Range: bytes 0-4/5\r\n", "Set-Cookie: a=b\r\n", "Location: //x/\r\n",
    "5\r\nhello\r\n", "0\r\n\r\n", "FFFFFFFFFFFFFFFF\r\n", "7FFFFFFFFFFFFFFF\r\n", "-1\r\n", "5;x=y\r\nhello\r\n", "hello", "\xFF\xFE", "ETag: \"x\"\r\n", " more\r\n", "X" };
/* "hello hello hello hello\n": gzip, zlib */
static const unsigned char gz[] = { 31, 139, 8, 0, 0, 0, 0, 0, 2, 3, 203, 72, 205, 201, 201, 87, 200, 64, 39, 184, 0, 0, 136, 89, 11, 24, 0, 0, 0 };

static void gen(sbuf *b)
{
    if (rr(8)) sb_puts(b, t[rr(3)]);
    for (int k = rr(12); k > 0; k--) sb_puts(b, t[rr(sizeof t / sizeof *t)]);
    if (rr(4)) sb_puts(b, "\r\n");
    for (int k = rr(6); k > 0; k--) {
        if (!rr(4)) sb_putn(b, (const char *)gz, sizeof gz - (size_t)(rr(3) ? 0 : rr(sizeof gz)));
        else sb_puts(b, t[rr(sizeof t / sizeof *t)]);
    }
    for (int k = rr(3) ? 0 : rr(5); k > 0 && b->len; k--) b->s[rr((int)b->len)] = (char)rnd();
}

static void fuzz_answers(int it)
{
    HINTERNET s = WinHttpOpen(L"x", WINHTTP_ACCESS_TYPE_NAMED_PROXY, NULL, NULL, 0), h = WinHttpConnect(s, L"h", 80, 0);
    for (int i = 0; i < it; i++) {
        int sv[2];
        if ((socketpair)(AF_UNIX, SOCK_STREAM, 0, sv) != 0) { VIOL("socketpair"); return; }
        sbuf b = { 0 };
        gen(&b);
        if (b.len && send(sv[1], b.s, b.len, 0) != (ssize_t)b.len) VIOL("send");
        HINTERNET r = WinHttpOpenRequest(h, L"GET", L"/", NULL, NULL, NULL, 0);
        hobj *o = obj_get(r, HT_REQUEST);
        o->c = xcalloc(1, sizeof *o->c);
        o->c->fd = sv[0];
        o->c->key = xstrdup("k");
        o->t_recv = 2000;
        o->unpack = rr(2);
        obj_put(o);
        close(sv[1]);
        if (WinHttpReceiveResponse(r, NULL)) {
            DWORD st = 0, n = sizeof st, idx = 0;
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &st, &n, NULL);
            if (st < 100 || st > 999) VIOL("status %u", st);
            wchar_t hv[40];
            static const DWORD q[] = { WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_QUERY_SET_COOKIE, WINHTTP_QUERY_LOCATION, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_QUERY_CONTENT_RANGE };
            for (size_t k = 0; k < 5; k++) { n = sizeof hv; idx = 0; WinHttpQueryHeaders(r, q[k], NULL, hv, &n, &idx); }
            size_t total = 0;
            for (;;) {
                size_t want = 1 + (size_t)rr(rr(2) ? 8 : 70000);
                char *buf = xmalloc(want);               /* exactly that big, for the sanitizer */
                DWORD got = 0, av = 0;
                if (rr(2)) WinHttpQueryDataAvailable(r, &av);
                int ok = WinHttpReadData(r, buf, (DWORD)want, &got);
                free(buf);
                if (got > want) VIOL("%u bytes into %zu", got, want);
                total += got;
                if (!ok || !got) { whole += ok; break; }
                if (total > b.len + (1u << 20)) { VIOL("more bytes than were sent"); break; }
            }
        }
        WinHttpCloseHandle(r);
        sb_free(&b);
    }
    WinHttpCloseHandle(h);
    WinHttpCloseHandle(s);
}

static void fuzz_inflate(int it)
{
    for (int i = 0; i < it; i++) {
        size_t n = rr(2) ? sizeof gz : 1 + (size_t)rr(300), got = 0;
        unsigned char *d = xmalloc(n);
        if (n == sizeof gz) memcpy(d, gz, n);
        else for (size_t k = 0; k < n; k++) d[k] = (unsigned char)rnd();
        if (n != sizeof gz && rr(2)) d[0] = (unsigned char)((d[0] & 0xF8) | 4 | rr(2));         /* a block with codes of its own */
        for (int k = rr(4); k > 0; k--) d[rr((int)n)] = (unsigned char)rnd();
        unsigned char *o = inflate_all(d, n, 1 << 20, &got);
        if (o) { unpacked++; if (got > (1 << 20) + 65536) VIOL("%zu bytes unpacked", got); }
        free(o);
        free(d);
    }
}

int main(int argc, char **argv)
{
    int it = argc > 1 ? atoi(argv[1]) : 20000;
    if (argc > 2) rs ^= strtoull(argv[2], NULL, 10) * 0x9E3779B97F4A7C15ULL;
    fuzz_answers(it);
    fuzz_inflate(it * 10);
    printf("done: %ld violations (%ld answers read to the end, %ld blocks unpacked)\n", violations, whole, unpacked);
    return violations != 0 || !whole || !unpacked;
}
