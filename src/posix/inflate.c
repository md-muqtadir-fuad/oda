/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/*
 * Open Download Accelerator on Linux - decompression of gzip / deflate answers (playlists,
 * pages). Small rather than fast: RFC 1951 with canonical Huffman decoding.
 */
#include "net.h"

typedef struct {
    const unsigned char *in;
    size_t   n, pos;
    uint32_t bits;
    int      nbits, bad;
    sbuf     out;
    size_t   max;
} inf;

static int take(inf *s, int need)
{
    while (s->nbits < need) {
        if (s->pos >= s->n) { s->bad = 1; return 0; }
        s->bits |= (uint32_t)s->in[s->pos++] << s->nbits;
        s->nbits += 8;
    }
    int v = (int)(s->bits & ((1u << need) - 1));
    s->bits >>= need;
    s->nbits -= need;
    return v;
}

typedef struct { short count[16], symbol[288]; } huff;

/* 0 ok; an incomplete code is allowed (a single distance code is), an impossible one is not */
static int build(huff *h, const unsigned char *len, int n)
{
    short offs[16];
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) h->count[len[i]]++;
    int left = 1;
    for (int l = 1; l < 16; l++) if ((left = left * 2 - h->count[l]) < 0) return -1;
    offs[1] = 0;
    for (int l = 1; l < 15; l++) offs[l + 1] = (short)(offs[l] + h->count[l]);
    for (int i = 0; i < n; i++) if (len[i]) h->symbol[offs[len[i]]++] = (short)i;
    return 0;
}

static int symbol(inf *s, const huff *h)
{
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16 && !s->bad; l++) {
        code |= take(s, 1);
        int count = h->count[l];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    s->bad = 1;
    return -1;
}

static void codes(inf *s, const huff *lit, const huff *dist)
{
    static const short lbase[] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
                                   67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const char lext[] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static const short dbase[] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                   1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    while (!s->bad) {
        int sym = symbol(s, lit);
        if (s->bad || sym == 256) return;
        if (sym < 256) { sb_putc(&s->out, (char)sym); }
        else {
            sym -= 257;
            if (sym >= 29) { s->bad = 1; return; }
            int len = lbase[sym] + take(s, lext[sym]);
            int d = symbol(s, dist);
            if (s->bad || d < 0 || d >= 30) { s->bad = 1; return; }
            size_t back = (size_t)dbase[d] + (size_t)take(s, d < 4 ? 0 : (d - 2) / 2);
            if (s->bad || back > s->out.len) { s->bad = 1; return; }
            while (len--) sb_putc(&s->out, s->out.s[s->out.len - back]);
        }
        if (s->out.len > s->max) s->bad = 1;
    }
}

static void raw(inf *s)
{
    for (int last = 0; !last && !s->bad;) {
        last = take(s, 1);
        int type = take(s, 2);
        unsigned char len[320];
        huff lit, dist;
        if (s->bad) return;
        if (type == 0) {
            s->bits = 0;
            s->nbits = 0;
            if (s->n - s->pos < 4) { s->bad = 1; return; }
            size_t n = s->in[s->pos] | (size_t)s->in[s->pos + 1] << 8;
            size_t c = s->in[s->pos + 2] | (size_t)s->in[s->pos + 3] << 8;
            s->pos += 4;
            if (n != (c ^ 0xFFFF) || s->n - s->pos < n || s->out.len + n > s->max) { s->bad = 1; return; }
            sb_putn(&s->out, (const char *)s->in + s->pos, n);
            s->pos += n;
            continue;
        }
        if (type == 1) {
            int i = 0;
            for (; i < 144; i++) len[i] = 8;
            for (; i < 256; i++) len[i] = 9;
            for (; i < 280; i++) len[i] = 7;
            for (; i < 288; i++) len[i] = 8;
            build(&lit, len, 288);
            memset(len, 5, 30);
            build(&dist, len, 30);
        } else if (type == 2) {
            static const unsigned char order[] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
            int nl = take(s, 5) + 257, nd = take(s, 5) + 1, nc = take(s, 4) + 4;
            if (s->bad || nl > 286 || nd > 30) { s->bad = 1; return; }
            memset(len, 0, sizeof len);
            for (int i = 0; i < nc; i++) len[order[i]] = (unsigned char)take(s, 3);
            if (s->bad || build(&lit, len, 19)) { s->bad = 1; return; }
            unsigned char all[320];
            for (int i = 0; i < nl + nd;) {
                int sym = symbol(s, &lit);
                if (s->bad) return;
                if (sym < 16) { all[i++] = (unsigned char)sym; continue; }
                int prev = 0, rep;
                if (sym == 16) {
                    if (!i) { s->bad = 1; return; }
                    prev = all[i - 1];
                    rep = 3 + take(s, 2);
                } else rep = sym == 17 ? 3 + take(s, 3) : 11 + take(s, 7);
                if (s->bad || i + rep > nl + nd) { s->bad = 1; return; }
                while (rep--) all[i++] = (unsigned char)prev;
            }
            if (!all[256] || build(&lit, all, nl) || build(&dist, all + nl, nd)) { s->bad = 1; return; }
        } else {
            s->bad = 1;
            return;
        }
        codes(s, &lit, &dist);
    }
}

unsigned char *inflate_all(const unsigned char *in, size_t n, size_t max, size_t *outlen)
{
    size_t p = 0;
    if (n >= 10 && in[0] == 0x1F && in[1] == 0x8B && in[2] == 8) {          /* gzip */
        int fl = in[3];
        p = 10;
        if (fl & 4) p = n - p >= 2 ? p + 2 + (in[p] | (size_t)in[p + 1] << 8) : n;
        for (int k = 8; k <= 16; k *= 2)                                     /* name, comment */
            if (fl & k) { while (p < n && in[p]) p++; p++; }
        if (fl & 2) p += 2;
        if (p > n) return NULL;
    } else if (n >= 2 && (in[0] & 15) == 8 && (in[0] << 8 | in[1]) % 31 == 0 && !(in[1] & 32)) {
        p = 2;                                                               /* zlib; else a bare stream */
    }
    inf s = { .in = in + p, .n = n - p, .max = max };
    raw(&s);
    if (s.bad) { sb_free(&s.out); return NULL; }
    *outlen = s.out.len;
    return (unsigned char *)sb_steal(&s.out);
}
