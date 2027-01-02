/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/*
 * Open Download Accelerator on Linux - the counterparts of the #ifdef _WIN32 parts of
 * util.c: text conversion, files and folders, helper programs, the terminal.
 */
#include "../oda.h"
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <sys/xattr.h>

static int ok_or_error(int good)
{
    if (!good) SetLastError((DWORD)errno);
    return good ? 0 : -1;
}

/* ------------------------------------------------------------------ */
/* text                                                                */
/* ------------------------------------------------------------------ */
/* File names here are bytes, not always valid UTF-8. A byte that is not part of a character
   becomes U+DC80..U+DCFF (never a character of its own) and w_to_u8 turns it back. */
wchar_t *u8_to_w(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    wchar_t *w = xmalloc((strlen(s) + 1) * sizeof(wchar_t)), *o = w;
    while (*p) {
        int n = *p < 0x80 ? 1 : *p < 0xC2 ? 0 : *p < 0xE0 ? 2 : *p < 0xF0 ? 3 : *p < 0xF5 ? 4 : 0;
        for (int i = 1; i < n; i++) if ((p[i] & 0xC0) != 0x80) n = 0;
        if (n && !utf8_valid(p, (size_t)n)) n = 0;
        if (!n) { *o++ = (wchar_t)(0xDC00 + *p++); continue; }
        unsigned c = n == 1 ? *p : *p & (0x7Fu >> n);
        for (int i = 1; i < n; i++) c = c << 6 | (p[i] & 0x3F);
        *o++ = (wchar_t)c;
        p += n;
    }
    *o = 0;
    return w;
}

char *w_to_u8(const wchar_t *w)
{
    char *s = xmalloc(wcslen(w) * 4 + 1), *o = s;
    for (; *w; w++) {
        unsigned c = (unsigned)*w;
        if (c < 0x80) *o++ = (char)c;
        else if (c >= 0xDC80 && c <= 0xDCFF) *o++ = (char)(c - 0xDC00);
        else if (c < 0x800) { *o++ = (char)(0xC0 | c >> 6); *o++ = (char)(0x80 | (c & 0x3F)); }
        else {
            if (c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) c = 0xFFFD;
            if (c < 0x10000) *o++ = (char)(0xE0 | c >> 12);
            else { *o++ = (char)(0xF0 | c >> 18); *o++ = (char)(0x80 | (c >> 12 & 0x3F)); }
            *o++ = (char)(0x80 | (c >> 6 & 0x3F));
            *o++ = (char)(0x80 | (c & 0x3F));
        }
    }
    *o = 0;
    return s;
}

wchar_t *wpath(const char *p) { return u8_to_w(p); }

const char *win_errstr(DWORD code, char *buf, size_t len)
{
    static const struct { DWORD code; const char *text; } known[] = {
        { ERROR_WINHTTP_TIMEOUT, "The operation timed out" },
        { ERROR_WINHTTP_INVALID_URL, "The address is not valid" },
        { ERROR_WINHTTP_NAME_NOT_RESOLVED, "The server name or address could not be resolved" },
        { ERROR_WINHTTP_OPERATION_CANCELLED, "The operation has been canceled" },
        { ERROR_WINHTTP_CANNOT_CONNECT, "A connection with the server could not be established" },
        { ERROR_WINHTTP_CONNECTION_ERROR, "The connection with the server was terminated abnormally" },
        { ERROR_WINHTTP_SECURE_CERT_DATE_INVALID, "The certificate of this server has expired or is not valid yet - is this computer's date right?" },
        { ERROR_WINHTTP_SECURE_CERT_CN_INVALID, "The certificate of this server is for another name" },
        { ERROR_WINHTTP_SECURE_INVALID_CA, "The certificate of this server is not from an authority this computer trusts" },
        { ERROR_WINHTTP_HEADER_NOT_FOUND, "The requested header was not found" },
        { ERROR_WINHTTP_INVALID_SERVER_RESPONSE, "The server returned an invalid or unrecognized response" },
        { ERROR_WINHTTP_SECURE_FAILURE, "A security error occurred (no encrypted connection possible)" },
        { ODA_ERROR_PROXY, "The proxy refused the connection, or is not an http proxy" },
        { ODA_ERROR_NO_CERTIFICATES, "No list of trusted certificates on this system - install the package \"ca-certificates\", "
                                     "or put a cacert.pem next to oda" },
        { WSAHOST_NOT_FOUND, "No such host is known" },
        { ERROR_HANDLE_EOF, "Reached the end of the file" },
        { ERROR_SHARING_VIOLATION, "Another program is using this file" },
    };
    for (size_t i = 0; i < sizeof known / sizeof *known; i++)
        if (known[i].code == code) { snprintf(buf, len, "%s (%u)", known[i].text, code); return buf; }
    if (code && code < 1000) snprintf(buf, len, "%s (%u)", strerror((int)code), code);
    else snprintf(buf, len, "system error %u", code);
    return buf;
}

