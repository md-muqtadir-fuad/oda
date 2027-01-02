/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/*
 * Open Download Accelerator on Linux - HTTP/1.1 client behind the WinHTTP calls http.c makes:
 * connections are kept and used again, names are looked up once, proxies, chunked and
 * compressed answers. Everything above it (redirects, cookies, ranges, retries) is http.c.
 *
 * Any request can be closed from another thread while one is waiting on it (a pause):
 * the handle stays valid until that call has returned, which it does at once.
 */
#include "net.h"
#include <winhttp.h>
#include <poll.h>

#define HEAD_MAX   (256 * 1024)               /* answer headers */
#define MEM_MAX    ((size_t)32 << 20)         /* compressed answers (playlists, pages) */
#define IDLE_SECS  55.0                       /* how long an unused connection is kept */
#define MAX_ADDRS  8

typedef struct conn {
    struct conn  *next;
    char         *key;                        /* same key = can be used for the request */
    int           fd, reused;
    double        idle;                       /* since when nobody uses it */
    oda_tls      *tls;
    size_t        pos, len;
    unsigned char in[65536];
} conn;

enum { HT_SESSION = 1, HT_CONNECT, HT_REQUEST };
enum { BODY_LENGTH, BODY_CHUNKED, BODY_CLOSE };

typedef struct hobj {
    struct hobj *next;
    uintptr_t    id;
    int          type, refs;
    volatile int closed;
    int          fd;                          /* what the request is waiting on, -1 = nothing */
    /* session, inherited by connect and request */
    char        *proxy, *agent;
    int          proxy_auto;
    char        *host;
    int          port;
    /* request */
    char        *path;
    int          secure, insecure, unpack;
    int          t_connect, t_send, t_recv;
    char       **hdr;                         /* "Name: value" */
    int          nhdr;
    conn        *c;
    char        *sent;                        /* the request as it went out */
    char       **line;                        /* answer: status line, then headers */
    int          nline, status, no_length;
    int          mode, keep, ended;
    int          broken;                      /* the chunks make no sense: every further read fails */
    int64_t      left;                        /* of the body, or of the current chunk; never negative */
    int          first_chunk;
    unsigned char *mem;                       /* an unpacked body */
    size_t       memlen, mempos;
} hobj;

/* ------------------------------------------------------------------ */
/* handles are numbers, never reused: a closed one is simply not found */
/* ------------------------------------------------------------------ */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static hobj           *g_objs[256];
static uintptr_t       g_last_id;
static conn           *g_idle;

static HINTERNET obj_add(hobj *o)
{
    o->fd = -1;
    o->refs = 1;
    pthread_mutex_lock(&g_lock);
    o->id = ++g_last_id;
    o->next = g_objs[o->id % 256];
    g_objs[o->id % 256] = o;
    pthread_mutex_unlock(&g_lock);
    return (HINTERNET)o->id;
}

static hobj *obj_get(HINTERNET h, int type)
{
    pthread_mutex_lock(&g_lock);
    hobj *o = g_objs[(uintptr_t)h % 256];
    while (o && o->id != (uintptr_t)h) o = o->next;
    if (o && type && o->type != type) o = NULL;
    if (o) o->refs++;
    pthread_mutex_unlock(&g_lock);
    if (!o) SetLastError(ERROR_INVALID_HANDLE);
    return o;
}

static void conn_close(conn *c)
{
    if (!c) return;
    if (c->tls) tls_free(c->tls, 1);
    close(c->fd);
    free(c->key);
    free(c);
}

/* keep a connection for the next request (the newest first; the old ones go) */
static void conn_keep(conn *c)
{
    conn *old = NULL;
    c->idle = oda_mono();
    c->pos = c->len = 0;
    pthread_mutex_lock(&g_lock);
    c->next = g_idle;
    g_idle = c;
    int n = 0;
    for (conn **p = &g_idle; *p;) {
        conn *x = *p;
        if (++n > 64 || c->idle - x->idle > IDLE_SECS) { *p = x->next; x->next = old; old = x; }
        else p = &x->next;
    }
    pthread_mutex_unlock(&g_lock);
    while (old) { conn *x = old; old = x->next; conn_close(x); }
}

static conn *conn_take(const char *key)
{
    for (;;) {
        pthread_mutex_lock(&g_lock);
        conn **p = &g_idle;
        while (*p && strcmp((*p)->key, key)) p = &(*p)->next;
        conn *c = *p;
        if (c) *p = c->next;
        pthread_mutex_unlock(&g_lock);
        if (!c) return NULL;
        /* still open and silent? (a TLS server may have sent session tickets: read past them) */
        struct pollfd pf = { c->fd, POLLIN, 0 };
        int ok = oda_mono() - c->idle < IDLE_SECS;
        if (ok && poll(&pf, 1, 0) > 0) ok = c->tls && tls_read(c->tls, c->in, 1) == TLS_WANT_READ;
        if (ok) { c->reused = 1; c->next = NULL; return c; }
        conn_close(c);
    }
}

static void answer_free(hobj *o)
{
    for (int i = 0; i < o->nline; i++) free(o->line[i]);
    free(o->line);
    free(o->mem);
    o->line = NULL;
    o->mem = NULL;
    o->nline = 0;
    o->memlen = o->mempos = 0;
}

static void obj_put(hobj *o)
{
    pthread_mutex_lock(&g_lock);
    int left = --o->refs;
    pthread_mutex_unlock(&g_lock);
    if (left) return;
    /* read to the end, and nothing came behind it: can be used again */
    if (o->c && o->ended && o->keep && o->c->pos == o->c->len) conn_keep(o->c);
    else conn_close(o->c);
    answer_free(o);
    for (int i = 0; i < o->nhdr; i++) free(o->hdr[i]);
    free(o->hdr); free(o->proxy); free(o->agent); free(o->host); free(o->path); free(o->sent);
    free(o);
}

