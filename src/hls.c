/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/*
 * Open Download Accelerator - HLS (.m3u8) stream downloader.
 *
 * Picks the best quality from a master playlist, downloads the media
 * segments in parallel, decrypts AES-128 segments (Windows CNG), and joins
 * them into one file. Segments are cached in "<name>.ulhls\" (in WORK_DIR) so an
 * interrupted download resumes. With ffmpeg available the result is
 * remuxed to .mp4 (and separate audio renditions are merged in).
 */
#include "oda.h"
#include <process.h>
#include <bcrypt.h>
#include <errno.h>

#ifndef NT_SUCCESS
#define NT_SUCCESS(s) (((NTSTATUS)(s)) >= 0)
#endif

enum { KEY_AES128 = 1, KEY_UNSUPPORTED = 2 };

typedef struct {
    int      method;
    char    *uri;
    uint8_t  iv[16];
    int      has_iv;
    uint8_t  data[16];
    int      loaded;
} hls_key;

typedef struct {
    char    *url;
    int      key;          /* index into keys, -1 = clear */
    int64_t  seq;          /* media sequence number (default IV) */
    int64_t  br_off, br_len;
    double   dur;
    int      map;          /* index into maps, -1 = none */
} hls_seg;

/* what a player needs before the segments (#EXT-X-MAP): a stream may have several, e.g. one for
   the advertisements in it */
typedef struct {
    char    *url;
    int64_t  off, len;
    int      key;
} hls_map;

typedef struct {
    hls_seg *segs;
    int      nsegs, segcap;
    hls_key *keys;
    int      nkeys, keycap;
    hls_map *maps;
    int      nmaps;
    int      endlist;
    double   duration;
} hls_media;

typedef struct {
    char    *url;
    int64_t  bw;
    int      width, height;
    char    *audio_group;
} hls_variant;

/* ------------------------------------------------------------------ */
/* playlist parsing                                                    */
/* ------------------------------------------------------------------ */

/* Value of KEY in an attribute list like: A=1,B="x,y",C=0x10 */
static char *hls_attr(const char *s, const char *key)
{
    size_t kl = strlen(key);
    const char *p = s;
    while (*p) {
        while (*p == ' ' || *p == ',') p++;
        const char *ns = p;
        while (*p && *p != '=' && *p != ',') p++;
        size_t nl = (size_t)(p - ns);
        if (*p != '=') continue;
        p++;
        const char *vs;
        size_t vl;
        if (*p == '"') {
            vs = ++p;
            while (*p && *p != '"') p++;
            vl = (size_t)(p - vs);
            if (*p) p++;
        } else {
            vs = p;
            while (*p && *p != ',') p++;
            vl = (size_t)(p - vs);
        }
        if (nl == kl && _strnicmp(ns, key, kl) == 0) return xstrndup(vs, vl);
    }
    return NULL;
}

/* Iterate lines: returns next trimmed line (modifies buffer) or NULL. */
static char *next_line(char **cursor)
{
    char *p = *cursor;
    if (!p || !*p) return NULL;
    char *nl = strchr(p, '\n');
    if (nl) { *nl = 0; *cursor = nl + 1; }
    else *cursor = p + strlen(p);
    return str_trim(p);
}

static int parse_hex_iv(const char *s, uint8_t iv[16])
{
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    size_t n = strlen(s);
    memset(iv, 0, 16);
    if (n == 0 || n > 32) return 0;
    for (size_t i = 0; i < n; i++) {
        int c = tolower((unsigned char)s[n - 1 - i]);
        int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
        if (v < 0) return 0;
        iv[15 - i / 2] |= (uint8_t)(i % 2 ? v << 4 : v);
    }
    return 1;
}

static int is_master(const char *text)
{
    return strstr(text, "#EXT-X-STREAM-INF") != NULL;
}

static int parse_master(const char *text, const char *base, hls_variant **out,
                        char ***audio_urls, char ***audio_groups, int *naudio)
{
    char *buf = xstrdup(text), *cur = buf, *line;
    hls_variant *v = NULL;
    int n = 0, cap = 0, pending = 0, na = 0;
    hls_variant pv;
    memset(&pv, 0, sizeof pv);
    char **aurl = NULL, **agrp = NULL;

    while ((line = next_line(&cur)) != NULL) {
        if (str_istarts(line, "#EXT-X-STREAM-INF:")) {
            const char *at = line + 18;
            char *bw = hls_attr(at, "BANDWIDTH"), *res = hls_attr(at, "RESOLUTION");
            if (pending) free(pv.audio_group);      /* a STREAM-INF without its URI line */
            memset(&pv, 0, sizeof pv);
            pv.bw = bw ? _strtoi64(bw, NULL, 10) : 0;
            if (res) sscanf(res, "%dx%d", &pv.width, &pv.height);
            pv.audio_group = hls_attr(at, "AUDIO");
            free(bw);
            free(res);
            pending = 1;
        } else if (str_istarts(line, "#EXT-X-MEDIA:")) {
            const char *at = line + 13;
            char *type = hls_attr(at, "TYPE"), *uri = hls_attr(at, "URI");
            char *grp = hls_attr(at, "GROUP-ID"), *def = hls_attr(at, "DEFAULT");
            if (type && grp && _stricmp(type, "AUDIO") == 0) {
                aurl = xrealloc(aurl, sizeof(char *) * (size_t)(na + 1));
                agrp = xrealloc(agrp, sizeof(char *) * (size_t)(na + 1));
                /* no URI = this audio is muxed into the video stream (kept so
                   that a DEFAULT one is not replaced by a commentary track) */
                aurl[na] = uri ? url_resolve(base, uri) : NULL;
                agrp[na] = xasprintf("%s%s", (def && _stricmp(def, "YES") == 0) ? "*" : "", grp);
                na++;
            }
            free(type); free(uri); free(grp); free(def);
        } else if (*line && *line != '#' && pending) {
            if (n == cap) { cap = cap ? cap * 2 : 8; v = xrealloc(v, sizeof *v * (size_t)cap); }
            pv.url = url_resolve(base, line);
            v[n++] = pv;
            pending = 0;
        }
    }
    if (pending) free(pv.audio_group);
    free(buf);
    *out = v;
    *audio_urls = aurl;
    *audio_groups = agrp;
    *naudio = na;
    return n;
}

