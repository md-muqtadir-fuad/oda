/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/*
 * Open Download Accelerator on Linux - threads, files, time, sockets and hashing behind
 * the Windows names the shared code uses (see windows.h here).
 */
#include "../oda.h"
#include <bcrypt.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <wctype.h>
#include "mbedtls/aes.h"
#include "mbedtls/sha1.h"
#include "mbedtls/sha256.h"

__thread DWORD oda_last_error;

static BOOL fail(int e) { oda_last_error = (DWORD)(e ? e : EIO); return FALSE; }

/* ------------------------------------------------------------------ */
/* time                                                                */
/* ------------------------------------------------------------------ */
double oda_mono(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

BOOL QueryPerformanceCounter(LARGE_INTEGER *c)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    c->QuadPart = (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
    return TRUE;
}

BOOL QueryPerformanceFrequency(LARGE_INTEGER *f) { f->QuadPart = 1000000000; return TRUE; }

void Sleep(DWORD ms)
{
    struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000 };
    while (nanosleep(&t, &t) != 0 && errno == EINTR) { }
}

/* FILETIME: 100 ns units since 1601 */
#define EPOCH_1601 11644473600LL

static void ft_put(FILETIME *ft, int64_t v)
{
    ft->dwLowDateTime = (DWORD)v;
    ft->dwHighDateTime = (DWORD)((uint64_t)v >> 32);
}

static int64_t ft_get(const FILETIME *ft)
{
    return (int64_t)(((uint64_t)ft->dwHighDateTime << 32) | ft->dwLowDateTime);
}

void GetSystemTimeAsFileTime(FILETIME *ft)
{
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    ft_put(ft, ((int64_t)t.tv_sec + EPOCH_1601) * 10000000 + t.tv_nsec / 100);
}

BOOL FileTimeToSystemTime(const FILETIME *ft, SYSTEMTIME *st)
{
    int64_t v = ft_get(ft);
    time_t s = (time_t)(v / 10000000 - EPOCH_1601);
    struct tm tm;
    if (!gmtime_r(&s, &tm)) return fail(EINVAL);
    st->wYear = (WORD)(tm.tm_year + 1900); st->wMonth = (WORD)(tm.tm_mon + 1); st->wDayOfWeek = (WORD)tm.tm_wday;
    st->wDay = (WORD)tm.tm_mday; st->wHour = (WORD)tm.tm_hour; st->wMinute = (WORD)tm.tm_min;
    st->wSecond = (WORD)tm.tm_sec; st->wMilliseconds = (WORD)(v / 10000 % 1000);
    return TRUE;
}

BOOL SystemTimeToFileTime(const SYSTEMTIME *st, FILETIME *ft)
{
    static const int days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int leap = (st->wYear % 4 == 0 && st->wYear % 100 != 0) || st->wYear % 400 == 0;
    if (st->wYear < 1601 || st->wMonth < 1 || st->wMonth > 12 || st->wDay < 1 ||
        st->wDay > days[st->wMonth - 1] + (leap && st->wMonth == 2) || st->wHour > 23 || st->wMinute > 59 || st->wSecond > 59)
        return fail(EINVAL);
    struct tm tm = { .tm_year = st->wYear - 1900, .tm_mon = st->wMonth - 1, .tm_mday = st->wDay,
                     .tm_hour = st->wHour, .tm_min = st->wMinute, .tm_sec = st->wSecond };
    ft_put(ft, ((int64_t)timegm(&tm) + EPOCH_1601) * 10000000 + (int64_t)st->wMilliseconds * 10000);
    return TRUE;
}

void GetSystemTime(SYSTEMTIME *st)
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    FileTimeToSystemTime(&ft, st);
}

/* ------------------------------------------------------------------ */
/* locks                                                               */
/* ------------------------------------------------------------------ */
void InitializeCriticalSection(CRITICAL_SECTION *c)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(c, &a);
    pthread_mutexattr_destroy(&a);
}