BOOL WinHttpCloseHandle(HINTERNET h)
{
    pthread_mutex_lock(&g_lock);
    hobj **p = &g_objs[(uintptr_t)h % 256];
    while (*p && (*p)->id != (uintptr_t)h) p = &(*p)->next;
    hobj *o = *p;
    if (o) {
        *p = o->next;
        o->closed = 1;
        if (o->refs > 1 && o->fd >= 0) shutdown(o->fd, SHUT_RDWR);      /* wakes whoever is waiting on it */
    }
    pthread_mutex_unlock(&g_lock);
    if (!o) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    obj_put(o);
    return TRUE;
}

static BOOL err(DWORD e) { SetLastError(e); return FALSE; }

static void watch_fd(hobj *o, int fd)
{
    pthread_mutex_lock(&g_lock);
    o->fd = fd;
    pthread_mutex_unlock(&g_lock);
}

/* 1 ready, 0 out of time or closed (GetLastError()) */
static int wait_fd(hobj *o, int fd, short what, int ms)
{
    double end = oda_mono() + ms / 1000.0;
    for (;;) {
        if (o->closed) return err(ERROR_WINHTTP_OPERATION_CANCELLED);
        double left = end - oda_mono();
        if (left <= 0) return err(ERROR_WINHTTP_TIMEOUT);
        struct pollfd pf = { fd, what, 0 };
        if (poll(&pf, 1, left > 0.25 ? 250 : (int)(left * 1000) + 1) > 0)
            return o->closed ? err(ERROR_WINHTTP_OPERATION_CANCELLED) : 1;
    }
}

/* ------------------------------------------------------------------ */
/* names -> addresses: looked up once a minute, by one thread for all  */
/* ------------------------------------------------------------------ */
typedef struct { struct sockaddr_storage sa; socklen_t len; } addr;

typedef struct name {
    struct name *next;
    char        *host;
    int          state;                       /* 0 being looked up, 1 found, -1 unknown */
    double       when;
    addr         a[MAX_ADDRS];
    int          n;
} name;

static pthread_mutex_t g_dns_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_dns_done = PTHREAD_COND_INITIALIZER;
static name           *g_names;

static void *dns_thread(void *arg)
{
    name *x = arg;                            /* entries are never freed while state is 0 */
    struct addrinfo hints = { .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM, .ai_protocol = IPPROTO_TCP }, *res = NULL;
    int r = getaddrinfo(x->host, NULL, &hints, &res);
    addr a[MAX_ADDRS];
    int n = 0;
    /* in the order given, but the two kinds (IPv4, IPv6) by turns: one of them may not work here */
    int first = res ? res->ai_family : 0;
    struct addrinfo *q[2] = { res, res };
    for (int k = 0; r == 0 && n < MAX_ADDRS && (q[0] || q[1]); k ^= 1) {
        while (q[k] && (q[k]->ai_family == first) != (k == 0)) q[k] = q[k]->ai_next;
        if (!q[k]) { if (!q[k ^ 1]) break; continue; }
        if (q[k]->ai_addrlen <= sizeof a[n].sa) {
            memcpy(&a[n].sa, q[k]->ai_addr, q[k]->ai_addrlen);
            a[n++].len = q[k]->ai_addrlen;
        }
        q[k] = q[k]->ai_next;
    }
    if (res) freeaddrinfo(res);
    pthread_mutex_lock(&g_dns_lock);
    memcpy(x->a, a, sizeof a);
    x->n = n;
    x->when = oda_mono();
    x->state = n ? 1 : -1;
    pthread_cond_broadcast(&g_dns_done);
    pthread_mutex_unlock(&g_dns_lock);
    return NULL;
}

static int look_up(hobj *o, const char *host, addr *out)
{
    double end = oda_mono() + o->t_connect / 1000.0;
    int mine = 0;
    pthread_mutex_lock(&g_dns_lock);
    name *x = g_names;
    while (x && strcmp(x->host, host)) x = x->next;
    if (!x) {
        x = xcalloc(1, sizeof *x);
        x->host = xstrdup(host);
        x->next = g_names;
        g_names = x;
        mine = 1;
    } else if (x->state && (x->state < 0 || oda_mono() - x->when > 60)) {
        x->state = 0;
        mine = 1;
    }
    if (mine) {
        pthread_mutex_unlock(&g_dns_lock);
        oda_thread(dns_thread, x);
        pthread_mutex_lock(&g_dns_lock);
    }
    while (!x->state && !o->closed && oda_mono() < end) {
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        t.tv_nsec += 100000000;
        if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(&g_dns_done, &g_dns_lock, &t);
    }
    int n = x->state > 0 ? x->n : 0;
    memcpy(out, x->a, sizeof x->a);
    int late = !x->state;
    pthread_mutex_unlock(&g_dns_lock);
    if (o->closed) return err(ERROR_WINHTTP_OPERATION_CANCELLED);
    if (!n) return err(late ? ERROR_WINHTTP_TIMEOUT : ERROR_WINHTTP_NAME_NOT_RESOLVED);
    return n;
}

/* this address answered: try it first next time */
static void prefer(const char *host, const addr *a)
{
    pthread_mutex_lock(&g_dns_lock);
    name *x = g_names;
    while (x && strcmp(x->host, host)) x = x->next;
    for (int i = 1; x && x->state > 0 && i < x->n; i++)
        if (x->a[i].len == a->len && !memcmp(&x->a[i].sa, &a->sa, a->len)) {
            addr t = x->a[i];
            memmove(&x->a[1], &x->a[0], sizeof t * (size_t)i);
            x->a[0] = t;
            break;
        }
    pthread_mutex_unlock(&g_dns_lock);
}