static int parse_media(const char *text, const char *base, hls_media *m)
{
    char *buf = xstrdup(text), *cur = buf, *line;
    int64_t seq0 = 0, next_off = 0, br_len = -1, br_off = -1;
    int cur_key = -1, cur_map = -1, idx = 0;
    double dur = 0;
    char *last_url = NULL;
    memset(m, 0, sizeof *m);

    while ((line = next_line(&cur)) != NULL) {
        if (!*line) continue;
        if (str_istarts(line, "#EXT-X-MEDIA-SEQUENCE:")) {
            seq0 = _strtoi64(line + 22, NULL, 10);
        } else if (str_istarts(line, "#EXTINF:")) {
            dur = strtod(line + 8, NULL);
        } else if (str_istarts(line, "#EXT-X-KEY:")) {
            const char *at = line + 11;
            char *method = hls_attr(at, "METHOD");
            if (!method || _stricmp(method, "NONE") == 0) {
                cur_key = -1;
            } else {
                if (m->nkeys == m->keycap) {
                    m->keycap = m->keycap ? m->keycap * 2 : 4;
                    m->keys = xrealloc(m->keys, sizeof(hls_key) * (size_t)m->keycap);
                }
                hls_key *k = &m->keys[m->nkeys];
                memset(k, 0, sizeof *k);
                char *uri = hls_attr(at, "URI"), *iv = hls_attr(at, "IV");
                k->method = (_stricmp(method, "AES-128") == 0 && uri) ? KEY_AES128 : KEY_UNSUPPORTED;
                k->uri = uri ? url_resolve(base, uri) : NULL;
                if (iv) k->has_iv = parse_hex_iv(iv, k->iv);
                free(uri);
                free(iv);
                cur_key = m->nkeys++;
            }
            free(method);
        } else if (str_istarts(line, "#EXT-X-MAP:")) {
            const char *at = line + 11;
            char *uri = hls_attr(at, "URI"), *br = hls_attr(at, "BYTERANGE");
            if (uri) {
                hls_map mp = { url_resolve(base, uri), 0, -1, cur_key };    /* whole unless it says otherwise */
                if (br) {
                    long long l = 0, o = 0;
                    int k = sscanf(br, "%lld@%lld", &l, &o);
                    /* only sane ranges: positive length, no overflow */
                    if (k >= 1 && l > 0 && o >= 0 && o <= INT64_MAX - l) {
                        mp.len = l;
                        mp.off = k == 2 ? o : 0;
                    }
                }
                /* the same one is often named again after every break */
                for (cur_map = 0; cur_map < m->nmaps; cur_map++) {
                    const hls_map *o = &m->maps[cur_map];
                    if (o->off == mp.off && o->len == mp.len && !strcmp(o->url, mp.url) &&
                        (o->key == mp.key || (o->key >= 0 && mp.key >= 0 && m->keys[o->key].uri && m->keys[mp.key].uri &&
                                              !strcmp(m->keys[o->key].uri, m->keys[mp.key].uri) &&
                                              !memcmp(m->keys[o->key].iv, m->keys[mp.key].iv, 16)))) break;
                }
                if (cur_map < m->nmaps) free(mp.url);
                else {
                    m->maps = xrealloc(m->maps, sizeof *m->maps * (size_t)(m->nmaps + 1));
                    m->maps[m->nmaps++] = mp;
                }
            }
            free(uri);
            free(br);
        } else if (str_istarts(line, "#EXT-X-BYTERANGE:")) {
            long long l = 0, o = 0;
            int k = sscanf(line + 17, "%lld@%lld", &l, &o);
            br_len = (k >= 1 && l > 0) ? l : -1;
            br_off = (k == 2 && o >= 0 && br_len > 0 && o <= INT64_MAX - br_len) ? o : -1;
        } else if (str_istarts(line, "#EXT-X-ENDLIST")) {
            m->endlist = 1;
        } else if (*line != '#') {
            if (m->nsegs == m->segcap) {
                m->segcap = m->segcap ? m->segcap * 2 : 64;
                m->segs = xrealloc(m->segs, sizeof(hls_seg) * (size_t)m->segcap);
            }
            hls_seg *sg = &m->segs[m->nsegs++];
            sg->url = url_resolve(base, line);
            sg->key = cur_key;
            sg->map = cur_map;
            sg->seq = (int64_t)((uint64_t)seq0 + (uint64_t)idx++);   /* wraps, never overflows */
            sg->dur = dur;
            sg->br_len = br_len;
            sg->br_off = -1;
            if (br_len > 0) {
                if (br_off < 0 && last_url && strcmp(last_url, sg->url) == 0) br_off = next_off;
                if (br_off < 0 || br_off > INT64_MAX - br_len) br_off = 0;
                sg->br_off = br_off;
                next_off = br_off + br_len;
            }
            m->duration += dur;
            last_url = sg->url;
            br_len = br_off = -1;
            dur = 0;
        }
    }
    free(buf);
    return m->nsegs;
}

static void media_free(hls_media *m)
{
    for (int i = 0; i < m->nsegs; i++) free(m->segs[i].url);
    for (int i = 0; i < m->nkeys; i++) free(m->keys[i].uri);
    for (int i = 0; i < m->nmaps; i++) free(m->maps[i].url);
    free(m->segs);
    free(m->keys);
    free(m->maps);
    memset(m, 0, sizeof *m);
}

/* ------------------------------------------------------------------ */
/* which stream is it?                                                 */
/* ------------------------------------------------------------------ */
/* The address of the playlist does not tell: "player.m3u8?id=1" and "?id=2" are different videos,
   "x.m3u8?token=a" and "?token=b" the same one, and a live stream has other segments every time.
   The list of segments does. `strict` is made from the whole list, `loose` leaves out servers and
   everything behind a "?". Equal strict: the same stream. Only equal loose: probably, a piece of the
   data has to be compared. `link` stands for the address the user gave. */
typedef struct { char *path, *text, strict[17], loose[17], link[17]; int n; } stream_id;

static uint64_t hash_add(uint64_t h, const void *p, size_t n)         /* FNV-1a */
{
    const unsigned char *b = p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}

static void hash_url(const char *u, uint64_t *strict, uint64_t *loose)
{
    const char *p = strstr(u, "://");
    p = p ? p + 3 : u;
    p += strcspn(p, "/?#");
    *strict = hash_add(*strict, u, strlen(u) + 1);
    *loose = hash_add(*loose, p, strcspn(p, "?#"));
    *loose = hash_add(*loose, "", 1);
}

static void stream_id_make(stream_id *id, const char *url, const char *link, const hls_media *m)
{
    uint64_t strict = 14695981039346656037ull, loose = strict, l = strict;
    for (int i = 0; i < m->nsegs; i++) {
        const hls_seg *g = &m->segs[i];
        int64_t v[] = { g->seq, g->br_off, g->br_len, g->map };
        hash_url(g->url, &strict, &loose);
        strict = hash_add(strict, v, sizeof v);
        loose = hash_add(loose, v, sizeof v);
    }
    for (int i = 0; i < m->nmaps; i++) {
        int64_t v[] = { m->maps[i].off, m->maps[i].len };
        hash_url(m->maps[i].url, &strict, &loose);
        strict = hash_add(strict, v, sizeof v);
        loose = hash_add(loose, v, sizeof v);
    }
    l = hash_add(l, link, strlen(link));
    id->n = m->nsegs;
    id->path = xstrndup(url, strcspn(url, "?#"));
    snprintf(id->strict, sizeof id->strict, "%016llx", (unsigned long long)strict);
    snprintf(id->loose, sizeof id->loose, "%016llx", (unsigned long long)loose);
    snprintf(id->link, sizeof id->link, "%016llx", (unsigned long long)l);
    id->text = xasprintf("hls2 %d %s %s %s", m->nsegs, id->loose, id->strict, id->link);
}

static void stream_id_free(stream_id *id) { free(id->path); free(id->text); }

enum { ST_NONE, ST_SAME, ST_MAYBE, ST_NEWER, ST_OTHER };   /* NEWER: the same link, but other contents */

/* `old` is what an earlier run noted down ("hls2 ...", or "hls:<address>#<n>" up to version 1.5.2).
   *differs = what ST_MAYBE turns into when the data is not the same. */
static int stream_id_compare(const stream_id *id, const char *old, int *differs)
{
    int n;
    char loose[17], strict[17], link[17];
    *differs = ST_OTHER;
    if (!old || !*old) return ST_NONE;
    if (sscanf(old, "hls2 %d %16s %16s %16s", &n, loose, strict, link) == 4) {
        int same_link = strcmp(link, id->link) == 0;
        if (same_link) *differs = ST_NEWER;
        if (n == id->n && !strcmp(strict, id->strict)) return ST_SAME;
        /* (the same link and other addresses: some servers put the token into the path) */
        if (n == id->n && (same_link || !strcmp(loose, id->loose))) return ST_MAYBE;
        return *differs;
    }
    char *was = xasprintf("hls:%s#%d", id->path, id->n);
    int same = strcmp(was, old) == 0;
    free(was);
    return same ? ST_MAYBE : ST_OTHER;
}

