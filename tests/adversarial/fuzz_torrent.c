/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/*
 * Random and damaged .torrent files, magnet links and tracker answers: nothing may crash,
 * and no file may land outside the download folder. Built and run by fuzz.py.
 */
#include "../../src/torrent.c"

static uint64_t rs = 88172645463325252ULL;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)rs; }
static int rr(int n) { return n > 0 ? (int)(rnd() % (uint32_t)n) : 0; }
static long violations, parsed;
#define VIOL(...) do { if (violations++ < 20) { printf("VIOLATION: " __VA_ARGS__); printf("\n"); } } while (0)

static void put_str(sbuf *b, const char *s, size_t n) { sb_printf(b, "%u:", (unsigned)n); sb_putn(b, s, n); }
static void put(sbuf *b, const char *s) { put_str(b, s, strlen(s)); }

static const char *names[] = { "a", "..", ".", "", "/", "\\", "../../x", "C:\\x", "/etc/x", ".bash_profile", ".ssh", "nul", "CON.txt",
    "a/b", "..\\..\\y", " ", "...", "\xFF\xFE", "\xE0\xA6\xAC", "long-name-long-name-long-name-long-name-long-name-long-name", "a ", "A", "x.ulbt" };
static const char *nm(void) { return names[rr(sizeof names / sizeof *names)]; }
static const int64_t nums[] = { 0, 1, 16384, 16383, 32768, 7, -1, INT64_MAX, INT64_MIN, 1LL << 40, 65536 };
static int64_t num(void) { return nums[rr(sizeof nums / sizeof *nums)]; }

/* an info dictionary that is mostly right */
static void make_info(sbuf *b)
{
    int64_t total = 0, pl = rr(8) ? 16384 : num();
    sb_putc(b, 'd');
    if (rr(3)) {
        put(b, "files"); sb_putc(b, 'l');
        for (int n = rr(6); n >= 0; n--) {
            int64_t l = rr(12) ? rr(40000) : num();
            if (l > 0 && l < 1 << 20) total += l;      /* (an impossible size is for oda to refuse) */
            sb_putc(b, 'd');
            if (!rr(9)) { put(b, "attr"); put(b, rr(2) ? "p" : "xlh"); }
            put(b, "length"); sb_printf(b, "i%llde", (long long)l);
            put(b, "path"); sb_putc(b, 'l');
            for (int k = rr(4); k >= 0; k--) put(b, nm());
            sb_puts(b, "ee");
        }
        sb_putc(b, 'e');
    } else { total = rr(100000); put(b, "length"); sb_printf(b, "i%llde", (long long)total); }
    put(b, "name"); put(b, nm());
    put(b, "piece length"); sb_printf(b, "i%llde", (long long)pl);
    put(b, "pieces");
    char h[20 * 32];
    for (size_t i = 0; i < sizeof h; i++) h[i] = (char)rnd();
    int np = pl > 0 ? (int)(total / pl + (total % pl != 0)) : 1;
    put_str(b, h, rr(10) ? (size_t)(np > 32 ? 32 : np) * 20 : (size_t)rr(sizeof h));
    sb_putc(b, 'e');
}

/* some bytes changed, cut out, doubled */
static uint8_t *damage(const sbuf *b, size_t *n)
{
    uint8_t *d = xmalloc(b->len ? b->len : 1);
    memcpy(d, b->s, b->len);
    *n = b->len;
    for (int k = rr(3) ? rr(4) : 0; k > 0 && *n > 1; k--) {
        size_t at = (size_t)rr((int)*n);
        switch (rr(3)) {
        case 0: d[at] = (uint8_t)(rr(3) ? "0123456789ilde:-"[rr(16)] : rnd()); break;
        case 1: *n = at ? at : 1; break;
        default: memmove(d + at, d + at + 1, *n - at - 1); --*n;
        }
    }
    uint8_t *e = xmalloc(*n);                        /* exactly as big as it is, for the sanitizer */
    memcpy(e, d, *n);
    free(d);
    return e;
}