/* TCP connection to host:port. An address that does not answer within a quarter of a
   second gets company from the next one; the first to answer is used. */
static int tcp_open(hobj *o, const char *host, int port)
{
    addr a[MAX_ADDRS];
    int n = look_up(o, host, a);
    if (!n) return -1;
    struct pollfd pf[MAX_ADDRS];
    int which[MAX_ADDRS], np = 0, next = 0, fd = -1, why = 0;
    double now = oda_mono(), end = now + o->t_connect / 1000.0, t_next = now;
    while (fd < 0) {
        now = oda_mono();
        if (o->closed) { why = ERROR_WINHTTP_OPERATION_CANCELLED; break; }
        if (now >= end) { why = ERROR_WINHTTP_TIMEOUT; break; }
        if (next < n && now >= t_next) {
            struct sockaddr_storage sa = a[next].sa;
            if (sa.ss_family == AF_INET6) ((struct sockaddr_in6 *)&sa)->sin6_port = htons((uint16_t)port);
            else ((struct sockaddr_in *)&sa)->sin_port = htons((uint16_t)port);
            int s = (socket)(sa.ss_family, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, IPPROTO_TCP);
            int r = s >= 0 ? (connect)(s, (struct sockaddr *)&sa, a[next].len) : -1;
            if (r == 0) { fd = s; which[0] = next; pf[0].fd = -1; }
            else if (s >= 0 && errno == EINPROGRESS) {
                pf[np] = (struct pollfd){ s, POLLOUT, 0 };
                which[np++] = next;
                t_next = now + 0.25;
            } else if (s >= 0) close(s);
            next++;
            if (r == 0) { prefer(host, &a[which[0]]); break; }
            continue;
        }
        if (!np && next >= n) { why = ERROR_WINHTTP_CANNOT_CONNECT; break; }
        double w = end - now;
        if (next < n && t_next - now < w) w = t_next - now;
        if (w > 0.1) w = 0.1;
        if (poll(pf, (nfds_t)np, (int)(w * 1000) + 1) <= 0) continue;
        for (int i = 0; i < np && fd < 0; i++) {
            if (!pf[i].revents) continue;
            int e = 0;
            socklen_t l = sizeof e;
            getsockopt(pf[i].fd, SOL_SOCKET, SO_ERROR, &e, &l);
            if (!e) { fd = pf[i].fd; prefer(host, &a[which[i]]); }
            else { close(pf[i].fd); t_next = now; }                /* refused: the next one at once */
            np--;
            pf[i] = pf[np];
            which[i] = which[np];
            i--;
        }
    }
    for (int i = 0; i < np; i++) close(pf[i].fd);
    if (fd < 0) { SetLastError((DWORD)why); return -1; }
    int on = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
    return fd;
}

/* ------------------------------------------------------------------ */
/* proxies: -x, else the usual environment variables                   */
/* ------------------------------------------------------------------ */
/* NULL = direct. "host:port", maybe with "user:password@" in front; *bad = one we cannot use */
static char *proxy_for(const hobj *o, int *bad)
{
    const char *p = NULL, *host = o->host;
    size_t n = 0;
    *bad = 0;
    if (o->proxy && *o->proxy) {
        if (!strpbrk(host, ".:")) return NULL;                       /* names of the local network, as in WinHTTP */
        /* "host:port", or "http=host:port;https=host:port" */
        const char *want = o->secure ? "https=" : "http=";
        for (const char *s = o->proxy; *s && !p;) {
            s += strspn(s, "; ");
            size_t l = strcspn(s, "; ");
            const char *eq = memchr(s, '=', l), *at = memchr(s, '@', l);
            if (!eq || (at && at < eq)) { p = s; n = l; }
            else if (!strncasecmp(s, want, strlen(want))) { p = eq + 1; n = l - (size_t)(p - s); }
            s += l;
        }
    } else if (o->proxy_auto) {
        const char *env = getenv(o->secure ? "https_proxy" : "http_proxy");
        if ((!env || !*env) && o->secure) env = getenv("HTTPS_PROXY");
        if (!env || !*env) env = getenv("all_proxy");
        if (!env || !*env) env = getenv("ALL_PROXY");
        const char *no = getenv("no_proxy");
        if (!no) no = getenv("NO_PROXY");
        for (const char *s = no ? no : ""; *s;) {
            s += strspn(s, ", ");
            size_t l = strcspn(s, ", ");
            char *d = xstrndup(s, l);
            int hit = l && (!strcmp(d, "*") || host_matches(host, d));
            free(d);
            if (hit) return NULL;
            s += l;
        }
        if (env && *env) { p = env; n = strlen(env); }
    }
    if (!n) return NULL;
    char *s = xstrndup(p, n), *sep = strstr(s, "://");
    if (sep) {
        if (strncasecmp(s, "http://", 7)) *bad = 1;                  /* socks5://, https:// */
        memmove(s, sep + 3, strlen(sep + 3) + 1);
    }
    s[strcspn(s, "/")] = 0;
    return s;
}