/* ------------------------------------------------------------------ */
/* parallel segment download                                           */
/* ------------------------------------------------------------------ */
typedef struct {
    http_session      *s;
    const ul_config   *cfg;
    const ul_headers  *hd;
    hls_media         *m;
    char              *dir;
    HANDLE             dirlock;     /* "<dir>\.lock": this download owns the cache */
    BCRYPT_ALG_HANDLE  aes;
    CRITICAL_SECTION   lock;
    volatile LONG      next;
    volatile LONG      done;
    volatile LONG      failed;
    volatile LONG64    bytes;
    volatile char     *segdone;     /* per segment: on disk */
    volatile LONG      alive;       /* connections */
    double             t0;          /* for the speed limit */
    char               err[256];
} hls_ctx;

/* i < 0: the map -1 - i */
static char *seg_path(const char *dir, int i)
{
    return i == -1 ? xasprintf("%s" UL_SEP "init.seg", dir) : i < 0 ? xasprintf("%s" UL_SEP "init%d.seg", dir, -1 - i)
                   : xasprintf("%s" UL_SEP "%06d.seg", dir, i);
}

static int get_key(hls_ctx *c, int k, uint8_t out[16], char *err, size_t errlen)
{
    hls_key *key = &c->m->keys[k];
    EnterCriticalSection(&c->lock);
    int have = key->loaded;
    if (have) memcpy(out, key->data, 16);
    LeaveCriticalSection(&c->lock);
    if (have) return 1;
    size_t len = 0;
    char *b = http_get_body(c->s, key->uri, c->hd, -1, -1, 0, &len, NULL, c->cfg->retries, err, errlen, NULL);
    if (!b) return 0;
    if (len != 16) { snprintf(err, errlen, "bad AES key (%u bytes)", (unsigned)len); free(b); return 0; }
    EnterCriticalSection(&c->lock);
    memcpy(key->data, b, 16);
    key->loaded = 1;
    LeaveCriticalSection(&c->lock);
    memcpy(out, b, 16);
    free(b);
    return 1;
}

/* AES-128-CBC decrypt in place, then strip PKCS#7 padding. */
static int aes_decrypt(hls_ctx *c, char *data, size_t *len, const uint8_t key[16], const uint8_t iv_in[16])
{
    if (*len == 0 || *len % 16) return 0;
    BCRYPT_KEY_HANDLE hk = NULL;
    uint8_t iv[16];
    ULONG outlen = 0;
    if (!NT_SUCCESS(BCryptGenerateSymmetricKey(c->aes, &hk, NULL, 0, (PUCHAR)key, 16, 0))) return 0;
    memcpy(iv, iv_in, 16);
    NTSTATUS st = BCryptDecrypt(hk, (PUCHAR)data, (ULONG)*len, NULL, iv, 16,
                                (PUCHAR)data, (ULONG)*len, &outlen, 0);
    BCryptDestroyKey(hk);
    if (!NT_SUCCESS(st) || outlen != (ULONG)*len) return 0;
    /* AES-128 segments always end in PKCS#7 padding. Bad padding means a
       wrong key or damaged data: fail, never save garbage as "done". */
    unsigned pad = (unsigned char)data[*len - 1];
    if (pad < 1 || pad > 16) return 0;
    for (unsigned i = 0; i < pad; i++)
        if ((unsigned char)data[*len - 1 - i] != pad) return 0;
    *len -= pad;
    return 1;
}

/* Download (and decrypt) one segment, or the map -1 - i. NULL = failed */
static char *segment_data(hls_ctx *c, int i, size_t *outlen, volatile LONG64 *counter, char *err, size_t errlen)
{
    int is_map = i < 0;
    const hls_map *map = is_map ? &c->m->maps[-1 - i] : NULL;
    const char *url = is_map ? map->url : c->m->segs[i].url;
    int64_t off = is_map ? map->off : c->m->segs[i].br_off;
    int64_t len = is_map ? map->len : c->m->segs[i].br_len;
    int key = is_map ? map->key : c->m->segs[i].key;
    int64_t from = len >= 0 ? off : -1, to = len >= 0 ? off + len - 1 : -1;

    size_t n = 0;
    char *data = http_get_body(c->s, url, c->hd, from, to, HTTP_MEDIA, &n, NULL, c->cfg->retries, err, errlen, counter);
    if (!data) return NULL;
    speed_limit_take(http_task(c->s), (int64_t)n);   /* the window's limiter, shared by all (#2) */
    if (key >= 0) {
        uint8_t k[16], iv[16];
        if (!get_key(c, key, k, err, errlen)) { free(data); return NULL; }
        if (c->m->keys[key].has_iv) {
            memcpy(iv, c->m->keys[key].iv, 16);
        } else {
            uint64_t sq = is_map ? 0 : (uint64_t)c->m->segs[i].seq;
            memset(iv, 0, 16);
            for (int b = 0; b < 8; b++) iv[15 - b] = (uint8_t)(sq >> (8 * b));
        }
        if (!aes_decrypt(c, data, &n, k, iv)) {
            snprintf(err, errlen, "AES-128 decryption failed (wrong key or damaged data)");
            free(data);
            return NULL;
        }
    }
    *outlen = n;
    return data;
}

/* ...to its cache file */
static int fetch_segment(hls_ctx *c, int i, char *err, size_t errlen)
{
    size_t n = 0;
    char *data = segment_data(c, i, &n, &c->bytes, err, errlen);
    if (!data) return 0;
    char *path = seg_path(c->dir, i);
    char *tmp = xasprintf("%s.tmp", path);
    FILE *f = fopen_u8(tmp, "wb");
    int ok = f && fwrite(data, 1, n, f) == n;
    if (f && fclose(f) != 0) ok = 0;
    if (ok) ok = file_rename(tmp, path) == 0;
    if (!ok) {
        int full = disk_full(tmp);
        if (full) http_task(c->s)->disk_full = 1;
        snprintf(err, errlen, full ? "the disk is full (writing %s)" : "cannot write %s", tmp);
        file_delete(tmp);
    }
    free(tmp);
    free(path);
    free(data);
    return ok;
}

/* Is segment i the same as what is in `file` at `off` (off < 0: the whole file)? 1 / 0 / -1 cannot tell, see err */
static int segment_equals(hls_ctx *c, int i, const char *file, int64_t off, char *err, size_t errlen)
{
    size_t n = 0;
    char *data = segment_data(c, i, &n, NULL, err, errlen);
    if (!data) return -1;
    char *old = xmalloc(n ? n : 1);
    FILE *f = fopen_u8(file, "rb");
    int same = f && (off >= 0 || file_size(file) == (int64_t)n) && _fseeki64(f, off >= 0 ? off : 0, SEEK_SET) == 0 &&
               fread(old, 1, n, f) == n && memcmp(old, data, n) == 0;
    if (f) fclose(f);
    free(old);
    free(data);
    return same;
}

/* The segments in the cache are probably of this stream: compare the last one and one in the middle
   (the first ones are often the same opening or advertisement in different videos). */