static void fuzz_info(int it)
{
    char err[300];
    for (int i = 0; i < it; i++) {
        sbuf b = { 0 };
        make_info(&b);
        size_t n;
        uint8_t *d = damage(&b, &n);
        meta m;
        if (meta_parse(&m, d, n, err, sizeof err) == 0) {
            char *top = m.disp && !name_unusable(m.disp) ? sanitize_filename(m.disp) : xstrdup("torrent");
            if (*top == '.' || strpbrk(top, "/\\")) VIOL("top folder \"%s\"", top);
            if (m.plen <= 0 || m.total < 0 || m.total > (int64_t)m.np * m.plen) VIOL("sizes: %lld in %d x %lld", (long long)m.total, m.np, (long long)m.plen);
            int64_t off = 0;
            for (int k = 0; k < m.nfiles; k++) {
                if (m.files[k].off != off || m.files[k].len < 0) VIOL("file %d at %lld, should be %lld", k, (long long)m.files[k].off, (long long)off);
                off = (int64_t)((uint64_t)off + (uint64_t)m.files[k].len);
            }
            if (off != m.total) VIOL("files add up to %lld of %lld", (long long)off, (long long)m.total);
            if (meta_layout(&m, "base" UL_SEP "out", top, err, sizeof err) == 0) {
                parsed++;
                for (int k = 0; k < m.nfiles; k++) {
                    const char *p = m.files[k].path;
                    if (!p) continue;
                    if (strncmp(p, "base" UL_SEP "out" UL_SEP, 9) || strstr(p, UL_SEP ".." UL_SEP) || str_iends(p, UL_SEP "..") || p[9] == '.' || strchr(p + 9, ':'))
                        VIOL("path \"%s\"", p);
                }
            }
            free(top);
            meta_free(&m);
        }
        free(d);
        sb_free(&b);
    }
}

static void fuzz_magnet(int it)
{
    static const char *t[] = { "magnet:?", "xt=urn:btih:", "&", "0123456789abcdef0123456789abcdef01234567", "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567", "dn=", "tr=", "x.pe=",
        "udp://h:1", "http%3A%2F%2Fh%2Fa", "%", "%0", "%00", "%0D%0A", "1.2.3.4:5", "[::1]:6", "#", "=", "xt.1=urn:btmh:1220", "\xFF", "..%2F..%2Fx" };
    char err[300];
    for (int i = 0; i < it; i++) {
        sbuf b = { 0 };
        if (rr(9)) sb_puts(&b, "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567&");
        for (int k = rr(14); k >= 0; k--) sb_puts(&b, t[rr(sizeof t / sizeof *t)]);
        char *u = xstrndup(b.s, b.len);
        magnet m;
        magnet_parse(u, &m, err, sizeof err);
        magnet_free(&m);
        free(u);
        sb_free(&b);
    }
}

static void fuzz_tracker(int it)
{
    for (int i = 0; i < it; i++) {
        sbuf b = { 0 };
        sb_putc(&b, 'd');
        if (!rr(5)) { put(&b, "failure reason"); put(&b, nm()); }
        put(&b, "interval"); sb_printf(&b, "i%llde", (long long)num());
        if (rr(2)) { put(&b, "min interval"); sb_printf(&b, "i%llde", (long long)num()); }
        put(&b, "peers");
        if (rr(2)) { char p[64]; for (size_t k = 0; k < sizeof p; k++) p[k] = (char)rnd(); put_str(&b, p, (size_t)rr(64)); }
        else {
            sb_putc(&b, 'l');
            for (int k = rr(5); k > 0; k--) { sb_putc(&b, 'd'); put(&b, "ip"); put(&b, rr(2) ? "1.2.3.4" : nm()); put(&b, "port"); sb_printf(&b, "i%llde", (long long)num()); sb_putc(&b, 'e'); }
            sb_putc(&b, 'e');
        }
        if (rr(2)) { char p[64]; for (size_t k = 0; k < sizeof p; k++) p[k] = (char)rnd(); put(&b, "peers6"); put_str(&b, p, (size_t)rr(64)); }
        sb_putc(&b, 'e');
        size_t n;
        uint8_t *d = damage(&b, &n);
        job j = { 0 };
        announce_parse(&j, d, n);
        if (j.naddr < 0 || j.naddr > j.caddr) VIOL("%d addresses, room for %d", j.naddr, j.caddr);
        free(j.addr);
        free(d);
        sb_free(&b);
    }
}

int main(int argc, char **argv)
{
    int it = argc > 1 ? atoi(argv[1]) : 20000;
    if (argc > 2) rs ^= strtoull(argv[2], NULL, 10) * 0x9E3779B97F4A7C15ULL;
    fuzz_info(it);
    fuzz_magnet(it);
    fuzz_tracker(it);
    printf("done: %ld violations (%ld of the torrents were good enough to be laid out)\n", violations, parsed);
    return violations != 0 || !parsed;
}