void InitializeConditionVariable(CONDITION_VARIABLE *c)
{
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_cond_init(c, &a);
    pthread_condattr_destroy(&a);
}

static struct timespec deadline(DWORD ms)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    t.tv_sec += ms / 1000;
    t.tv_nsec += (long)(ms % 1000) * 1000000;
    if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
    return t;
}

BOOL SleepConditionVariableCS(CONDITION_VARIABLE *c, CRITICAL_SECTION *cs, DWORD ms)
{
    struct timespec t = deadline(ms);
    int r = ms == INFINITE ? pthread_cond_wait(c, cs) : pthread_cond_timedwait(c, cs, &t);
    return r == 0 ? TRUE : fail(r);
}

BOOL InitOnceExecuteOnce(INIT_ONCE *o, BOOL (*fn)(PINIT_ONCE, PVOID, PVOID *), PVOID param, PVOID *ctx)
{
    pthread_mutex_lock(&o->m);
    if (!o->done) o->done = fn(o, param, ctx) != 0;
    int ok = o->done;
    pthread_mutex_unlock(&o->m);
    return ok;
}

/* ------------------------------------------------------------------ */
/* handles                                                             */
/* ------------------------------------------------------------------ */
enum { H_EVENT = 0x4556, H_THREAD, H_FILE };

typedef struct {
    int             kind;
    /* events and threads: set once the event is signalled / the thread has ended */
    pthread_mutex_t m;
    pthread_cond_t  c;
    int             set;
    int             refs;
    unsigned      (*fn)(void *);
    void           *arg;
    /* files */
    int             fd;
    char           *delete_path;    /* FILE_FLAG_DELETE_ON_CLOSE */
} object;

static object *obj_new(int kind)
{
    object *o = xcalloc(1, sizeof *o);
    o->kind = kind;
    o->refs = 1;
    o->fd = -1;
    pthread_mutex_init(&o->m, NULL);
    InitializeConditionVariable(&o->c);
    return o;
}

static void obj_unref(object *o)
{
    pthread_mutex_lock(&o->m);
    int left = --o->refs;
    pthread_mutex_unlock(&o->m);
    if (left) return;
    pthread_mutex_destroy(&o->m);
    pthread_cond_destroy(&o->c);
    free(o->delete_path);
    free(o);
}

static void obj_signal(object *o)
{
    pthread_mutex_lock(&o->m);
    o->set = 1;
    pthread_cond_broadcast(&o->c);
    pthread_mutex_unlock(&o->m);
}

HANDLE CreateEventW(void *sa, BOOL manual, BOOL set, const wchar_t *name)
{
    (void)sa; (void)manual; (void)name;
    object *o = obj_new(H_EVENT);
    o->set = set;
    return o;
}

BOOL SetEvent(HANDLE h) { obj_signal(h); return TRUE; }

/* musl gives a thread 128 KB of stack; the shared code was written for Windows' 1 MB */
static int start_thread(void *(*fn)(void *), void *arg)
{
    pthread_attr_t a;
    pthread_t t;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 1 << 20);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    int r = pthread_create(&t, &a, fn, arg);
    pthread_attr_destroy(&a);
    return r;
}

void oda_thread(void *(*fn)(void *), void *arg)
{
    if (start_thread(fn, arg) != 0) fn(arg);
}

static void *thread_main(void *arg)
{
    object *o = arg;
    o->fn(o->arg);
    obj_signal(o);
    obj_unref(o);
    return NULL;
}

uintptr_t _beginthreadex(void *sa, unsigned stack, unsigned (*fn)(void *), void *arg, unsigned flags, unsigned *id)
{
    (void)sa; (void)stack; (void)flags; (void)id;
    object *o = obj_new(H_THREAD);
    o->fn = fn;
    o->arg = arg;
    o->refs = 2;                                    /* the thread's own and the caller's */
    int r = start_thread(thread_main, o);
    if (r == 0) return (uintptr_t)o;
    o->refs = 1;
    obj_unref(o);
    fail(r);
    return 0;
}