static int cache_matches(hls_ctx *c, char *err, size_t errlen)
{
    int last = -1, n = 0, seen = 0, r = 1;
    err[0] = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < c->m->nsegs; i++) {
            if (task_aborted(http_task(c->s))) return -1;
            char *p = seg_path(c->dir, i);
            if (file_exists(p)) {
                if (!pass) { last = i; n++; }
                else if ((seen == n / 2 || i == last) && r == 1) r = segment_equals(c, i, p, -1, err, errlen);
                seen += pass;
            }
            free(p);
        }
    }
    return r;
}

/* ...and the joined file: its first segment (after the map) */
static int joined_matches(hls_ctx *c, const char *file, char *err, size_t errlen)
{
    size_t n = 0;
    if (c->m->segs[0].map >= 0) {
        char *map = segment_data(c, -1 - c->m->segs[0].map, &n, NULL, err, errlen);
        if (!map) return -1;
        free(map);
    }
    return segment_equals(c, 0, file, (int64_t)n, err, errlen);
}

static int pick_variant(const hls_variant *v, int n, int max_height);

static unsigned __stdcall hls_worker(void *arg)
{
    hls_ctx *c = arg;
    ul_task *t = http_task(c->s);
    char err[256];
    memory_room(MEMORY_RESERVE + (size_t)c->alive * (256 << 10));
    while (!task_aborted(t) && !c->failed) {
        if (memory_short()) {            /* leave the rest to the others */
            if (InterlockedDecrement(&c->alive) > 0) break;
            InterlockedIncrement(&c->alive);
        }
        LONG i = InterlockedIncrement(&c->next) - 1;
        if (i >= c->m->nsegs) break;
        if (c->segdone[i]) continue;   /* already on disk (resume) */
        if (fetch_segment(c, i, err, sizeof err)) {
            c->segdone[i] = 1;
            InterlockedIncrement(&c->done);
            /* speed limit: shared by all segment workers */
            int64_t lim = c->cfg->speed_limit;
            if (lim > 0) {
                /* wait in small steps (no DWORD overflow on a big lag) and
                   stop waiting when another worker failed or on pause */
                double due = c->t0 + (double)c->bytes / (double)lim;
                while (!task_aborted(t) && !c->failed && now_sec() < due) Sleep(100);
            }
        } else if (!task_aborted(t)) {
            EnterCriticalSection(&c->lock);
            snprintf(c->err, sizeof c->err, "segment %ld: %s", (long)i + 1, err);
            LeaveCriticalSection(&c->lock);
            InterlockedExchange(&c->failed, 1);
        }
    }
    return 0;
}

/* Two downloads that end up with the same name (a CDN that calls every
   video "1080p.av1.mp4.m3u8", or one video started twice) must never share
   a segment folder: the second used to take the first one's segments for
   "a different stream" and delete them, and the first then failed at the
   join. The owner keeps "<dir>\.lock" open without sharing (deleted when
   closed); others see ERROR_SHARING_VIOLATION. */