static char *base64(const char *s)
{
    static const char c[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    sbuf b = { 0 };
    for (size_t n = strlen(s); n; ) {
        unsigned v = (unsigned char)s[0] << 16 | (n > 1 ? (unsigned char)s[1] << 8 : 0) | (n > 2 ? (unsigned char)s[2] : 0);
        sb_putc(&b, c[v >> 18]);
        sb_putc(&b, c[v >> 12 & 63]);
        sb_putc(&b, n > 1 ? c[v >> 6 & 63] : '=');
        sb_putc(&b, n > 2 ? c[v & 63] : '=');
        size_t k = n < 3 ? n : 3;
        s += k;
        n -= k;
    }
    return sb_steal(&b);
}

/* ------------------------------------------------------------------ */
/* sending and receiving                                               */
/* ------------------------------------------------------------------ */
static int send_all(hobj *o, const char *p, size_t n)
{
    conn *c = o->c;
    while (n) {
        int r, what = POLLOUT;
        if (o->closed) return err(ERROR_WINHTTP_OPERATION_CANCELLED);
        if (c->tls) {
            r = tls_write(c->tls, p, n);
            if (r == TLS_ERROR) return 0;
            if (r == TLS_WANT_READ) what = POLLIN;
        } else {
            r = (int)send(c->fd, p, n, MSG_NOSIGNAL | MSG_DONTWAIT);
            if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) return err(ERROR_WINHTTP_CONNECTION_ERROR);
        }
        if (r > 0) { p += r; n -= (size_t)r; }
        else if (!wait_fd(o, c->fd, (short)what, o->t_send)) return 0;
    }
    return 1;
}

#define NOTHING_YET (-2)

/* > 0 bytes, 0 the end of the connection, -1 error, NOTHING_YET (only without `wait`) */
static int receive(hobj *o, void *buf, size_t n, int wait)
{
    conn *c = o->c;
    for (;;) {
        int r, what = POLLIN;
        if (o->closed) { err(ERROR_WINHTTP_OPERATION_CANCELLED); return -1; }
        if (c->tls) {
            r = tls_read(c->tls, buf, n);
            if (r >= 0) return r;
            if (r == TLS_ERROR) return -1;
            if (r == TLS_WANT_WRITE) what = POLLOUT;
        } else {
            r = (int)recv(c->fd, buf, n, MSG_DONTWAIT);
            if (r >= 0) return r;
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) { err(ERROR_WINHTTP_CONNECTION_ERROR); return -1; }
        }
        if (!wait) return NOTHING_YET;
        if (!wait_fd(o, c->fd, (short)what, o->t_recv)) return -1;
    }
}

static int fill(hobj *o, int wait)
{
    conn *c = o->c;
    int r = receive(o, c->in, sizeof c->in, wait);
    c->pos = 0;
    c->len = r > 0 ? (size_t)r : 0;
    return r;
}

static int take_bytes(hobj *o, void *buf, size_t n, int wait)
{
    conn *c = o->c;
    if (c->pos == c->len) {
        if (n >= sizeof c->in) return receive(o, buf, n, wait);      /* big reads go straight to the caller */
        int r = fill(o, wait);
        if (r <= 0) return r;
    }
    if (n > c->len - c->pos) n = c->len - c->pos;
    memcpy(buf, c->in + c->pos, n);
    c->pos += n;
    return (int)n;
}

/* one line without its line end; *budget = bytes the whole head may still take.
   1 ok, 0 the connection ended before the first byte, -1 error */
static int read_line(hobj *o, sbuf *l, int *budget)
{
    conn *c = o->c;
    l->len = 0;
    for (;;) {
        if (c->pos == c->len) {
            int r = fill(o, 1);
            if (r == 0 && !l->len) return 0;
            if (r == 0) err(ERROR_WINHTTP_INVALID_SERVER_RESPONSE);
            if (r <= 0) return -1;
        }
        unsigned char *s = c->in + c->pos, *nl = memchr(s, '\n', c->len - c->pos);
        size_t n = nl ? (size_t)(nl - s) : c->len - c->pos;
        if ((int64_t)n + 1 > *budget) { err(ERROR_WINHTTP_INVALID_SERVER_RESPONSE); return -1; }
        *budget -= (int)n + 1;
        sb_putn(l, (char *)s, n);
        c->pos += n + (nl != NULL);
        if (nl) break;
    }
    if (l->len && l->s[l->len - 1] == '\r') l->s[--l->len] = 0;
    return 1;
}

static void drop_conn(hobj *o)
{
    watch_fd(o, -1);
    conn_close(o->c);
    o->c = NULL;
}

/* "CONNECT host:port" through a proxy */
static int tunnel(hobj *o, const char *auth)
{
    char *q = xasprintf("CONNECT %s:%d HTTP/1.1\r\nHost: %s:%d\r\n%s\r\n", o->host, o->port, o->host, o->port, auth);
    int ok = send_all(o, q, strlen(q)), budget = HEAD_MAX, status = 0;
    free(q);
    sbuf l = { 0 };
    for (int first = 1; ok; first = 0) {
        if (read_line(o, &l, &budget) <= 0) { ok = 0; break; }
        if (first) status = l.len > 9 && !strncmp(l.s, "HTTP/1.", 7) ? atoi(l.s + 9) : 0;
        if (!l.len) break;
    }
    sb_free(&l);
    if (ok && status / 100 != 2) ok = err(ODA_ERROR_PROXY);
    return ok;
}