DWORD WaitForMultipleObjects(DWORD n, const HANDLE *h, BOOL all, DWORD ms)
{
    (void)all;
    struct timespec t = deadline(ms);
    for (DWORD i = 0; i < n; i++) {
        object *o = h[i];
        int r = 0;
        pthread_mutex_lock(&o->m);
        while (!o->set && r != ETIMEDOUT)
            r = ms == INFINITE ? pthread_cond_wait(&o->c, &o->m) : pthread_cond_timedwait(&o->c, &o->m, &t);
        int set = o->set;
        pthread_mutex_unlock(&o->m);
        if (!set) return WAIT_TIMEOUT;
    }
    return WAIT_OBJECT_0;
}

DWORD WaitForSingleObject(HANDLE h, DWORD ms) { return WaitForMultipleObjects(1, &h, TRUE, ms); }

DWORD GetCurrentThreadId(void) { return (DWORD)syscall(SYS_gettid); }

BOOL CloseHandle(HANDLE h)
{
    object *o = h;
    if (!o || h == INVALID_HANDLE_VALUE) return fail(EBADF);
    if (o->kind == H_FILE) {
        if (o->delete_path) unlink(o->delete_path);
        if (o->fd > 2) close(o->fd);
    }
    obj_unref(o);
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* files                                                               */
/* ------------------------------------------------------------------ */
HANDLE CreateFileW(const wchar_t *path, DWORD access, DWORD share, void *sa, DWORD how, DWORD flags, HANDLE tmpl)
{
    (void)sa; (void)tmpl;
    char *p = w_to_u8(path);
    int writes = (access & GENERIC_WRITE) != 0;
    int fl = (writes ? access & GENERIC_READ ? O_RDWR : O_WRONLY : O_RDONLY) | O_CLOEXEC;
    if (how != OPEN_EXISTING) fl |= O_CREAT;
    int fd, e = 0;
    struct stat st, now;
again:
    do fd = open(p, fl, 0666); while (fd < 0 && errno == EINTR);
    if (fd < 0) e = errno;
    else if (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) e = EISDIR;
    /* (a file system without locks: nothing to be done, go on without) */
    else if (writes && !(share & FILE_SHARE_WRITE) && flock(fd, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK)
        e = ERROR_SHARING_VIOLATION;
    /* a lock file: its owner deleted it after we had opened it - that one protects nothing any more */
    else if (flags & FILE_FLAG_DELETE_ON_CLOSE && (stat(p, &now) != 0 || now.st_ino != st.st_ino || now.st_dev != st.st_dev)) {
        close(fd);
        goto again;
    }
    /* emptied only once it is ours */
    else if (how == CREATE_ALWAYS && ftruncate(fd, 0) != 0) e = errno;
    if (e) {
        if (fd >= 0) close(fd);
        free(p);
        fail(e);
        return INVALID_HANDLE_VALUE;
    }
    object *o = obj_new(H_FILE);
    o->fd = fd;
    if (flags & FILE_FLAG_DELETE_ON_CLOSE) o->delete_path = p;
    else free(p);
    return o;
}

static off_t ov_off(const OVERLAPPED *ov) { return (off_t)(((uint64_t)ov->OffsetHigh << 32) | ov->Offset); }

BOOL ReadFile(HANDLE h, void *buf, DWORD n, DWORD *got, OVERLAPPED *ov)
{
    object *o = h;
    ssize_t r;
    do r = ov ? pread(o->fd, buf, n, ov_off(ov)) : read(o->fd, buf, n); while (r < 0 && errno == EINTR);
    *got = r > 0 ? (DWORD)r : 0;
    return r >= 0 ? TRUE : fail(errno);
}

BOOL WriteFile(HANDLE h, const void *buf, DWORD n, DWORD *put, OVERLAPPED *ov)
{
    object *o = h;
    ssize_t r;
    do r = ov ? pwrite(o->fd, buf, n, ov_off(ov)) : write(o->fd, buf, n); while (r < 0 && errno == EINTR);
    *put = r > 0 ? (DWORD)r : 0;
    return r >= 0 ? TRUE : fail(errno);
}

BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER to, LARGE_INTEGER *now, DWORD from)
{
    (void)from;
    off_t r = lseek(((object *)h)->fd, (off_t)to.QuadPart, SEEK_SET);
    if (r < 0) return fail(errno);
    if (now) now->QuadPart = r;
    return TRUE;
}

BOOL SetEndOfFile(HANDLE h)
{
    int fd = ((object *)h)->fd;
    off_t pos = lseek(fd, 0, SEEK_CUR);
    return pos >= 0 && ftruncate(fd, pos) == 0 ? TRUE : fail(errno);
}

BOOL GetFileSizeEx(HANDLE h, LARGE_INTEGER *size)
{
    struct stat st;
    if (fstat(((object *)h)->fd, &st) != 0) return fail(errno);
    size->QuadPart = st.st_size;
    return TRUE;
}

BOOL FlushFileBuffers(HANDLE h) { return fdatasync(((object *)h)->fd) == 0 || errno == EINVAL ? TRUE : fail(errno); }

BOOL SetFileTime(HANDLE h, const FILETIME *created, const FILETIME *read, const FILETIME *written)
{
    (void)created; (void)read;
    int64_t v = ft_get(written);
    struct timespec t[2] = { { 0, UTIME_OMIT }, { (time_t)(v / 10000000 - EPOCH_1601), (long)(v % 10000000) * 100 } };
    return futimens(((object *)h)->fd, t) == 0 ? TRUE : fail(errno);
}

/* only asked to make files sparse: here every file may have holes */
BOOL DeviceIoControl(HANDLE h, DWORD code, void *in, DWORD inlen, void *out, DWORD outlen, DWORD *ret, void *ov)
{
    (void)h; (void)code; (void)in; (void)inlen; (void)out; (void)outlen; (void)ret; (void)ov;
    return TRUE;
}

/* ---- "folder/<star>.ext" ---- */
typedef struct { DIR *d; char *dir, *ends; } finder;

static int finder_next(finder *f, WIN32_FIND_DATAW *fd)
{
    for (struct dirent *e; (e = readdir(f->d)) != NULL;) {
        if (!str_iends(e->d_name, f->ends)) continue;
        wchar_t *w = u8_to_w(e->d_name);
        size_t n = wcslen(w);
        if (n < sizeof fd->cFileName / sizeof(wchar_t)) memcpy(fd->cFileName, w, (n + 1) * sizeof(wchar_t));
        free(w);
        if (n >= sizeof fd->cFileName / sizeof(wchar_t)) continue;
        char *p = path_join(f->dir, e->d_name);
        fd->dwFileAttributes = dir_exists(p) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        free(p);
        return 1;
    }
    return 0;
}

HANDLE FindFirstFileW(const wchar_t *pattern, WIN32_FIND_DATAW *fd)
{
    char *p = w_to_u8(pattern), *star = strrchr(p, '*');
    finder *f = xcalloc(1, sizeof *f);
    f->ends = xstrdup(star ? star + 1 : "");
    if (star) *star = 0;
    f->dir = xstrdup(*p ? p : ".");
    free(p);
    f->d = opendir(f->dir);
    if (!f->d) fail(errno);
    if (f->d && finder_next(f, fd)) return f;
    FindClose(f);
    return INVALID_HANDLE_VALUE;
}

BOOL FindNextFileW(HANDLE h, WIN32_FIND_DATAW *fd) { return finder_next(h, fd); }

BOOL FindClose(HANDLE h)
{
    finder *f = h;
    if (f->d) closedir(f->d);
    free(f->dir);
    free(f->ends);
    free(f);
    return TRUE;
}

/* absolute, without "." and ".." (by the text alone, like Windows) */
DWORD GetFullPathNameW(const wchar_t *path, DWORD n, wchar_t *out, wchar_t **name)
{
    (void)name;
    char *p = w_to_u8(path), cwd[PATH_MAX];
    sbuf b = { 0 };
    if (*p != '/' && getcwd(cwd, sizeof cwd)) sb_printf(&b, "%s/", strcmp(cwd, "/") ? cwd : "");
    sb_puts(&b, p);
    free(p);
    size_t w = 0;
    for (char *s = b.s; *s;) {
        while (*s == '/') s++;
        size_t l = strcspn(s, "/");
        if (l == 2 && s[0] == '.' && s[1] == '.') {
            while (w && b.s[w - 1] != '/') w--;
            if (w) w--;
        } else if (l && !(l == 1 && s[0] == '.')) {
            b.s[w++] = '/';
            memmove(b.s + w, s, l);                 /* never ahead of what is still to be read */
            w += l;
        }
        s += l;
    }
    if (!w) b.s[w++] = '/';
    b.s[w] = 0;
    wchar_t *r = u8_to_w(b.s);
    sb_free(&b);
    DWORD need = (DWORD)wcslen(r);
    if (out && n > need) wcscpy(out, r);
    else need++;
    free(r);
    return need;
}

DWORD GetTempPathW(DWORD n, wchar_t *out)
{
    const char *t = getenv("TMPDIR");
    char *p = xasprintf("%s/", t && *t == '/' ? t : "/tmp");
    for (size_t l = strlen(p); l > 1 && p[l - 2] == '/'; l--) p[l - 1] = 0;
    wchar_t *w = u8_to_w(p);
    DWORD l = (DWORD)wcslen(w);
    if (l < n) wcscpy(out, w);
    free(w);
    free(p);
    return l < n ? l : 0;
}

/* an empty file only this user can read; the caller knows it by its prefix and ".tmp" */
unsigned GetTempFileNameW(const wchar_t *dir, const wchar_t *prefix, unsigned unique, wchar_t *out)
{
    (void)unique;
    char *d = w_to_u8(dir), *x = w_to_u8(prefix), *p = xasprintf("%s%sXXXXXX.tmp", d, x);
    int fd = mkostemps(p, 4, O_CLOEXEC);
    if (fd >= 0) {
        close(fd);
        wchar_t *w = u8_to_w(p);
        if (wcslen(w) <= MAX_PATH) wcscpy(out, w);
        else { unlink(p); fd = -1; }
        free(w);
    } else fail(errno);
    free(d); free(x); free(p);
    return fd >= 0;
}

HANDLE GetStdHandle(DWORD which)
{
    static object in = { .kind = H_FILE, .refs = 1 << 20, .fd = 0 }, out = { .kind = H_FILE, .refs = 1 << 20, .fd = 1 };
    return which == STD_INPUT_HANDLE ? &in : &out;
}

DWORD GetEnvironmentVariableA(const char *name, char *buf, DWORD n)
{
    const char *v = getenv(name);
    if (!v) return 0;
    size_t l = strlen(v);
    if (l >= n) return (DWORD)l + 1;
    memcpy(buf, v, l + 1);
    return (DWORD)l;
}

char *_strlwr(char *s)
{
    for (char *p = s; *p; p++) *p = (char)tolower((unsigned char)*p);
    return s;
}

DWORD CharLowerBuffW(wchar_t *s, DWORD n)
{
    for (DWORD i = 0; i < n; i++) s[i] = (wchar_t)towlower((wint_t)s[i]);
    return n;
}

/* ------------------------------------------------------------------ */
/* sockets                                                             */
/* ------------------------------------------------------------------ */
int oda_socket(int family, int type, int proto) { return (socket)(family, type | SOCK_CLOEXEC, proto); }

int oda_connect(SOCKET s, const struct sockaddr *sa, socklen_t len)
{
    int r = (connect)(s, sa, len);
    if (r != 0 && (errno == EINPROGRESS || errno == EINTR)) errno = WSAEWOULDBLOCK;
    return r;
}

/* interrupted by a signal (Ctrl+C): as if the time was up, the callers look at the pause flag then */
int oda_select(fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
    int n = (select)(FD_SETSIZE, r, w, e, tv);
    if (n >= 0 || errno != EINTR) return n;
    if (r) FD_ZERO(r);
    if (w) FD_ZERO(w);
    if (e) FD_ZERO(e);
    return 0;
}

int ioctlsocket(SOCKET s, long cmd, u_long *on)
{
    (void)cmd;
    int fl = fcntl(s, F_GETFL);
    return fcntl(s, F_SETFL, *on ? fl | O_NONBLOCK : fl & ~O_NONBLOCK);
}

int closesocket(SOCKET s) { return close(s); }

/* one part of a name in the form the name servers know: "münchen" -> "xn--mnchen-3ya" (RFC 3492) */
static void put_label(sbuf *b, const wchar_t *s, size_t n)
{
    size_t basic = 0, done;
    for (size_t i = 0; i < n; i++) basic += s[i] < 0x80;
    if (basic < n) sb_puts(b, "xn--");
    for (size_t i = 0; i < n; i++) if (s[i] < 0x80) sb_putc(b, (char)s[i]);
    if (basic == n) return;
    if (basic) sb_putc(b, '-');
    unsigned at = 128, delta = 0, bias = 72;
    for (done = basic; done < n; delta++, at++) {
        unsigned next = 0x110000;
        for (size_t i = 0; i < n; i++) if ((unsigned)s[i] >= at && (unsigned)s[i] < next) next = (unsigned)s[i];
        delta += (next - at) * (unsigned)(done + 1);
        at = next;
        for (size_t i = 0; i < n; i++) {
            if ((unsigned)s[i] < at) delta++;
            if ((unsigned)s[i] != at) continue;
            unsigned q = delta;
            for (unsigned k = 36;; k += 36) {
                unsigned t = k <= bias ? 1 : k >= bias + 26 ? 26 : k - bias;
                unsigned d = q < t ? q : t + (q - t) % (36 - t);
                sb_putc(b, (char)(d < 26 ? 'a' + d : '0' + d - 26));
                if (q < t) break;
                q = (q - t) / (36 - t);
            }
            delta = done == basic ? delta / 700 : delta / 2;
            delta += delta / (unsigned)(done + 1);
            for (bias = 0; delta > 455; bias += 36) delta /= 35;
            bias += 36 * delta / (delta + 38);
            delta = 0;
            done++;
        }
    }
}

char *oda_ascii_host(const wchar_t *host)
{
    sbuf b = { 0 };
    size_t n = wcslen(host);
    if (n > 253) return w_to_u8(host);                /* longer than any name can be */
    wchar_t *low = xmalloc((n + 1) * sizeof *low);
    wcscpy(low, host);
    for (wchar_t *p = low; *p; p++) if (*p >= 0x80) *p = (wchar_t)towlower((wint_t)*p);
    for (const wchar_t *p = low;; p++) {
        size_t l = wcscspn(p, L".\x3002");            /* (the full stop of Chinese and Japanese) */
        put_label(&b, p, l);
        p += l;
        if (!*p) break;
        sb_putc(&b, '.');
    }
    free(low);
    return b.s ? sb_steal(&b) : xstrdup("");
}

int GetAddrInfoW(const wchar_t *host, const wchar_t *port, const ADDRINFOW *hints, ADDRINFOW **res)
{
    char *h = host ? oda_ascii_host(host) : NULL, *p = port ? w_to_u8(port) : NULL;
    int r = getaddrinfo(h, p, hints, res);
    free(h);
    free(p);
    return r ? WSAHOST_NOT_FOUND : 0;
}

/* ------------------------------------------------------------------ */
/* hashing, AES, random numbers                                        */
/* ------------------------------------------------------------------ */
int oda_random(void *buf, size_t n)
{
    unsigned char *p = buf;
    while (n) {
        ssize_t r = getrandom(p, n, 0);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) {                                  /* a kernel older than 3.17 */
            int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
            r = fd >= 0 ? read(fd, p, n) : -1;
            if (fd >= 0) close(fd);
            if (r <= 0) return -1;
        }
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

struct oda_hash { int sha256; union { mbedtls_sha1_context s1; mbedtls_sha256_context s2; } u; };
struct oda_key  { mbedtls_aes_context aes; };

NTSTATUS BCryptOpenAlgorithmProvider(BCRYPT_ALG_HANDLE *alg, const char *name, const char *impl, ULONG flags)
{
    (void)impl; (void)flags;
    *alg = name;
    return 0;
}

NTSTATUS BCryptCreateHash(BCRYPT_ALG_HANDLE alg, BCRYPT_HASH_HANDLE *h, void *o, ULONG ol, void *s, ULONG sl, ULONG f)
{
    (void)o; (void)ol; (void)s; (void)sl; (void)f;
    struct oda_hash *x = xcalloc(1, sizeof *x);
    x->sha256 = !strcmp(alg, BCRYPT_SHA256_ALGORITHM);
    if (x->sha256) { mbedtls_sha256_init(&x->u.s2); mbedtls_sha256_starts(&x->u.s2, 0); }
    else { mbedtls_sha1_init(&x->u.s1); mbedtls_sha1_starts(&x->u.s1); }
    *h = x;
    return 0;
}

NTSTATUS BCryptHashData(BCRYPT_HASH_HANDLE h, const unsigned char *p, ULONG n, ULONG f)
{
    (void)f;
    return (h->sha256 ? mbedtls_sha256_update(&h->u.s2, p, n) : mbedtls_sha1_update(&h->u.s1, p, n)) ? -1 : 0;
}

NTSTATUS BCryptFinishHash(BCRYPT_HASH_HANDLE h, unsigned char *out, ULONG n, ULONG f)
{
    (void)f;
    if (n != (h->sha256 ? 32u : 20u)) return -1;
    return (h->sha256 ? mbedtls_sha256_finish(&h->u.s2, out) : mbedtls_sha1_finish(&h->u.s1, out)) ? -1 : 0;
}

NTSTATUS BCryptDestroyHash(BCRYPT_HASH_HANDLE h)
{
    if (h->sha256) mbedtls_sha256_free(&h->u.s2);
    else mbedtls_sha1_free(&h->u.s1);
    free(h);
    return 0;
}

/* AES-128-CBC decryption is all that is asked for (HLS) */
NTSTATUS BCryptGenerateSymmetricKey(BCRYPT_ALG_HANDLE alg, BCRYPT_KEY_HANDLE *k, void *o, ULONG ol,
                                    const unsigned char *key, ULONG n, ULONG f)
{
    (void)alg; (void)o; (void)ol; (void)f;
    struct oda_key *x = xcalloc(1, sizeof *x);
    mbedtls_aes_init(&x->aes);
    if (mbedtls_aes_setkey_dec(&x->aes, key, n * 8) != 0) { free(x); return -1; }
    *k = x;
    return 0;
}

NTSTATUS BCryptDecrypt(BCRYPT_KEY_HANDLE k, const unsigned char *in, ULONG n, void *pad, unsigned char *iv, ULONG ivn,
                       unsigned char *out, ULONG cap, ULONG *res, ULONG f)
{
    (void)pad; (void)f;
    if (ivn != 16 || cap < n || mbedtls_aes_crypt_cbc(&k->aes, MBEDTLS_AES_DECRYPT, n, iv, in, out) != 0) return -1;
    *res = n;
    return 0;
}

NTSTATUS BCryptDestroyKey(BCRYPT_KEY_HANDLE k)
{
    mbedtls_aes_free(&k->aes);
    free(k);
    return 0;
}

NTSTATUS BCryptGenRandom(BCRYPT_ALG_HANDLE alg, unsigned char *out, ULONG n, ULONG f)
{
    (void)alg; (void)f;
    return oda_random(out, n);
}