/* ------------------------------------------------------------------ */
/* files                                                               */
/* ------------------------------------------------------------------ */
int file_exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
int dir_exists(const char *p)  { struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }

int64_t file_disk_size(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && !S_ISDIR(st.st_mode) ? (int64_t)st.st_blocks * 512 : -1;
}

int64_t file_size(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && !S_ISDIR(st.st_mode) ? (int64_t)st.st_size : -1;
}

int file_scan(const char *path, const char *url, char *err, size_t errlen)
{
    (void)path; (void)url; (void)errlen;
    err[0] = 0;
    return 0;                                   /* no common interface to an antivirus here */
}

/* A note is an extended attribute "user.<what>", the file's contents and dates stay
   untouched. (Not every file system has them.) */
void file_note_write(const char *p, const char *what, const char *text)
{
    char *name = xasprintf("user.%s", what);
    setxattr(p, name, text, strlen(text), 0);
    free(name);
}

char *file_note_read(const char *p, const char *what)
{
    char buf[2048], *name = xasprintf("user.%s", what);
    ssize_t n = getxattr(p, name, buf, sizeof buf - 1);
    free(name);
    return n < 0 ? NULL : xstrndup(buf, (size_t)n);
}

int file_delete(const char *p) { return ok_or_error(unlink(p) == 0); }
int file_rename(const char *from, const char *to) { return ok_or_error(rename(from, to) == 0); }

/* rename() would replace the file: a second name first, which fails when there is one */
int file_rename_new(const char *from, const char *to)
{
    struct stat st;
    if (link(from, to) == 0) return file_delete(from);
    int e = errno;
    if (e == EEXIST || lstat(to, &st) == 0) { SetLastError(EEXIST); return 1; }
    if (e == ENOENT || e == ENAMETOOLONG) { SetLastError((DWORD)e); return -1; }
    return file_rename(from, to);              /* a drive without hard links, a folder */
}
int dir_remove(const char *p) { return ok_or_error(rmdir(p) == 0); }

int dir_create(const char *p)
{
    if (!p || !*p || dir_exists(p)) return 0;
    char *d = xstrdup(p);
    int why = 0;
    for (char *s = d + 1; ; s++) {
        char c = *s;
        if (c != '/' && c) continue;
        *s = 0;
        if (mkdir(d, 0777) != 0 && errno != EEXIST) {
            why = errno;
            if (!dir_exists(d)) break;
        }
        *s = c;
        if (!c) break;
    }
    free(d);
    if (dir_exists(p)) return 0;
    SetLastError((DWORD)why);
    return -1;
}

FILE *fopen_u8(const char *p, const char *mode)
{
    char m[8];
    snprintf(m, sizeof m, "%se", mode);          /* not for the programs we start */
    FILE *f = fopen(p, m);
    ok_or_error(f != NULL);
    return f;
}