/* a connection for the request: a kept one (unless `fresh`) or a new one */
static int conn_get(hobj *o, int fresh)
{
    int bad;
    char *px = proxy_for(o, &bad);
    if (bad) { free(px); return err(ODA_ERROR_PROXY); }
    char *key = xasprintf("%s://%s:%d|%s|%d", o->secure ? "https" : "http", o->host, o->port, px ? px : "", o->insecure);
    conn *c = fresh ? NULL : conn_take(key);
    if (c) {
        free(key);
        free(px);
        o->c = c;
        watch_fd(o, c->fd);
        return 1;
    }
    char *at = px ? strrchr(px, '@') : NULL, *host, *auth = xstrdup("");
    int port = o->port;
    if (px) {
        if (at) {
            char *up = url_decode(px, (size_t)(at - px)), *b = base64(up);
            free(auth);
            auth = xasprintf("Proxy-Authorization: Basic %s\r\n", b);
            free(up);
            free(b);
        }
        char *h = at ? at + 1 : px, *rb = strchr(h, ']'), *colon = strrchr(rb ? rb : h, ':');
        port = colon ? atoi(colon + 1) : 8080;
        host = colon ? xstrndup(h, (size_t)(colon - h)) : xstrdup(h);
    } else host = xstrdup(o->host);
    size_t hl = strlen(host);
    if (hl > 2 && host[0] == '[' && host[hl - 1] == ']') { memmove(host, host + 1, hl); host[hl - 2] = 0; }
    int fd = tcp_open(o, host, port);
    int ok = fd >= 0;
    if (ok) {
        c = xcalloc(1, sizeof *c);
        c->fd = fd;
        c->key = key;
        key = NULL;
        o->c = c;
        watch_fd(o, fd);
        if (px && o->secure) ok = tunnel(o, auth);
        if (ok && o->secure) {
            char *name = xstrdup(o->host);
            size_t nl = strlen(name);
            if (nl > 2 && name[0] == '[') { memmove(name, name + 1, nl); name[nl - 2] = 0; }
            c->tls = tls_new(fd, name, o->insecure, c->key);
            free(name);
            ok = c->tls != NULL;
            for (int r = 1; ok && r != 0;) {
                r = tls_handshake(c->tls);
                if (r == TLS_ERROR) ok = 0;
                else if (r) ok = wait_fd(o, fd, r == TLS_WANT_WRITE ? POLLOUT : POLLIN, o->t_recv);
            }
        }
        if (!ok) { DWORD e = GetLastError(); drop_conn(o); SetLastError(e); }
    }
    free(key); free(px); free(auth); free(host);
    return ok;
}

static const char *own_header(const hobj *o, const char *name)
{
    size_t n = strlen(name);
    for (int i = 0; i < o->nhdr; i++)
        if (!strncasecmp(o->hdr[i], name, n) && o->hdr[i][n] == ':') return o->hdr[i];
    return NULL;
}

static int send_request(hobj *o, int fresh)
{
    if (!conn_get(o, fresh)) return 0;
    if (!o->sent) {
        sbuf b = { 0 };
        int bad, std = o->port == (o->secure ? 443 : 80);
        char *px = o->secure ? NULL : proxy_for(o, &bad), *at = px ? strrchr(px, '@') : NULL;
        sb_puts(&b, "GET ");
        if (px) { sb_printf(&b, "http://%s", o->host); if (!std) sb_printf(&b, ":%d", o->port); }
        sb_printf(&b, "%s HTTP/1.1\r\n", o->path);
        if (!own_header(o, "Host")) {
            sb_printf(&b, "Host: %s", o->host);
            if (!std) sb_printf(&b, ":%d", o->port);
            sb_puts(&b, "\r\n");
        }
        if (!own_header(o, "User-Agent")) sb_printf(&b, "User-Agent: %s\r\n", o->agent);
        if (!own_header(o, "Connection")) sb_puts(&b, "Connection: Keep-Alive\r\n");
        if (o->unpack && !own_header(o, "Accept-Encoding")) sb_puts(&b, "Accept-Encoding: gzip, deflate\r\n");
        if (at) {
            char *up = url_decode(px, (size_t)(at - px)), *c = base64(up);
            sb_printf(&b, "Proxy-Authorization: Basic %s\r\n", c);
            free(up);
            free(c);
        }
        for (int i = 0; i < o->nhdr; i++) sb_printf(&b, "%s\r\n", o->hdr[i]);
        sb_puts(&b, "\r\n");
        free(px);
        o->sent = sb_steal(&b);
    }
    return send_all(o, o->sent, strlen(o->sent));
}

BOOL WinHttpSendRequest(HINTERNET h, const wchar_t *headers, DWORD hlen, void *body, DWORD blen, DWORD total, uintptr_t ctx)
{
    (void)headers; (void)hlen; (void)body; (void)blen; (void)total; (void)ctx;
    hobj *o = obj_get(h, HT_REQUEST);
    if (!o) return FALSE;
    int ok = send_request(o, 0);
    if (!ok && o->c && o->c->reused && !o->closed) {           /* the server had closed the kept one */
        drop_conn(o);
        ok = send_request(o, 1);
    }
    DWORD e = GetLastError();
    obj_put(o);
    SetLastError(e);
    return ok;
}

/* ------------------------------------------------------------------ */
/* the answer                                                          */
/* ------------------------------------------------------------------ */
/* the i-th header of that name, without the blanks around it. malloc'ed or NULL */
static char *header(const hobj *o, const char *name, int i)
{
    size_t n = strlen(name);
    for (int k = 1; k < o->nline; k++)
        if (!strncasecmp(o->line[k], name, n) && o->line[k][n] == ':' && i-- == 0)
            return str_trim(xstrdup(o->line[k] + n + 1));
    return NULL;
}

/* 1 ok, 0 the connection ended before any answer, -1 error */
static int read_head(hobj *o)
{
    sbuf l = { 0 };
    int budget = HEAD_MAX, r;
    do {
        answer_free(o);
        while ((r = read_line(o, &l, &budget)) == 1 && !l.len) { }     /* a stray empty line in front */
        if (r != 1) break;
        o->status = l.len >= 12 && !strncmp(l.s, "HTTP/1.", 7) && l.s[8] == ' ' ? atoi(l.s + 9) : 0;
        if (o->status < 100 || o->status > 999) { err(ERROR_WINHTTP_INVALID_SERVER_RESPONSE); r = -1; break; }
        do {
            /* a line that starts with a blank continues the one before */
            if (o->nline > 1 && (l.s[0] == ' ' || l.s[0] == '\t')) {
                char *j = xasprintf("%s %s", o->line[o->nline - 1], l.s);
                free(o->line[o->nline - 1]);
                o->line[o->nline - 1] = j;
                continue;
            }
            o->line = xrealloc(o->line, sizeof *o->line * (size_t)(o->nline + 1));
            o->line[o->nline++] = xstrndup(l.s, strlen(l.s));
        } while ((r = read_line(o, &l, &budget)) == 1 && l.len);
        if (r == 0) { err(ERROR_WINHTTP_INVALID_SERVER_RESPONSE); r = -1; }
    } while (r == 1 && o->status / 100 == 1);                          /* 100 Continue... */
    sb_free(&l);
    return r;
}