static HANDLE cache_lock(const char *dir)
{
    char *p = path_join(dir, ".lock");
    wchar_t *w = wpath(p);
    HANDLE h = CreateFileW(w, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    free(w);
    free(p);
    return h;
}

/* the cache folder of a stream (track "") or of its picture or sound (".video", ".audio") */
static char *cache_dir(const char *base, const char *track)
{
    char *p = xasprintf("%s%s", base, track), *w = work_base(p), *d = xasprintf("%s.ulhls", w);
    free(p);
    free(w);
    return d;
}

/* is a download running in the cache folder of this base name right now? */
static int hls_cache_busy(const char *base)
{
    static const char *sfx[] = { "", ".video", ".audio" };
    for (size_t i = 0; i < sizeof sfx / sizeof *sfx; i++) {
        char *d = cache_dir(base, sfx[i]);
        int busy = 0;
        if (dir_exists(d)) {
            HANDLE h = cache_lock(d);
            if (h == INVALID_HANDLE_VALUE) busy = GetLastError() == ERROR_SHARING_VIOLATION;
            else CloseHandle(h);
        }
        free(d);
        if (busy) return 1;
    }
    return 0;
}

/* The name of a stream that is being saved: "<name>.ullock" in the hidden
   folder, held from choosing the name to the end. The segment folder alone is
   locked too late: by then the playlist of the chosen quality was fetched, and
   two streams started together had both taken the same free name. */
static HANDLE name_lock(const char *base)
{
    char *o = work_outside(base), *d = path_dirname(o), *wd = path_join(d, WORK_DIR);
    char *p = xasprintf("%s" UL_SEP "%s.ullock", wd, path_basename(o));
    wchar_t *w = wpath(p);
    HANDLE h = INVALID_HANDLE_VALUE;
    DWORD e = 0;
    for (int k = 0; k < 5; k++) {          /* another download that ends may take the empty folder away */
        work_make(p);
        h = CreateFileW(w, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, NULL);
        e = GetLastError();
        if (h != INVALID_HANDLE_VALUE || e != ERROR_PATH_NOT_FOUND) break;
    }
    free(w); free(p); free(wd); free(d); free(o);
    SetLastError(e);
    return h;
}

static void name_unlock(HANDLE h, const char *base)
{
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    work_tidy(base);
}

static void hls_ctx_free(hls_ctx *c)
{
    if (c->dirlock && c->dirlock != INVALID_HANDLE_VALUE) CloseHandle(c->dirlock);
    if (c->aes) BCryptCloseAlgorithmProvider(c->aes, 0);
    DeleteCriticalSection(&c->lock);
    media_free(c->m);
    free(c->m);
    free((void *)c->segdone);
    free(c->dir);
    free(c);
}

static int aes_open(hls_ctx *c)
{
    if (c->aes || c->m->nkeys == 0) return 1;
    return NT_SUCCESS(BCryptOpenAlgorithmProvider(&c->aes, BCRYPT_AES_ALGORITHM, NULL, 0)) &&
           NT_SUCCESS(BCryptSetProperty(c->aes, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_CBC,
                                        sizeof(BCRYPT_CHAIN_MODE_CBC), 0));
}

/* The stream's identity is kept with the finished file (file_meta_write) so a later run knows that
   file is this stream, complete - e.g. the video part when only the audio was paused.
   Returns ST_SAME, ST_NEWER, ST_OTHER or ST_NONE (no such file, or not known). */
static int stream_file(hls_ctx *c, const char *path, const stream_id *id)
{
    if (!file_exists(path)) return ST_NONE;
    char err[256], *old = file_meta_get(path, "etag");
    int differs, st = stream_id_compare(id, old, &differs);
    free(old);
    if (st == ST_MAYBE) st = aes_open(c) && joined_matches(c, path, err, sizeof err) == 1 ? ST_SAME : differs;
    return st;
}

/* Download one media playlist. The segments are joined into "<base>.ts"
   (or .mp4 / .aac, by content). The result is then saved as `want` when
   given (a caller that needs exactly that name), else as "<base>.mp4"
   when `ff` is given and the content is MPEG-TS (remuxed by ffmpeg).
   `link` is the address the user gave. With `shy` nothing of another stream is
   touched: when there is unfinished data of one under this name, HLS_TAKEN.
   Returns 0 ok, 1 error, 2 paused; *out_path receives the file name. */
#define HLS_TAKEN 3
static int hls_fetch_media(http_session *s, const ul_config *cfg, const ul_headers *hd,
                           const char *url, const char *text_in, const char *base, const char *link, int shy,
                           const char *label, const char *want, const char *ff, char **out_path)
{
    ul_task *t = http_task(s);
    char err[256], a[32];
    char *text = NULL, *final = NULL;
    size_t tl;
    *out_path = NULL;
    if (text_in) {
        text = xstrdup(text_in);
        final = xstrdup(url);
    } else {
        text = http_get_body(s, url, hd, -1, -1, HTTP_TEXT, &tl, &final, cfg->retries, err, sizeof err, NULL);
        if (!text) { tlog(t, LOG_ERR, "cannot load playlist: %s", err); return task_aborted(t) ? 2 : 1; }
    }
    /* a "media" playlist that is really another master list: choose again */
    for (int depth = 0; is_master(text); depth++) {
        hls_variant *v = NULL;
        char **aurl = NULL, **agrp = NULL;
        int na = 0, nv = parse_master(text, final, &v, &aurl, &agrp, &na);
        char *next = (nv > 0 && depth < 3) ? xstrdup(v[pick_variant(v, nv, cfg->max_height)].url) : NULL;
        for (int i = 0; i < nv; i++) { free(v[i].url); free(v[i].audio_group); }
        for (int i = 0; i < na; i++) { free(aurl[i]); free(agrp[i]); }
        free(v); free(aurl); free(agrp);
        free(text);
        free(final);
        if (!next) { tlog(t, LOG_ERR, "the playlist does not lead to any stream"); return 1; }
        text = http_get_body(s, next, hd, -1, -1, HTTP_TEXT, &tl, &final, cfg->retries, err, sizeof err, NULL);
        free(next);
        if (!text) { tlog(t, LOG_ERR, "cannot load playlist: %s", err); return task_aborted(t) ? 2 : 1; }
    }
    hls_media *m = xcalloc(1, sizeof *m);
    int n = parse_media(text, final, m);
    free(text);
    free(final);
    if (n == 0) { tlog(t, LOG_ERR, "the playlist has no segments"); media_free(m); free(m); return 1; }
    /* only a key that is really used matters (an unused SAMPLE-AES entry
       next to a clear stream must not block it) */
    for (int i = -m->nmaps; i < m->nsegs; i++) {
        int k = i >= 0 ? m->segs[i].key : m->maps[-1 - i].key;
        if (k >= 0 && m->keys[k].method == KEY_UNSUPPORTED) {
            tlog(t, LOG_ERR, "this stream is DRM-protected (SAMPLE-AES / FairPlay / Widevine) and cannot be downloaded");
            media_free(m);
            free(m);
            return 1;
        }
    }
    if (!m->endlist) tlog(t, LOG_WARN, "live stream - downloading the segments that are available now");

    const char *ext = ".ts";
    const char *fp = m->segs[0].url;
    size_t q = strcspn(fp, "?#");
    char *first = xstrndup(fp, q);
    if (m->nmaps || str_iends(first, ".m4s") || str_iends(first, ".mp4")) ext = ".mp4";
    else if (str_iends(first, ".aac")) ext = ".aac";
    free(first);

    char *wb = work_base(base), *out = xasprintf("%s%s", wb, ext);          /* the joined segments */
    char *dest = want ? xstrdup(want) : xasprintf("%s%s", base, ff && !strcmp(ext, ".ts") ? ".mp4" : ext);
    stream_id id;
    stream_id_make(&id, url, link, m);
    hls_ctx *c = xcalloc(1, sizeof *c);
    c->s = s; c->cfg = cfg; c->hd = hd; c->m = m;
    c->dir = xasprintf("%s.ulhls", wb);
    free(wb);
    c->segdone = xcalloc((size_t)m->nsegs, 1);
    InitializeCriticalSection(&c->lock);
    task_set_file(t, path_basename(dest), dest);
    int rc = 1;
    double t0 = now_sec();

    /* finished by an earlier run? (then only what is left is done) */
    int joined = 0;
    if (!dir_exists(c->dir)) {
        int st = stream_file(c, dest, &id);
        if (st == ST_SAME) {
            tlog(t, LOG_DIM, "  %salready downloaded", label ? label : "");
            t->done = t->total = file_size(dest);
            *out_path = dest;
            dest = NULL;
            rc = 0;
            goto done;
        }
        if (_stricmp(dest, out) != 0) st = stream_file(c, out, &id);
        joined = st == ST_SAME;                                         /* paused while converting */
        if (task_aborted(t)) { rc = 2; goto done; }
        if (st == ST_OTHER && shy && in_work_dir(out)) { rc = HLS_TAKEN; goto done; }
    }

    if (!joined) {
        for (int k = 0; k < 5; k++) {          /* another download that ends may take the empty folder away */
            work_make(c->dir);
            if (dir_create(c->dir) == 0) break;
            win_errstr(GetLastError(), err, sizeof err);
        }
        if (!dir_exists(c->dir)) {
            tlog(t, LOG_ERR, "cannot create folder %s: %s", c->dir, err);
            goto done;
        }
        c->dirlock = cache_lock(c->dir);
        if (c->dirlock == INVALID_HANDLE_VALUE) {
            DWORD e = GetLastError();
            if (e == ERROR_SHARING_VIOLATION)
                tlog(t, LOG_ERR, "another download is already saving this stream into %s - "
                                 "wait for it to finish (or give this one another name)", c->dir);
            else
                tlog(t, LOG_ERR, "cannot use the folder %s: %s", c->dir, win_errstr(e, err, sizeof err));
            goto done;
        }
        if (!aes_open(c)) {
            tlog(t, LOG_ERR, "AES is not available on this system");
            goto done;
        }

        /* The cache must belong to this exact stream; otherwise segments of
           different videos or qualities would be joined together. Segments
           without that record are of unknown origin and are not used either.
           stream.txt: the playlist's address, the number of segments (all there
           was up to version 1.5.2) and the identity. */
        {
            char *mf = path_join(c->dir, "stream.txt"), *old = read_file(mf, NULL), *save = NULL;
            char *l1 = old ? strtok_r(old, "\r\n", &save) : NULL, *l2 = l1 ? strtok_r(NULL, "\r\n", &save) : NULL;
            char *l3 = l2 ? strtok_r(NULL, "\r\n", &save) : NULL;
            char *was = l3 ? xstrdup(l3) : l2 ? xasprintf("hls:%s#%s", l1, l2) : NULL;
            int differs, st = stream_id_compare(&id, was, &differs), rc2 = 1;
            if (st == ST_MAYBE) {
                int eq = cache_matches(c, err, sizeof err);
                if (eq < 0) {
                    if (!task_aborted(t)) tlog(t, LOG_ERR, "cannot continue this stream: %s. What was downloaded is kept.", err);
                    rc2 = task_aborted(t) ? 2 : 1;
                }
                st = eq < 0 ? -1 : eq ? ST_SAME : differs;
            }
            free(was);
            free(old);
            if (st == ST_OTHER && shy) { st = -1; rc2 = HLS_TAKEN; }
            if (st < 0) { free(mf); rc = rc2; goto done; }
            if (st != ST_SAME) {
                if (st != ST_NONE)
                    tlog(t, LOG_WARN, m->endlist ? "the saved segments belong to a different stream - starting this one fresh"
                                                 : "the live stream has moved on since then - starting with what it offers now");
                dir_clear(c->dir, ".lock");
            }
            FILE *f = fopen_u8(mf, "wb");
            if (f) { fprintf(f, "%s\n%d\n%s\n", id.path, id.n, id.text); fclose(f); }
            free(mf);
        }

        int resumed = 0;
        int64_t resumed_bytes = 0;
        for (int i = 0; i < m->nsegs && !task_aborted(t); i++) {     /* (100,000 segments take a while) */
            char *p = seg_path(c->dir, i);
            int64_t sz = file_size(p);
            if (sz >= 0) { c->segdone[i] = 1; c->done++; resumed_bytes += sz; resumed++; }
            free(p);
        }

        long mins = (long)(m->duration / 60), secs = (long)m->duration % 60;
        int conns = cfg->connections < m->nsegs ? cfg->connections : m->nsegs;
        if (conns > UL_MAX_CONN) conns = UL_MAX_CONN;
        if (conns < 1) conns = 1;
        tlog(t, LOG_DIM, "  %s%d segments  |  %ld:%02ld  |  %d connections%s", label ? label : "",
             m->nsegs, mins, secs, conns, m->nkeys ? "  |  AES-128" : "");
        if (resumed) tlog(t, LOG_DIM, "  resuming: %d segments already downloaded", resumed);

        for (int i = -m->nmaps; i < 0; i++) {
            char *mp = seg_path(c->dir, i);
            int have = file_exists(mp);
            free(mp);
            if (!have && !fetch_segment(c, i, err, sizeof err)) {
                tlog(t, LOG_ERR, "init segment: %s", err);
                rc = task_aborted(t) ? 2 : 1;
                goto done;
            }
        }

        HANDLE th[UL_MAX_CONN];
        int nth = 0;
        c->t0 = t0;
        c->alive = conns;
        for (int i = 0; i < conns; i++) {
            th[nth] = (HANDLE)_beginthreadex(NULL, 0, hls_worker, c, 0, NULL);
            if (th[nth]) nth++;
            else InterlockedDecrement(&c->alive);
        }
        double last_t = t0, speed = 0;
        int64_t last_b = 0;
        int all_done = nth == 0;
        while (!all_done) {
            DWORD wr = WaitForMultipleObjects((DWORD)nth, th, TRUE, 500);
            all_done = wr != WAIT_TIMEOUT;
            double tm = now_sec();
            int64_t bytes = c->bytes;
            if (tm - last_t >= 1.0) {
                double inst = (double)(bytes - last_b) / (tm - last_t);
                speed = speed > 0 ? speed * 0.6 + inst * 0.4 : inst;
                last_t = tm;
                last_b = bytes;
            }
            int done = c->done;
            int64_t got = resumed_bytes + bytes;
            int64_t est = done > 0 ? (int64_t)((double)got / done * m->nsegs) : -1;
            unsigned char map[UL_SEGVIEW];
            for (int k = 0; k < UL_SEGVIEW; k++) {
                int a0 = (int)((int64_t)m->nsegs * k / UL_SEGVIEW);
                int b0 = (int)((int64_t)m->nsegs * (k + 1) / UL_SEGVIEW);
                if (b0 <= a0) b0 = a0 + 1;
                if (b0 > m->nsegs) b0 = m->nsegs;
                int cnt = 0;
                for (int i = a0; i < b0; i++) cnt += c->segdone[i] ? 1 : 0;
                map[k] = b0 > a0 ? (unsigned char)(cnt * 255 / (b0 - a0)) : 0;
            }
            EnterCriticalSection(&t->lock);
            memcpy(t->segmap, map, sizeof map);
            snprintf(t->stage, sizeof t->stage, "seg %d/%d", done, m->nsegs);
            LeaveCriticalSection(&t->lock);
            t->done = got;
            t->total = est;
            t->speed = (LONG64)speed;
            t->eta = (speed > 1 && est > got) ? (LONG64)((double)(est - got) / speed) : -1;
            t->conns = nth;
            task_progress(t);
            if (nth > 1) memory_room(MEMORY_RESERVE);      /* if not, connections end */
            if (!all_done && !c->failed && disk_low(c->dir, -1)) {
                EnterCriticalSection(&c->lock);
                snprintf(c->err, sizeof c->err, "the disk is full");
                LeaveCriticalSection(&c->lock);
                t->disk_full = 1;
                InterlockedExchange(&c->failed, 1);
            }
            if ((task_aborted(t) || c->failed) && !all_done) {
                /* close connections the workers may be blocked on, then wait
                   until every one has exited: they use c, the session and cfg */
                while (WaitForMultipleObjects((DWORD)nth, th, TRUE, 200) == WAIT_TIMEOUT)
                    http_session_cancel(s);
                all_done = 1;
            }
        }
        con_progress_end();
        task_set_stage(t, "%s", "");
        for (int i = 0; i < nth; i++) CloseHandle(th[i]);

        if (task_aborted(t)) {
            tlog(t, LOG_WARN, "paused - start it again to resume.");
            rc = 2;
            goto done;
        }
        if (c->failed || c->done < m->nsegs) {
            tlog(t, LOG_ERR, "%s", c->err[0] ? c->err : "some segments could not be downloaded");
            tlog(t, LOG_INFO, "  Downloaded segments are kept - start it again to resume.");
            goto done;
        }

        /* join: maps + segments -> out */
        task_set_stage(t, "%s", "joining");
        task_progress(t);
        /* Every failure says what it was: "disk full?" for everything sent
           people looking at free space when a segment had gone missing. */
        char *tmp = xasprintf("%s.ulpart", out);
        char why[400] = "";
        FILE *fo = fopen_u8(tmp, "wb");
        if (!fo) snprintf(why, sizeof why, "cannot create %s: %s", tmp, strerror(errno));
        char *cbuf = xmalloc(1 << 20);
        for (int i = 0, map = -1; !why[0] && i < m->nsegs;) {
            int new_map = m->segs[i].map != map && m->segs[i].map >= 0;       /* comes before the segment */
            map = m->segs[i].map;
            char *p = seg_path(c->dir, new_map ? -1 - map : i);
            FILE *fi = fopen_u8(p, "rb");
            if (!fi) {
                /* gone from the cache: the next start fetches it again */
                if (new_map) snprintf(why, sizeof why, "the init segment is missing from %s", c->dir);
                else snprintf(why, sizeof why, "segment %d of %d is missing from %s", i + 1, m->nsegs, c->dir);
                c->failed = 1;
                free(p);
                break;
            }
            size_t r;
            while (!why[0] && (r = fread(cbuf, 1, 1 << 20, fi)) > 0)
                if (fwrite(cbuf, 1, r, fo) != r)
                    snprintf(why, sizeof why, errno == ENOSPC ? "the disk is full (writing %s)" : "cannot write %s: %s",
                             tmp, strerror(errno));
            if (!why[0] && ferror(fi)) snprintf(why, sizeof why, "cannot read %s", p);
            fclose(fi);
            free(p);
            if (!new_map) i++;
        }
        free(cbuf);
        if (fo && fclose(fo) != 0 && !why[0])
            snprintf(why, sizeof why, errno == ENOSPC ? "the disk is full (writing %s)" : "cannot write %s: %s",
                     tmp, strerror(errno));
        task_set_stage(t, "%s", "");
        int plain = _stricmp(dest, out) == 0;        /* `out` is the finished file itself */
        if (!why[0] && file_place(tmp, &out, cfg->overwrite || in_work_dir(out)) != 0) {
            char e[200];
            snprintf(why, sizeof why, "cannot save %s: %s (is it open in another program?)", out,
                     win_errstr(GetLastError(), e, sizeof e));
        }
        if (why[0]) {
            if (disk_full(tmp)) t->disk_full = 1;
            tlog(t, LOG_ERR, "%s", why);
            if (c->failed) tlog(t, LOG_INFO, "  Start it again: the missing part is downloaded again.");
            file_delete(tmp);
            free(tmp);
            goto done;
        }
        free(tmp);
        if (plain) { free(dest); dest = xstrdup(out); }
        file_meta_write(out, id.text, NULL);
        /* the cache is finished with: every file in it, then the folder
           (a leftover stream.txt kept the folder - and the next download
           of the same name took it for a paused one and overwrote) */
        dir_clear(c->dir, ".lock");
        CloseHandle(c->dirlock);                       /* deletes .lock: the folder is empty now */
        c->dirlock = NULL;
        dir_remove(c->dir);
    }

    /* the joined file -> the name the caller wants */
    int replace = cfg->overwrite || in_work_dir(dest);
    if (_stricmp(dest, out) != 0) {
        if (ff && str_iends(out, ".ts") && str_iends(dest, ".mp4")) {
            tlog(t, LOG_DIM, "  converting to .mp4 with ffmpeg...");
            task_set_stage(t, "%s", "converting");
            task_progress(t);
            int fr = ffmpeg_remux(ff, out, &dest, replace, t);
            task_set_stage(t, "%s", "");
            if (fr == 0) {
                file_delete(out);
                file_meta_write(dest, id.text, NULL);
            } else if (task_aborted(t)) {
                tlog(t, LOG_WARN, "paused - start it again to finish the conversion.");
                rc = 2;
                goto done;
            } else {
                free(dest);
                dest = xasprintf("%s%s", base, ext);
                if (strcmp(dest, out) != 0 && file_place(out, &dest, replace) != 0) { free(dest); dest = xstrdup(out); }
                tlog(t, LOG_WARN, "ffmpeg conversion failed; kept %s", dest);
            }
        } else if (file_place(out, &dest, replace) != 0) {
            tlog(t, LOG_ERR, "could not rename %s to %s: %s", out, dest, win_errstr(GetLastError(), err, sizeof err));
            goto done;
        }
    }
    int64_t sz = file_size(dest);
    t->done = t->total = sz;
    task_set_file(t, path_basename(dest), dest);
    tlog(t, LOG_OK, "  Done: %s in %.1fs", fmt_size(sz, a, sizeof a), now_sec() - t0);
    if (task_scan(t, cfg, dest, url)) goto done;
    *out_path = dest;
    dest = NULL;
    rc = 0;

done:
    free(dest);
    free(out);
    stream_id_free(&id);
    hls_ctx_free(c);
    return rc;
}

/* ------------------------------------------------------------------ */
/* The best video within the height cap. Variants without a resolution
   (usually audio-only) are chosen only when no variant gives one. */
static int pick_variant(const hls_variant *v, int n, int max_height)
{
    int best = -1, any_res = 0;
    for (int i = 0; i < n; i++) if (v[i].height > 0) any_res = 1;
    for (int i = 0; i < n; i++) {
        if (any_res && v[i].height <= 0) continue;
        if (max_height > 0 && v[i].height > max_height) continue;
        if (best < 0 || v[i].height > v[best].height ||
            (v[i].height == v[best].height && v[i].bw > v[best].bw))
            best = i;
    }
    if (best < 0) {  /* every video is above the cap: take the smallest */
        for (int i = 0; i < n; i++) {
            if (any_res && v[i].height <= 0) continue;
            if (best < 0 || v[i].height < v[best].height ||
                (v[i].height == v[best].height && v[i].bw > v[best].bw))
                best = i;
        }
    }
    return best < 0 ? 0 : best;
}

static char *default_base(const ul_config *cfg, const char *url)
{
    /* the user's name for it (one that ends in .m3u8 is the link's, handed on by a browser) */
    const char *given = cfg->out_name ? path_basename(cfg->out_name) : "";
    int named = *given && _stricmp(path_ext(given), ".m3u8") != 0;
    char *fn = url_filename(url);
    char *stem = named ? xstrdup(given) : fn ? path_strip_ext(fn) : xstrdup("video");
    /* "clip.mp4.m3u8" -> "clip" (it became "clip.mp4.mp4") */
    static const char *media_ext[] = { ".mp4", ".ts", ".m4s", ".m4v", ".aac", ".m4a", ".mkv", ".webm", ".mov" };
    for (size_t i = 0; i < sizeof media_ext / sizeof *media_ext; i++) {
        size_t sl = strlen(stem), el = strlen(media_ext[i]);
        if (sl > el && str_iends(stem, media_ext[i])) { stem[sl - el] = 0; break; }
    }
    static const char *generic[] = { "index", "master", "playlist", "prog_index", "chunklist",
                                     "manifest", "main", "video", "stream", "media", "mono" };
    int is_generic = 0;
    for (size_t i = 0; i < sizeof generic / sizeof *generic; i++)
        if (!named && str_istarts(stem, generic[i])) is_generic = 1;
    if (is_generic) {
        /* use the parent folder name: .../my-movie/index.m3u8 -> my-movie */
        size_t q = strcspn(url, "?#");
        char *u = xstrndup(url, q);
        char *slash = strrchr(u, '/');
        if (slash) {
            *slash = 0;
            char *parent = url_filename(u);
            if (parent && !strchr(parent, ':') && strlen(parent) > 2) {
                free(stem);
                stem = parent;
                parent = NULL;
            }
            free(parent);
        }
        free(u);
    }
    char *clean = sanitize_filename(stem);
    char *dir = category_folder(cfg, "stream.mp4");   /* a stream is a video: Video\ (#1) */
    char *base = path_join(dir, clean);
    free(dir);
    free(clean);
    free(stem);
    free(fn);
    return base;
}

/* a download of this name is paused (its segment cache is still there) */
static int hls_cache_exists(const char *base)
{
    static const char *sfx[] = { "", ".video", ".audio" };
    for (size_t i = 0; i < sizeof sfx / sizeof *sfx; i++) {
        char *p = cache_dir(base, sfx[i]);
        int e = dir_exists(p);
        free(p);
        if (e) return 1;
    }
    return 0;
}

/* a finished (or finishing) file already has this name */
static int hls_name_used(const char *base)
{
    static const char *sfx[] = { ".mp4", ".ts", ".aac" };
    for (size_t i = 0; i < sizeof sfx / sizeof *sfx; i++) {
        char *p = xasprintf("%s%s", base, sfx[i]), *w = work_base(p), *part = xasprintf("%s.ulpart", w);
        int e = file_exists(p) || file_exists(part);
        free(p);
        free(w);
        free(part);
        if (e) return 1;
    }
    return 0;
}

/* Picture and sound of a stream that has them separately: to be merged, so
   unfinished data. Two files next to the others without ffmpeg, or when an
   earlier run without it (or a failed merge) left them there. */
static char *track_base(const char *base, const char *track, int merge)
{
    static const char *const ext[] = { ".ts", ".mp4", ".aac" };
    char *p = xasprintf("%s%s", base, track);
    for (size_t i = 0; i < sizeof ext / sizeof *ext && merge; i++) {
        char *f = xasprintf("%s%s", p, ext[i]);
        if (file_exists(f)) merge = 0;
        free(f);
    }
    if (!merge) return p;
    char *w = work_base(p);
    free(p);
    return w;
}

/* a merge that failed: the two files become visible */
static void track_keep(char **file)
{
    char *o = work_outside(*file);
    if (strcmp(o, *file) != 0 && file_place(*file, &o, 0) == 0) { free(*file); *file = o; }
    else free(o);
}

/* The name the window's list has for a paused stream -> its base name, when there is unfinished data of it */
static char *resume_base(const ul_config *cfg)
{
    if (!cfg->resume_path) return NULL;
    char *o = work_outside(cfg->resume_path), *b = path_strip_ext(o);
    if (!hls_cache_exists(b)) {                     /* "clip.video.ts": stopped while the picture came */
        char *dir = path_dirname(o), *stem = work_stem(path_basename(o));
        free(b);
        b = path_join(dir, stem);
        free(dir);
        free(stem);
    }
    free(o);
    if (hls_cache_exists(b) && !hls_cache_busy(b)) return b;
    free(b);
    return NULL;
}

/* One try with the names from number *from on; HLS_TAKEN: there is unfinished data of another stream
   called so, *from is the number to go on with. */
static int hls_try(http_session *s, const ul_config *cfg, const char *url, const ul_headers *hd, const char *hint, int *from)
{
    ul_task *t = http_task(s);
    char err[256];
    char *final = NULL;
    size_t tl;
    char *text = http_get_body(s, url, hd, -1, -1, HTTP_TEXT, &tl, &final, cfg->retries, err, sizeof err, NULL);
    if (!text) { tlog(t, LOG_ERR, "cannot load playlist: %s", err); return task_aborted(t) ? 2 : 1; }
    if (!strstr(text, "#EXTM3U")) {
        tlog(t, LOG_ERR, "not a valid HLS playlist");
        free(text); free(final);
        return 1;
    }

    char *base;
    HANDLE name;                  /* (without it, e.g. no permission, the download itself says what is wrong) */
    int shy = !hint && !cfg->overwrite;
    if (hint) {
        base = path_strip_ext(hint);
        name = name_lock(base);
    } else if (*from == 0 && (base = resume_base(cfg)) != NULL) {
        name = name_lock(base);
        shy = 0;                         /* its own */
    } else {
        base = default_base(cfg, url);
        /* A free name: never one another download is saving into right now
           (the name or its segment folder is locked), and never an earlier finished
           file - "name (N)" instead. A paused "name (N)" has no file yet
           and an unlocked folder, so it is picked up again and resumes. */
        char *b = *from ? xasprintf("%s (%d)", base, *from) : xstrdup(base);
        for (int i = *from + 1; i < 100000; i++) {
            *from = i;
            name = name_lock(b);
            int busy = (name == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION) || hls_cache_busy(b);
            int used = !cfg->overwrite && !hls_cache_exists(b) && hls_name_used(b);
            if (!busy && !used) break;
            if (name != INVALID_HANDLE_VALUE) CloseHandle(name);
            name = INVALID_HANDLE_VALUE;
            free(b);
            b = xasprintf("%s (%d)", base, i);
        }
        free(base);
        base = b;
    }
    tlog(t, LOG_HEAD, "%s", path_basename(base));

    char *media_url = NULL, *audio_url = NULL, *media_text = NULL;
    if (is_master(text)) {
        hls_variant *v = NULL;
        char **aurl = NULL, **agrp = NULL;
        int na = 0;
        int nv = parse_master(text, final, &v, &aurl, &agrp, &na);
        if (nv == 0) {
            tlog(t, LOG_ERR, "the master playlist lists no streams");
        } else {
            int b = pick_variant(v, nv, cfg->max_height);
            media_url = xstrdup(v[b].url);
            if (v[b].height) tlog(t, LOG_DIM, "  quality: %dx%d, %.1f Mbps (best of %d)", v[b].width,
                                    v[b].height, (double)v[b].bw / 1e6, nv);
            if (v[b].audio_group) {
                /* the DEFAULT rendition of the group, else its first one */
                int pick = -1;
                for (int i = 0; i < na; i++) {
                    const char *g = agrp[i][0] == '*' ? agrp[i] + 1 : agrp[i];
                    if (strcmp(g, v[b].audio_group) != 0) continue;
                    if (pick < 0 || (agrp[i][0] == '*' && agrp[pick][0] != '*')) pick = i;
                }
                /* no URI: the audio is already inside the video stream */
                if (pick >= 0 && aurl[pick]) audio_url = xstrdup(aurl[pick]);
            }
        }
        for (int i = 0; i < nv; i++) { free(v[i].url); free(v[i].audio_group); }
        for (int i = 0; i < na; i++) { free(aurl[i]); free(agrp[i]); }
        free(v); free(aurl); free(agrp);
    } else {
        media_url = xstrdup(final);
        media_text = xstrdup(text);
    }
    free(text);
    free(final);
    if (!media_url) { name_unlock(name, base); free(base); return 1; }

    char *ffmpeg = find_tool("ffmpeg.exe");
    int rc;
    if (audio_url) {
        char *target = hint ? xstrdup(hint) : xasprintf("%s.mp4", base);
        char *vb = track_base(base, ".video", ffmpeg != NULL), *ab = track_base(base, ".audio", ffmpeg != NULL);
        char *vout = NULL, *aout = NULL;
        rc = hls_fetch_media(s, cfg, hd, media_url, NULL, vb, url, shy, "video: ", NULL, NULL, &vout);
        if (rc == 0) rc = hls_fetch_media(s, cfg, hd, audio_url, NULL, ab, url, 0, "audio: ", NULL, NULL, &aout);
        if (rc == 0) {
            if (ffmpeg) {
                tlog(t, LOG_DIM, "  merging audio + video with ffmpeg...");
                task_set_file(t, path_basename(target), target);
                task_set_stage(t, "%s", "merging");
                task_progress(t);
                if (ffmpeg_merge(ffmpeg, vout, aout, &target, cfg->overwrite, t) == 0) {
                    file_delete(vout);
                    file_delete(aout);
                    task_set_file(t, path_basename(target), target);
                    t->done = t->total = file_size(target);
                    tlog(t, LOG_DIM, "  Saved to %s", target);
                    rc = task_scan(t, cfg, target, url);
                } else if (task_aborted(t)) {
                    tlog(t, LOG_WARN, "paused - start it again to finish merging.");
                    rc = 2;
                } else {
                    track_keep(&vout);
                    track_keep(&aout);
                    tlog(t, LOG_WARN, "ffmpeg merge failed; kept %s and %s", vout, aout);
                    task_set_file(t, path_basename(vout), vout);
                    if (hint) rc = 1;                /* the caller needs exactly `hint` */
                }
                task_set_stage(t, "%s", "");
            } else {
                tlog(t, LOG_WARN, "This stream has picture and sound separately: saved as two files. "
                                  "To get one file, install ffmpeg (" UL_FFMPEG_HOW ") and download it again.");
                tlog(t, LOG_DIM, "  Saved %s", vout);
                tlog(t, LOG_DIM, "  Saved %s", aout);
                task_set_file(t, path_basename(vout), vout);
            }
        }
        free(vb); free(ab); free(vout); free(aout); free(target);
    } else {
        char *out = NULL;
        rc = hls_fetch_media(s, cfg, hd, media_url, media_text, base, url, shy, "", hint, ffmpeg, &out);
        if (rc == 0) tlog(t, LOG_DIM, "  Saved to %s", out);
        free(out);
    }
    free(ffmpeg);
    free(media_url);
    free(audio_url);
    free(media_text);
    name_unlock(name, base);
    free(base);
    return rc;
}

int hls_run(http_session *s, const ul_config *cfg, const char *url, const ul_headers *hd, const char *hint)
{
    int from = 0, rc;
    while ((rc = hls_try(s, cfg, url, hd, hint, &from)) == HLS_TAKEN && from < 1000)
        tlog(http_task(s), LOG_DIM, "  another stream is paused under this name: this one gets another name");
    return rc == HLS_TAKEN ? 1 : rc;
}