char *disk_of(const char *path)
{
    char *dir = path_dirname(path);
    struct stat st;
    int ok = stat(dir, &st) == 0;
    free(dir);
    return ok ? xasprintf("%llx", (unsigned long long)st.st_dev) : xstrdup("");
}

int64_t disk_free(const char *path)
{
    char *dir = path_dirname(path);
    struct statvfs v;
    int r = statvfs(dir, &v);
    free(dir);
    return r == 0 ? (int64_t)v.f_bavail * (int64_t)v.f_frsize : -1;
}

/* ------------------------------------------------------------------ */
/* places                                                              */
/* ------------------------------------------------------------------ */
char *exe_path(void)
{
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf);
    if (n <= 0 || n >= (ssize_t)sizeof buf) return NULL;
    char *s = xstrndup(buf, (size_t)n);
    if (str_iends(s, " (deleted)") && !file_exists(s)) s[strlen(s) - 10] = 0;     /* replaced while running */
    return s;
}

char *exe_dir(void)
{
    char *p = exe_path(), *d = p ? path_dirname(p) : xstrdup(".");
    free(p);
    return d;
}

static char *home_dir(void)
{
    const char *h = getenv("HOME");
    if (h && *h == '/') return xstrdup(h);
    struct passwd *pw = getpwuid(getuid());
    return pw && pw->pw_dir && *pw->pw_dir == '/' ? xstrdup(pw->pw_dir) : NULL;
}

char *config_home(void)
{
    const char *x = getenv("XDG_CONFIG_HOME");
    if (x && *x == '/') return xstrdup(x);
    char *h = home_dir(), *c = h ? path_join(h, ".config") : NULL;
    free(h);
    return c;
}

char *oda_data_dir(void)
{
    const char *v = getenv("ODA_DATA");
    if (v && *v) return xstrdup(v);
    char *c = config_home(), *e = c ? NULL : exe_dir();
    char *d = c ? path_join(c, "open-download-accelerator") : path_join(e, "ODA-data");
    free(c);
    free(e);
    return d;
}

/* $XDG_DOWNLOAD_DIR, what the desktop has written down ("~/Téléchargements"), or ~/Downloads */
char *downloads_dir(void)
{
    const char *x = getenv("XDG_DOWNLOAD_DIR");
    if (x && *x == '/') return xstrdup(x);
    char *h = home_dir(), *c = config_home(), *r = NULL;
    if (!h) { free(c); return xstrdup("."); }
    char *list = path_join(c, "user-dirs.dirs"), *txt = read_file(list, NULL);
    char *l = txt ? strstr(txt, "\nXDG_DOWNLOAD_DIR=\"") : NULL;
    if (l) {
        l += 19;
        l[strcspn(l, "\"\n")] = 0;
        if (*l == '/') r = xstrdup(l);
        else if (!strncmp(l, "$HOME/", 6) && l[6]) r = path_join(h, l + 6);
    }
    if (!r) r = path_join(h, "Downloads");
    free(h); free(c); free(list); free(txt);
    return r;
}

/* ------------------------------------------------------------------ */
/* helper programs (yt-dlp, ffmpeg, deno)                              */
/* ------------------------------------------------------------------ */
static char *program_in(const char *dir, const char *name, size_t n)
{
    char *p = xasprintf("%s%s%.*s", dir, dir[strlen(dir) - 1] == '/' ? "" : "/", (int)n, name);
    struct stat st;
    if (stat(p, &st) == 0 && S_ISREG(st.st_mode) && access(p, X_OK) == 0) return p;
    free(p);
    return NULL;
}

/* next to oda where that is allowed (a folder of one's own, a USB stick), else in the data folder */
char *tools_dir(void)
{
    char *d = exe_dir();
    if (access(d, W_OK) == 0) return d;
    free(d);
    d = oda_data_dir();
    dir_create(d);
    return d;
}

/* Like on Windows: only from our own folders and the absolute folders of PATH, never from
   the current folder, which is often the download folder. `name` may end in ".exe". */