static int next_chunk(hobj *o)
{
    if (o->broken) return err(ERROR_WINHTTP_INVALID_SERVER_RESPONSE);
    sbuf l = { 0 };
    int budget = 16384, r = 1;
    if (!o->first_chunk) r = read_line(o, &l, &budget);                /* the line end after the last one */
    o->first_chunk = 0;
    if (r == 1 && !l.len) r = read_line(o, &l, &budget);
    char *e = NULL;
    unsigned long long n = r == 1 ? strtoull(l.s, &e, 16) : 0;
    if (r == 1 && (e == l.s || n > INT64_MAX || !isxdigit((unsigned char)l.s[0]))) { err(ERROR_WINHTTP_INVALID_SERVER_RESPONSE); r = -1; }
    if (r == 1 && n == 0) {                                            /* the end: skip the trailer */
        while ((r = read_line(o, &l, &budget)) == 1 && l.len) { }
        if (r != 1) o->keep = 0;
        o->ended = 1;
        r = 1;
    }
    sb_free(&l);
    if (r == 0) err(ERROR_WINHTTP_CONNECTION_ERROR);
    o->broken = r != 1;
    o->left = o->broken ? 0 : (int64_t)n;      /* a length that was refused must not be used as one */
    return r == 1;
}

/* the connection ended: fine only when nothing said how long the body is */
static int body_cut(hobj *o)
{
    if (o->mode == BODY_CLOSE) { o->ended = 1; return 0; }
    err(ERROR_WINHTTP_CONNECTION_ERROR);
    return -1;
}

/* like receive(), but the body only */
static int read_body(hobj *o, void *buf, size_t n, int wait)
{
    if (o->mem) {
        if (n > o->memlen - o->mempos) n = o->memlen - o->mempos;
        memcpy(buf, o->mem + o->mempos, n);
        o->mempos += n;
        return (int)n;
    }
    if (o->ended) return 0;
    if (o->mode == BODY_CHUNKED && o->left == 0) {
        if (!wait && o->c->pos == o->c->len) return NOTHING_YET;
        if (!next_chunk(o)) return -1;
        if (o->ended) return 0;
    }
    if (o->mode != BODY_CLOSE && n > (uint64_t)o->left) n = (size_t)o->left;
    int r = take_bytes(o, buf, n, wait);
    if (r == 0) return body_cut(o);
    if (r > 0 && o->mode != BODY_CLOSE) {
        o->left -= r;
        if (o->mode == BODY_LENGTH && o->left == 0) o->ended = 1;
    }
    return r;
}

/* a compressed answer is read whole, then unpacked */
static int unpack(hobj *o)
{
    sbuf b = { 0 };
    char *tmp = xmalloc(65536);
    int r;
    while ((r = read_body(o, tmp, 65536, 1)) > 0 && b.len < MEM_MAX) sb_putn(&b, tmp, (size_t)r);
    free(tmp);
    if (r == 0) {
        o->mem = b.len ? inflate_all((unsigned char *)b.s, b.len, 2 * MEM_MAX, &o->memlen) : (unsigned char *)xstrdup("");
        if (!o->mem) { err(ERROR_WINHTTP_INVALID_SERVER_RESPONSE); r = -1; }
    } else if (r > 0) { err(ERROR_WINHTTP_INVALID_SERVER_RESPONSE); r = -1; }
    sb_free(&b);
    o->no_length = 1;
    return r == 0;
}

BOOL WinHttpReceiveResponse(HINTERNET h, void *reserved)
{
    (void)reserved;
    hobj *o = obj_get(h, HT_REQUEST);
    if (!o) return FALSE;
    int r = o->c ? read_head(o) : -1;
    if (r != 1 && o->c && o->c->reused && !o->nline && !o->closed && GetLastError() != ERROR_WINHTTP_TIMEOUT) {
        /* a kept connection the server was just closing: once more on a new one */
        drop_conn(o);
        r = send_request(o, 1) ? read_head(o) : -1;
    } else if (r == 0) {
        err(ERROR_WINHTTP_CONNECTION_ERROR);
    }
    int ok = r == 1;
    if (ok) {
        char *te = header(o, "Transfer-Encoding", 0), *cl = header(o, "Content-Length", 0), *cc = header(o, "Connection", 0);
        char *ce = header(o, "Content-Encoding", 0);
        int http10 = !strncmp(o->line[0], "HTTP/1.0", 8);
        o->keep = cc ? (http10 ? str_istr(cc, "keep-alive") != NULL : !str_istr(cc, "close")) : !http10;
        o->ended = o->broken = 0;
        o->left = 0;
        o->mode = BODY_CLOSE;
        if (o->status == 204 || o->status == 304) { o->ended = 1; o->mode = BODY_LENGTH; }
        else if (te && str_istr(te, "chunked")) { o->mode = BODY_CHUNKED; o->first_chunk = 1; o->no_length = 1; }
        else if (cl && isdigit((unsigned char)*cl)) {
            char *e;
            errno = 0;
            long long n = strtoll(cl, &e, 10);
            if (!*e && errno == 0 && n >= 0) { o->mode = BODY_LENGTH; o->left = n; o->ended = n == 0; }
        }
        if (o->mode == BODY_CLOSE) o->keep = 0;
        if (o->unpack && ce && (str_istr(ce, "gzip") || str_istr(ce, "deflate")) && !o->ended) ok = unpack(o);
        free(te); free(cl); free(cc); free(ce);
    }
    DWORD e = GetLastError();
    obj_put(o);
    SetLastError(e);
    return ok;
}