char *find_tool(const char *name)
{
    size_t n = strlen(name) - (str_iends(name, ".exe") ? 4 : 0);
    char *d = exe_dir(), *r = program_in(d, name, n);
    free(d);
    if (!r) { d = oda_data_dir(); r = program_in(d, name, n); free(d); }
    const char *path = getenv("PATH");
    char *list = xstrdup(path && *path ? path : "/usr/local/bin:/usr/bin:/bin"), *save = NULL;
    for (char *p = strtok_r(list, ":", &save); p && !r; p = strtok_r(NULL, ":", &save))
        if (*p == '/') r = program_in(p, name, n);
    free(list);
    return r;
}

/* yt-dlp is published ready to run for these; the last one needs Python */
const char *ytdlp_asset(void)
{
#if defined __x86_64__
    return file_exists("/lib/ld-musl-x86_64.so.1") ? "yt-dlp_musllinux" : "yt-dlp_linux";
#elif defined __aarch64__
    return file_exists("/lib/ld-musl-aarch64.so.1") ? "yt-dlp_musllinux_aarch64" : "yt-dlp_linux_aarch64";
#else
    return "yt-dlp";
#endif
}

int make_executable(const char *p)
{
    struct stat st;
    if (stat(p, &st) != 0) return ok_or_error(0);
    return ok_or_error(chmod(p, (st.st_mode & 0777) | 0100 | (st.st_mode & 0044) >> 2) == 0);
}

/* ------------------------------------------------------------------ */
/* processes                                                           */
/* ------------------------------------------------------------------ */
/* what cmd_append_arg wrote, back into single arguments (one block; free() it) */
static char **split_args(const char *s)
{
    size_t len = strlen(s), n = 0;
    char **v = xmalloc((len / 2 + 2) * sizeof *v + len + 1), *o = (char *)(v + len / 2 + 2);
    for (;;) {
        while (*s == ' ' || *s == '\t') s++;
        if (!*s) break;
        v[n++] = o;
        int quoted = 0;
        for (; *s && (quoted || (*s != ' ' && *s != '\t')); s++) {
            size_t bs = strspn(s, "\\");
            s += bs;
            if (*s == '"') {
                for (size_t i = 0; i < bs / 2; i++) *o++ = '\\';
                if (bs & 1) *o++ = '"';
                else if (quoted && s[1] == '"') { *o++ = '"'; s++; }
                else quoted = !quoted;
            } else {
                for (size_t i = 0; i < bs; i++) *o++ = '\\';
                if (!*s || (!quoted && (*s == ' ' || *s == '\t'))) break;
                *o++ = *s;
            }
        }
        *o++ = 0;
    }
    v[n] = NULL;
    return v;
}

/* In the new process, until it becomes the other program: only calls that are safe after a
   fork of a program with threads. `report` tells the parent why it did not work out. */
static _Noreturn void become(char *const *argv, int in, int out, int report)
{
    static const int sigs[] = { SIGPIPE, SIGINT, SIGTERM, SIGHUP, SIGCHLD };
    for (size_t i = 0; i < sizeof sigs / sizeof *sigs; i++) signal(sigs[i], SIG_DFL);
    if (dup2(in, 0) == 0 && dup2(out, 1) == 1 && dup2(out, 2) == 2) execv(argv[0], argv);
    int e = errno;
    while (write(report, &e, sizeof e) < 0 && errno == EINTR) { }
    _exit(127);
}

/* 0, or the error of the new process (the pipe closes by itself when it starts) */
static int started(int fd)
{
    int e = 0;
    ssize_t r;
    do r = read(fd, &e, sizeof e); while (r < 0 && errno == EINTR);
    return r == (ssize_t)sizeof e ? e : 0;
}

static void close2(int *p) { if (p[0] >= 0) close(p[0]); if (p[1] >= 0) close(p[1]); }

/* Run a program, collect its stdout+stderr, and stop it if the task is paused - with
   everything it started: they are a process group of their own. Should we be killed, it
   ends too. Output beyond 16 MB is read but not kept. Returns the exit code, or
   RUN_FAILED if it could not start or was stopped. */