BOOL WinHttpReadData(HINTERNET h, void *buf, DWORD len, DWORD *got)
{
    hobj *o = obj_get(h, HT_REQUEST);
    *got = 0;
    if (!o) return FALSE;
    int r = 0;
    while (*got < len && o->nline && (r = read_body(o, (char *)buf + *got, len - *got, *got == 0)) > 0) *got += (DWORD)r;
    DWORD e = GetLastError();
    obj_put(o);
    SetLastError(e);
    return *got || r >= 0;                     /* an error after some data is reported by the next call */
}

BOOL WinHttpQueryDataAvailable(HINTERNET h, DWORD *n)
{
    hobj *o = obj_get(h, HT_REQUEST);
    *n = 0;
    if (!o) return FALSE;
    int ok = 1;
    if (o->mem) *n = (DWORD)(o->memlen - o->mempos);
    else if (!o->ended && o->c) {
        conn *c = o->c;
        if (o->mode == BODY_CHUNKED && o->left == 0) ok = next_chunk(o);
        if (ok && !o->ended && c->pos == c->len) {
            int r = fill(o, 1);
            if (r < 0 || (r == 0 && body_cut(o) < 0)) ok = 0;
        }
        if (ok && !o->ended) {
            int64_t k = (int64_t)(c->len - c->pos);
            *n = (DWORD)(o->mode != BODY_CLOSE && k > o->left ? o->left : k);
        }
    }
    DWORD e = GetLastError();
    obj_put(o);
    SetLastError(e);
    return ok;
}

/* bytes -> one character each: http.c turns them back and looks whether they are UTF-8 */
static BOOL give(const char *s, void *buf, DWORD *len)
{
    size_t n = strlen(s), need = (n + 1) * sizeof(wchar_t);
    if (!buf || *len < need) { *len = (DWORD)need; return err(ERROR_INSUFFICIENT_BUFFER); }
    for (size_t i = 0; i <= n; i++) ((wchar_t *)buf)[i] = (unsigned char)s[i];
    *len = (DWORD)(n * sizeof(wchar_t));
    return TRUE;
}

BOOL WinHttpQueryHeaders(HINTERNET h, DWORD what, const wchar_t *name, void *buf, DWORD *len, DWORD *index)
{
    static const struct { DWORD what; const char *name; } names[] = {
        { WINHTTP_QUERY_CONTENT_TYPE, "Content-Type" }, { WINHTTP_QUERY_CONTENT_LENGTH, "Content-Length" },
        { WINHTTP_QUERY_LAST_MODIFIED, "Last-Modified" }, { WINHTTP_QUERY_LOCATION, "Location" },
        { WINHTTP_QUERY_RETRY_AFTER, "Retry-After" }, { WINHTTP_QUERY_SET_COOKIE, "Set-Cookie" },
        { WINHTTP_QUERY_CONTENT_DISPOSITION, "Content-Disposition" }, { WINHTTP_QUERY_CONTENT_RANGE, "Content-Range" },
        { WINHTTP_QUERY_ETAG, "ETag" }, { WINHTTP_QUERY_CONTENT_ENCODING, "Content-Encoding" },
    };
    (void)name;
    hobj *o = obj_get(h, HT_REQUEST);
    if (!o) return FALSE;
    DWORD q = what & 0xFFFF;
    BOOL ok = FALSE;
    char *v = NULL;
    if (q == WINHTTP_QUERY_STATUS_CODE) {
        *(DWORD *)buf = (DWORD)o->status;
        ok = TRUE;
    } else if (q == WINHTTP_QUERY_RAW_HEADERS_CRLF) {
        sbuf b = { 0 };
        for (int i = 0; i < o->nline; i++) sb_printf(&b, "%s\r\n", o->line[i]);
        v = what & WINHTTP_QUERY_FLAG_REQUEST_HEADERS ? xstrdup(o->sent ? o->sent : "") : sb_steal(&b);
        sb_free(&b);
    } else if (!(q == WINHTTP_QUERY_CONTENT_LENGTH && o->no_length)) {
        for (size_t i = 0; i < sizeof names / sizeof *names; i++)
            if (names[i].what == q) v = header(o, names[i].name, index ? (int)*index : 0);
    }
    if (v) {
        ok = give(v, buf, len);
        if (ok && index) ++*index;
        free(v);
    } else if (!ok) err(ERROR_WINHTTP_HEADER_NOT_FOUND);
    DWORD e = GetLastError();
    obj_put(o);
    SetLastError(e);
    return ok;
}

/* ------------------------------------------------------------------ */
/* setting up                                                          */
/* ------------------------------------------------------------------ */
HINTERNET WinHttpOpen(const wchar_t *agent, DWORD access, const wchar_t *proxy, const wchar_t *bypass, DWORD flags)
{
    (void)bypass; (void)flags;
    hobj *o = xcalloc(1, sizeof *o);
    o->type = HT_SESSION;
    o->agent = w_to_u8(agent);
    o->proxy = access == WINHTTP_ACCESS_TYPE_NAMED_PROXY && proxy ? w_to_u8(proxy) : NULL;
    o->proxy_auto = access != WINHTTP_ACCESS_TYPE_NAMED_PROXY;
    return obj_add(o);
}

static hobj *child(HINTERNET parent, int type, int want)
{
    hobj *p = obj_get(parent, want);
    if (!p) return NULL;
    hobj *o = xcalloc(1, sizeof *o);
    o->type = type;
    o->agent = xstrdup(p->agent);
    o->proxy = p->proxy ? xstrdup(p->proxy) : NULL;
    o->proxy_auto = p->proxy_auto;
    o->host = p->host ? xstrdup(p->host) : NULL;
    o->port = p->port;
    obj_put(p);
    return o;
}