int run_process(const char *cmdline, char **captured, const ul_task *t)
{
    const size_t keep_max = (size_t)16 << 20;
    int out[2] = { -1, -1 }, rep[2] = { -1, -1 }, nul = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (captured) *captured = NULL;
    if (nul < 0 || pipe2(out, O_CLOEXEC) != 0 || pipe2(rep, O_CLOEXEC) != 0) {
        ok_or_error(0);
        if (nul >= 0) close(nul);
        close2(out);
        close2(rep);
        return RUN_FAILED;
    }
    char **argv = split_args(cmdline);
    pid_t me = getpid(), pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != me) _exit(127);              /* died in between */
        become(argv, nul, out[1], rep[1]);
    }
    int e = pid < 0 ? errno : 0;
    close(nul);
    close(out[1]);
    close(rep[1]);
    if (pid > 0) {
        setpgid(pid, pid);                            /* whoever is first */
        e = started(rep[0]);
        if (e) waitpid(pid, NULL, 0);
    }
    close(rep[0]);
    free(argv);
    if (e) { close(out[0]); SetLastError((DWORD)e); return RUN_FAILED; }

    fcntl(out[0], F_SETFL, O_NONBLOCK);
    sbuf b = { 0 };
    char buf[8192];
    int killed = 0, ended = 0, eof = 0;
    for (;;) {
        ssize_t n = eof ? 0 : read(out[0], buf, sizeof buf);
        if (n > 0) {
            if (b.len < keep_max) sb_putn(&b, buf, (size_t)n);
        } else {
            if (n == 0) eof = 1;
            if (ended) break;                         /* what it wrote before its end is read now */
            struct pollfd p = { out[0], POLLIN, 0 };
            if (eof) Sleep(20);
            else poll(&p, 1, 50);
            siginfo_t si = { 0 };
            ended = waitid(P_PID, (id_t)pid, &si, WEXITED | WNOHANG | WNOWAIT) == 0 && si.si_pid == pid;
        }
        if (!killed && task_aborted(t)) { kill(-pid, SIGKILL); killed = 1; }
    }
    close(out[0]);
    kill(-pid, SIGKILL);                              /* anything it left behind */
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) { }
    if (captured) *captured = sb_steal(&b);
    else sb_free(&b);
    return killed ? RUN_FAILED : WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

int spawn_detached(const char *const *argv, const char *log)
{
    int rep[2] = { -1, -1 }, nul = open("/dev/null", O_RDWR | O_CLOEXEC), out = nul, ok = 0;
    if (log) out = open(log, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (out < 0) out = nul;
    if (nul >= 0 && pipe2(rep, O_CLOEXEC) == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            setsid();
            pid = fork();
            if (pid < 0) { int e = errno; (void)!write(rep[1], &e, sizeof e); }
            if (pid != 0) _exit(0);
            become((char *const *)argv, nul, out, rep[1]);
        }
        close(rep[1]);
        rep[1] = -1;
        if (pid > 0) {
            int st = 0;
            while (waitpid(pid, &st, 0) < 0 && errno == EINTR) { }
            ok = started(rep[0]) == 0;
        }
    }
    close2(rep);
    if (out != nul) close(out);
    if (nul >= 0) close(nul);
    return ok;
}

/* ------------------------------------------------------------------ */
/* terminal                                                            */
/* ------------------------------------------------------------------ */
void con_init(void)
{
    const char *term = getenv("TERM");
    g_tty = isatty(1);
    g_vt = g_tty && term && *term && strcmp(term, "dumb") != 0;
}

int con_width(void)
{
    struct winsize w;
    return ioctl(1, TIOCGWINSZ, &w) == 0 && w.ws_col >= 40 ? w.ws_col : 80;
}

char *con_read_line(void)
{
    char buf[8192];
    return fgets(buf, sizeof buf, stdin) ? xstrdup(buf) : NULL;
}