HINTERNET WinHttpConnect(HINTERNET session, const wchar_t *host, INTERNET_PORT port, DWORD reserved)
{
    (void)reserved;
    hobj *o = child(session, HT_CONNECT, HT_SESSION);
    if (!o) return NULL;
    o->host = oda_ascii_host(host);
    o->port = port;
    return obj_add(o);
}

HINTERNET WinHttpOpenRequest(HINTERNET conn_, const wchar_t *verb, const wchar_t *path, const wchar_t *version,
                             const wchar_t *referrer, const wchar_t **accept, DWORD flags)
{
    (void)verb; (void)version; (void)referrer; (void)accept;
    hobj *o = child(conn_, HT_REQUEST, HT_CONNECT);
    if (!o) return NULL;
    /* what may not stand in a request line is escaped; "%" stays as it is */
    char *p = w_to_u8(path);
    sbuf b = { 0 };
    for (const unsigned char *s = (unsigned char *)p; *s; s++) {
        if (*s <= ' ' || *s >= 0x7F || strchr("\"<>", *s)) sb_printf(&b, "%%%02X", *s);
        else sb_putc(&b, (char)*s);
    }
    free(p);
    o->path = sb_steal(&b);
    o->secure = (flags & WINHTTP_FLAG_SECURE) != 0;
    o->t_connect = o->t_send = o->t_recv = 30000;
    return obj_add(o);
}

BOOL WinHttpSetTimeouts(HINTERNET h, int resolve, int connect_ms, int send_ms, int receive_ms)
{
    (void)resolve;
    hobj *o = obj_get(h, HT_REQUEST);
    if (!o) return FALSE;
    o->t_connect = connect_ms;
    o->t_send = send_ms;
    o->t_recv = receive_ms;
    obj_put(o);
    return TRUE;
}

BOOL WinHttpSetOption(HINTERNET h, DWORD option, void *value, DWORD len)
{
    (void)len;
    hobj *o = obj_get(h, 0);
    if (!o) return FALSE;
    if (option == WINHTTP_OPTION_SECURITY_FLAGS) o->insecure = *(DWORD *)value != 0;
    if (option == WINHTTP_OPTION_DECOMPRESSION) o->unpack = *(DWORD *)value != 0;
    obj_put(o);                                /* (redirects and cookies are never handled here) */
    return TRUE;
}

/* add, or replace the one of the same name */
BOOL WinHttpAddRequestHeaders(HINTERNET h, const wchar_t *headers, DWORD len, DWORD flags)
{
    (void)len; (void)flags;
    hobj *o = obj_get(h, HT_REQUEST);
    if (!o) return FALSE;
    char *l = w_to_u8(headers);
    l[strcspn(l, "\r\n")] = 0;
    size_t n = strcspn(l, ":");
    int i = 0;
    while (i < o->nhdr && !(!strncasecmp(o->hdr[i], l, n) && o->hdr[i][n] == ':')) i++;
    if (i < o->nhdr) free(o->hdr[i]);
    else { o->hdr = xrealloc(o->hdr, sizeof *o->hdr * (size_t)(o->nhdr + 1)); o->nhdr++; }
    o->hdr[i] = l;
    obj_put(o);
    return TRUE;
}

/* http(s)://[user:password@]host[:port][/path][?query][#part] */
BOOL WinHttpCrackUrl(const wchar_t *url, DWORD len, DWORD flags, URL_COMPONENTS *uc)
{
    (void)len; (void)flags;
    wchar_t *u = (wchar_t *)url;
    if (!wcsncasecmp(u, L"https://", 8)) { uc->nScheme = INTERNET_SCHEME_HTTPS; uc->dwSchemeLength = 5; }
    else if (!wcsncasecmp(u, L"http://", 7)) { uc->nScheme = INTERNET_SCHEME_HTTP; uc->dwSchemeLength = 4; }
    else return err(ERROR_WINHTTP_INVALID_URL);
    uc->lpszScheme = u;
    wchar_t *h = u + uc->dwSchemeLength + 3, *end = h + wcscspn(h, L"/?#");
    for (wchar_t *p = h; p < end; p++) if (*p == L'@') h = p + 1;
    wchar_t *he = h;
    if (*h == L'[') { while (he < end && *he != L']') he++; if (he == end) return err(ERROR_WINHTTP_INVALID_URL); he++; }
    else while (he < end && *he != L':') he++;
    unsigned long port = uc->nScheme == INTERNET_SCHEME_HTTPS ? 443 : 80;
    if (he < end) {
        if (*he != L':') return err(ERROR_WINHTTP_INVALID_URL);
        if (he + 1 < end) {
            port = 0;
            for (wchar_t *p = he + 1; p < end; p++) {
                if (*p < L'0' || *p > L'9' || (port = port * 10 + (unsigned long)(*p - L'0')) > 65535)
                    return err(ERROR_WINHTTP_INVALID_URL);
            }
            if (!port) return err(ERROR_WINHTTP_INVALID_URL);
        }
    }
    for (wchar_t *p = h; p < he; p++) if (*p <= L' ' || *p == 0x7F) return err(ERROR_WINHTTP_INVALID_URL);
    uc->lpszHostName = h;
    uc->dwHostNameLength = (DWORD)(he - h);
    uc->nPort = (INTERNET_PORT)port;
    uc->lpszUrlPath = end;
    uc->dwUrlPathLength = (DWORD)wcscspn(end, L"?#");
    uc->lpszExtraInfo = end + uc->dwUrlPathLength;
    uc->dwExtraInfoLength = (DWORD)wcslen(uc->lpszExtraInfo);
    return TRUE;
}
