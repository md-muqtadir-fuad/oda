/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/*
 * Open Download Accelerator - browser integration.
 *
 * The browser extension talks to "oda.exe" through Chrome/Edge native
 * messaging: the browser starts us with "chrome-extension://<id>/" as the
 * first argument and exchanges length-prefixed JSON on stdin/stdout.
 * A download request becomes a job file that is handed to the running
 * Open Download Accelerator window (WM_COPYDATA), or to a newly started one.
 *
 * Only the Open Download Accelerator extension (fixed ID below) may talk to this host: the
 * browser enforces "allowed_origins" from the manifest we register.
 */
#include "oda.h"
#include <process.h>
#ifdef _WIN32
#include <ole2.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shlobj.h>
#include <servprov.h>
#endif

#define UL_EXT_ID "ednpijjpophhlcbidanppgjliblinjga"
#define MAX_MSG   (4u << 20)

#ifdef _WIN32
static const wchar_t *BROWSER_KEYS[] = {
    L"Software\\Google\\Chrome\\NativeMessagingHosts\\",
    L"Software\\Microsoft\\Edge\\NativeMessagingHosts\\",
    L"Software\\Chromium\\NativeMessagingHosts\\",
    L"Software\\BraveSoftware\\Brave-Browser\\NativeMessagingHosts\\",
};
#else
/* in ~/.config: a browser is there when its folder is */
static const char *BROWSER_DIRS[][2] = {       /* folder of the settings, name */
    { "google-chrome", "Chrome" }, { "microsoft-edge", "Edge" }, { "chromium", "Chromium" },
    { "BraveSoftware/Brave-Browser", "Brave" }, { "vivaldi", "Vivaldi" },
};
#endif

/* ------------------------------------------------------------------ */
static int read_exact(HANDLE h, void *buf, DWORD n)
{
    char *p = buf;
    while (n) {
        DWORD got = 0;
        if (!ReadFile(h, p, n, &got, NULL) || got == 0) return 0;
        p += got;
        n -= got;
    }
    return 1;
}

/* all n bytes, or 0: a pipe may take a message in several pieces */
static int write_all(HANDLE h, const void *buf, DWORD n)
{
    const char *p = buf;
    while (n) {
        DWORD w = 0;
        if (!WriteFile(h, p, n, &w, NULL) || w == 0) return 0;
        p += w;
        n -= w;
    }
    return 1;
}

static int write_msg(HANDLE h, const char *json)
{
    uint32_t len = (uint32_t)strlen(json);
    return write_all(h, &len, 4) && write_all(h, json, len);
}

#ifdef _WIN32
static char *exe_path(void)
{
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(NULL, buf, MAX_PATH * 4);
    if (!n || n >= MAX_PATH * 4) return NULL;
    return w_to_u8(buf);
}

#endif

/* Browser cookies -> Netscape cookies.txt in %TEMP% (deleted after the job). */
static char *write_cookie_file(const char *msg)
{
    const char *arr = json_find(msg, "cookies");
    if (!arr || *arr != '[') return NULL;
    wchar_t tdir[MAX_PATH + 1], tfile[MAX_PATH + 1];
    if (!GetTempPathW(MAX_PATH + 1, tdir) || !GetTempFileNameW(tdir, L"ulc", 0, tfile)) return NULL;
    char *path = w_to_u8(tfile);
    FILE *f = fopen_u8(path, "wb");
    if (!f) { file_delete(path); free(path); return NULL; }   /* GetTempFileName created it */
    fputs("# Netscape HTTP Cookie File\n", f);
    int count = 0;
    const char *p = arr + 1;
    for (;;) {
        p = json_skip_ws(p);
        if (*p != '{') break;
        const char *obj = p;
        char *domain = json_str(json_find(obj, "domain"));
        char *cpath = json_str(json_find(obj, "path"));
        char *name = json_str(json_find(obj, "name"));
        char *value = json_str(json_find(obj, "value"));
        char *host_only = json_str(json_find(obj, "hostOnly"));
        char *secure = json_str(json_find(obj, "secure"));
        char *exp = json_str(json_find(obj, "expirationDate"));
        /* a domain must name a host: not "." / "..", and never start with
           '#' (that line would be a comment, or "#HttpOnly_" something) */
        const char *bare = domain ? domain + strspn(domain, ".") : "";
        int bad = !domain || !*bare || *domain == '#' || !name || !value ||
                  strpbrk(domain, "\t\r\n ") || strpbrk(name, "\t\r\n") || strpbrk(value, "\t\r\n") ||
                  (cpath && strpbrk(cpath, "\t\r\n"));
        if (!bad && count < 2000) {
            int ho = host_only && !strcmp(host_only, "true");
            const char *d = domain;
            if (ho && *d == '.') d++;
            /* expiry in seconds; NaN / negative / absurd values must not
               reach the (undefined) double -> integer conversion */
            double ev = exp ? strtod(exp, NULL) : 0.0;
            long long expires = (ev > 0 && ev < 253402300800.0) ? (long long)ev : (ev >= 253402300800.0 ? 253402300799LL : 0LL);
            fprintf(f, "%s%s\t%s\t%s\t%s\t%lld\t%s\t%s\n", (!ho && *d != '.') ? "." : "", d,
                    ho ? "FALSE" : "TRUE", cpath && *cpath ? cpath : "/",
                    secure && !strcmp(secure, "true") ? "TRUE" : "FALSE",
                    expires, name, value);
            count++;
        }
        free(domain); free(cpath); free(name); free(value); free(host_only); free(secure); free(exp);
        p = json_skip(obj);
        if (!p) break;
        p = json_skip_ws(p);
        if (*p != ',') break;
        p++;
    }
    int wok = !ferror(f);
    if (fclose(f) != 0) wok = 0;
    if (!count || !wok) { file_delete(path); free(path); return NULL; }
    return path;
}

#ifdef _WIN32
/* GUIDs not every MinGW import library carries */
static const GUID UL_CLSID_ShellWindows = { 0x9BA05972, 0xF6A8, 0x11CF, { 0xA4, 0x42, 0x00, 0xA0, 0xC9, 0x0A, 0x8F, 0x39 } };
static const GUID UL_IID_IShellWindows  = { 0x85CB6900, 0x4D95, 0x11CF, { 0x96, 0x0C, 0x00, 0x80, 0xC7, 0xF4, 0xEE, 0x85 } };
static const GUID UL_SID_STopLevelBrowser = { 0x4C96BE40, 0x915C, 0x11CF, { 0x99, 0xD3, 0x00, 0xAA, 0x00, 0x4A, 0xE8, 0x37 } };
static const GUID UL_IID_IShellBrowser  = { 0x000214E2, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const GUID UL_IID_IServiceProvider = { 0x6D5140C1, 0x7436, 0x11CE, { 0x80, 0x34, 0x00, 0xAA, 0x00, 0x60, 0x09, 0xFA } };
static const GUID UL_IID_IShellFolderViewDual = { 0xE7A1AF80, 0x4D96, 0x11CF, { 0x96, 0x0C, 0x00, 0x80, 0xC7, 0xF4, 0xEE, 0x85 } };
static const GUID UL_IID_IShellDispatch2 = { 0xA4C6892C, 0x3BA9, 0x11D2, { 0x9D, 0xEA, 0x00, 0xC0, 0x4F, 0xB1, 0x61, 0x62 } };
static const GUID UL_IID_IDispatch = { 0x00020400, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

/* Start a program through the desktop's Explorer (IShellDispatch2::ShellExecute).
   The new process is a child of explorer.exe, so it is outside the browser's
   job object and survives when the browser ends this native host. */
static int shell_execute_via_explorer(const char *exe, const char *args)
{
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int need_uninit = SUCCEEDED(hr);
    int ok = 0;
    IShellWindows *sw = NULL;
    IDispatch *disp = NULL, *bg = NULL, *app = NULL;
    IServiceProvider *sp = NULL;
    IShellBrowser *sb = NULL;
    IShellView *sv = NULL;
    IShellFolderViewDual *fvd = NULL;
    IShellDispatch2 *sd = NULL;
    VARIANT loc, empty;
    long hwnd = 0;
    VariantInit(&loc);
    VariantInit(&empty);
    loc.vt = VT_I4;
    loc.lVal = CSIDL_DESKTOP;

    if (FAILED(CoCreateInstance(&UL_CLSID_ShellWindows, NULL, CLSCTX_LOCAL_SERVER, &UL_IID_IShellWindows, (void **)&sw))) goto out;
    if (sw->lpVtbl->FindWindowSW(sw, &loc, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &disp) != S_OK || !disp) goto out;
    if (FAILED(disp->lpVtbl->QueryInterface(disp, &UL_IID_IServiceProvider, (void **)&sp))) goto out;
    if (FAILED(sp->lpVtbl->QueryService(sp, &UL_SID_STopLevelBrowser, &UL_IID_IShellBrowser, (void **)&sb))) goto out;
    if (FAILED(sb->lpVtbl->QueryActiveShellView(sb, &sv))) goto out;
    if (FAILED(sv->lpVtbl->GetItemObject(sv, SVGIO_BACKGROUND, &UL_IID_IDispatch, (void **)&bg))) goto out;
    if (FAILED(bg->lpVtbl->QueryInterface(bg, &UL_IID_IShellFolderViewDual, (void **)&fvd))) goto out;
    if (FAILED(fvd->lpVtbl->get_Application(fvd, &app))) goto out;
    if (FAILED(app->lpVtbl->QueryInterface(app, &UL_IID_IShellDispatch2, (void **)&sd))) goto out;
    {
        wchar_t *wexe = u8_to_w(exe), *wargs = u8_to_w(args);
        BSTR file = SysAllocString(wexe);
        VARIANT vargs, vdir, vop, vshow;
        VariantInit(&vargs); VariantInit(&vdir); VariantInit(&vop); VariantInit(&vshow);
        vargs.vt = VT_BSTR; vargs.bstrVal = SysAllocString(wargs);
        vop.vt = VT_BSTR; vop.bstrVal = SysAllocString(L"open");
        vshow.vt = VT_I4; vshow.lVal = SW_SHOWNORMAL;
        ok = SUCCEEDED(sd->lpVtbl->ShellExecute(sd, file, vargs, vdir, vop, vshow));
        SysFreeString(file);
        VariantClear(&vargs);
        VariantClear(&vop);
        free(wexe);
        free(wargs);
    }
out:
    if (sd) sd->lpVtbl->Release(sd);
    if (app) app->lpVtbl->Release(app);
    if (fvd) fvd->lpVtbl->Release(fvd);
    if (bg) bg->lpVtbl->Release(bg);
    if (sv) sv->lpVtbl->Release(sv);
    if (sb) sb->lpVtbl->Release(sb);
    if (sp) sp->lpVtbl->Release(sp);
    if (disp) disp->lpVtbl->Release(disp);
    if (sw) sw->lpVtbl->Release(sw);
    if (need_uninit) CoUninitialize();
    return ok;
}

/* Start "exe args" so that it outlives this native host. */
static int spawn(const char *exe, const char *args, int new_console)
{
    sbuf cmd = { 0 };
    cmd_append_arg(&cmd, exe);
    sb_putc(&cmd, ' ');
    sb_puts(&cmd, args);
    wchar_t *w = u8_to_w(cmd.s);
    sb_free(&cmd);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    DWORD flags = (new_console ? CREATE_NEW_CONSOLE : DETACHED_PROCESS) | CREATE_NEW_PROCESS_GROUP;
    BOOL in_job = FALSE;
    IsProcessInJob(GetCurrentProcess(), NULL, &in_job);
    BOOL ok;
    if (!in_job) {
        ok = CreateProcessW(NULL, w, NULL, NULL, FALSE, flags, NULL, NULL, &si, &pi);
    } else {
        /* Browsers run native hosts in a job that is killed when we exit.
           Leave it if allowed; otherwise let Explorer start the program. */
        ok = CreateProcessW(NULL, w, NULL, NULL, FALSE, flags | CREATE_BREAKAWAY_FROM_JOB, NULL, NULL, &si, &pi);
        if (!ok) {
            free(w);
            return shell_execute_via_explorer(exe, args);
        }
    }
    free(w);
    if (!ok) return 0;
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
}

/* Hand a job file to the running GUI, or start the GUI (or a console). */
static const char *deliver_job(const char *job)
{
    HWND hw = FindWindowW(UL_GUI_CLASS, NULL);
    if (hw) {
        DWORD pid = 0;
        GetWindowThreadProcessId(hw, &pid);
        AllowSetForegroundWindow(pid);
        COPYDATASTRUCT cds;
        cds.dwData = UL_COPYDATA_JOB;
        cds.cbData = (DWORD)strlen(job) + 1;
        cds.lpData = (void *)job;
        DWORD_PTR res = 0;
        /* 1 = taken, 2 = refused (unreadable job), 0 = the window is closing */
        if (SendMessageTimeoutW(hw, WM_COPYDATA, 0, (LPARAM)&cds, SMTO_ABORTIFHUNG, 5000, &res)) {
            if (res == 1) return "gui";
            if (res == 2) return NULL;
        }
    }
    char *dir = exe_dir();
    char *gui = path_join(dir, UL_GUI_EXE);
    char *self = exe_path();
    free(dir);
    sbuf args = { 0 };
    cmd_append_arg(&args, "--job");
    cmd_append_arg(&args, job);
    const char *via = NULL;
    if (file_exists(gui) && spawn(gui, args.s, 0)) via = "gui";
    if (!via && self && spawn(self, args.s, 1)) via = "console";
    sb_free(&args);
    free(gui);
    free(self);
    return via;
}

static int window_running(void) { return FindWindowW(UL_GUI_CLASS, NULL) != NULL; }

/* bring the window to the front, or start it */
static int window_show(void)
{
    HWND hw = FindWindowW(UL_GUI_CLASS, NULL);
    if (hw) {
        DWORD pid = 0;
        GetWindowThreadProcessId(hw, &pid);
        AllowSetForegroundWindow(pid);
        PostMessageW(hw, WM_APP + 7, 0, 0);       /* "show yourself" */
        return 1;
    }
    char *dir = exe_dir();
    char *gui = path_join(dir, UL_GUI_EXE);
    int ok = file_exists(gui) && spawn(gui, "", 0);
    free(gui);
    free(dir);
    return ok;
}
#else
/* There is no window on Linux: a download from the browser gets a terminal of its own, or,
   without one (a computer used over the network), runs in the background with a log file. */
static const char *deliver_job(const char *job)
{
    static const char *const terms[][2] = {
        { "x-terminal-emulator", "-e" }, { "gnome-terminal", "--" }, { "konsole", "-e" }, { "xfce4-terminal", "-x" },
        { "kitty", NULL }, { "alacritty", "-e" }, { "foot", NULL }, { "xterm", "-e" },
    };
    char *self = exe_path();
    const char *via = NULL, *x = getenv("DISPLAY"), *w = getenv("WAYLAND_DISPLAY");
    if (self && ((x && *x) || (w && *w)))
        for (size_t i = 0; i < sizeof terms / sizeof *terms && !via; i++) {
            char *term = find_tool(terms[i][0]);
            if (!term) continue;
            const char *with[] = { term, terms[i][1], self, "--job", job, NULL };
            const char *bare[] = { term, self, "--job", job, NULL };
            if (spawn_detached(terms[i][1] ? with : bare, NULL)) via = "console";
            free(term);
        }
    if (!via && self) {
        char *dir = oda_data_dir(), *log = path_join(dir, "downloads.log");
        dir_create(dir);
        const char *args[] = { self, "--job", job, NULL };
        if (spawn_detached(args, log)) via = "console";
        free(dir);
        free(log);
    }
    free(self);
    return via;
}

static int window_running(void) { return 0; }
static int window_show(void) { return 0; }
#endif

/* Before taking a download over from the browser: can Open Download Accelerator really get
   it? Asks for the first byte with the browser's cookies, referer and
   identity. A refusal (403, 401...), a web page instead of the file
   (a login wall), or something else than what the browser is getting (`size`
   bytes of type `mime`, -1 / NULL = not known; the answer to a form is another
   one than that to a plain request) means "no" - the browser then keeps its
   own download. */
static int verify_download(const char *url, const char *ref, const char *ua, const char *cookie_file,
                           const char *filename, int64_t size, const char *mime, int *status, char *err, size_t errlen)
{
    *status = 0;
    err[0] = 0;
    if (!str_istarts(url, "http://") && !str_istarts(url, "https://")) return 1;   /* ftp/magnet: no probe */
    ul_config *cfg = xcalloc(1, sizeof *cfg);
    cfg_defaults(cfg);
    cfg->timeout_sec = 15;
    if (ref && *ref) cfg->referer = xstrdup(ref);
    if (ua && *ua) cfg->user_agent = xstrdup(ua);
    if (cookie_file) cookies_load(cfg, cookie_file);
    ul_task *t = task_new(url);
    http_session *s = http_session_new(cfg, t);
    int ok = 0;
    if (s) {
        http_session_set_origin(s, url);
        http_response r;
        if (http_request(s, url, NULL, 0, 0, 0, &r, err, errlen) == 0) {
            *status = r.status;
            int64_t total = r.status == 206 ? r.range_total : r.content_length;
            const char *name = filename ? filename : "";
            /* without the browser's word for it: anything but a text, unless the name says so */
            const char *expect = mime && *mime ? mime : _stricmp(path_ext(name), ext_for_content_type(r.content_type))
                                 ? "application/octet-stream" : r.content_type;
            int got = r.status == 200 || r.status == 206;
            int page = got && is_web_page(r.content_type) && !(str_iends(name, ".html") || str_iends(name, ".htm"));
            int other = got && !page && (size > 0 && total >= 0 ? total != size
                                         : is_error_answer(r.content_type, total, name, expect));
            ok = got && !page && !other;
            if (page)
                snprintf(err, errlen, "the server sent a web page instead of the file (sign-in needed?)");
            else if (other)
                snprintf(err, errlen, "the server sends this file to the browser only");
            else if (!ok)
                snprintf(err, errlen, "the server refused Open Download Accelerator (HTTP %d)", r.status);
            http_close(&r);
        }
        http_session_free(s);
    }
    task_free(t);
    cfg_free(cfg);
    return ok;
}

static int url_allowed(const char *u)
{
    return u && strlen(u) < 16384 && !strpbrk(u, "\r\n") &&
           (str_istarts(u, "http://") || str_istarts(u, "https://") ||
            str_istarts(u, "ftp://") || str_istarts(u, "magnet:?"));
}

/* a yt-dlp that hangs must not keep the browser waiting: stop it after a while */
typedef struct { ul_task *t; HANDLE done; } watchdog;

static unsigned __stdcall watchdog_main(void *arg)
{
    watchdog *w = arg;
    if (WaitForSingleObject(w->done, 45000) == WAIT_TIMEOUT) InterlockedExchange(&w->t->abort, 1);
    return 0;
}

/* {"action":"formats","url":...} -> {"ok":true,"heights":[1080,720,...]}: the
   qualities the page's video is offered in, for the extension's menu (#9) */
static void formats_reply(const char *msg, const char *url, sbuf *resp)
{
    ul_config *cfg = xcalloc(1, sizeof *cfg);
    cfg_defaults(cfg);
    cfg->user_agent = json_str(json_find(msg, "ua"));
    cfg->cookie_file = write_cookie_file(msg);         /* the page's own cookies (signed-in videos) */
    ul_task *t = task_new(url);
    watchdog w = { t, CreateEventW(NULL, TRUE, FALSE, NULL) };
    HANDLE th = w.done ? (HANDLE)_beginthreadex(NULL, 0, watchdog_main, &w, 0, NULL) : NULL;
    int h[16];
    char err[400];
    int n = ytdlp_heights(cfg, url, h, 16, t, err, sizeof err);
    if (w.done) SetEvent(w.done);
    if (th) { WaitForSingleObject(th, INFINITE); CloseHandle(th); }
    if (w.done) CloseHandle(w.done);
    if (n < 0) {
        sb_puts(resp, "{\"ok\":false,\"error\":");
        json_put_string(resp, t->abort ? "yt-dlp took too long" : err);
        sb_putc(resp, '}');
    } else {
        sb_puts(resp, "{\"ok\":true,\"heights\":[");
        for (int i = 0; i < n; i++) sb_printf(resp, "%s%d", i ? "," : "", h[i]);
        sb_puts(resp, "]}");
    }
    if (cfg->cookie_file) file_delete(cfg->cookie_file);
    task_free(t);
    cfg_free(cfg);
}

static void handle(const char *msg, sbuf *resp)
{
    char *action = json_str(json_find(msg, "action"));
    if (action && !strcmp(action, "formats")) {
        char *url = json_str(json_find(msg, "url"));
        if (!url || !url_allowed(url) || !str_istarts(url, "http"))
            sb_puts(resp, "{\"ok\":false,\"error\":\"unsupported link\"}");
        else
            formats_reply(msg, url, resp);
        free(url);
    } else if (action && !strcmp(action, "ping")) {
        char *yt = find_tool("yt-dlp.exe"), *ff = find_tool("ffmpeg.exe");
        sb_printf(resp, "{\"ok\":true,\"version\":\"%s\",\"ytdlp\":%s,\"ffmpeg\":%s,\"gui\":%s}",
                  UL_VERSION, yt ? "true" : "false", ff ? "true" : "false",
                  window_running() ? "true" : "false");
        free(yt);
        free(ff);
    } else if (action && !strcmp(action, "download")) {
        char *url = json_str(json_find(msg, "url"));
        if (!url_allowed(url)) {
            sb_puts(resp, "{\"ok\":false,\"error\":\"unsupported link\"}");
        } else {
            char *mode = json_str(json_find(msg, "mode"));
            char *ref = json_str(json_find(msg, "referer"));
            char *ua = json_str(json_find(msg, "ua"));
            char *name = json_str(json_find(msg, "filename"));
            char *dir = json_str(json_find(msg, "dir"));
            char *conn = json_str(json_find(msg, "connections"));
            char *qual = json_str(json_find(msg, "quality"));
            char *cookies = write_cookie_file(msg);
            char *verify = json_str(json_find(msg, "verify"));
            char *size = json_str(json_find(msg, "size")), *mime = json_str(json_find(msg, "mime"));
            if (mode && strcmp(mode, "auto") && strcmp(mode, "direct") && strcmp(mode, "ytdlp")) {
                free(mode);
                mode = NULL;
            }
            int status = 0;
            char verr[256] = "";
            int fine = !verify || strcmp(verify, "true") != 0 ||
                       verify_download(url, ref, ua, cookies, name, size ? _strtoi64(size, NULL, 10) : -1, mime,
                                       &status, verr, sizeof verr);
            free(size);
            free(mime);
            if (!fine) {
                /* the browser keeps this download */
                if (cookies) file_delete(cookies);
                sb_puts(resp, "{\"ok\":false,\"error\":");
                json_put_string(resp, verr[0] ? verr : "Open Download Accelerator cannot get this file");
                sb_printf(resp, ",\"status\":%d}", status);
                free(verify); free(mode); free(ref); free(ua); free(name); free(dir);
                free(conn); free(qual); free(cookies); free(url);
                free(action);
                return;
            }
            free(verify);
            char *job = job_write(url, mode, ref, ua, name, dir, conn ? atoi(conn) : 0,
                                  qual ? atoi(qual) : 0, cookies);
            const char *via = job ? deliver_job(job) : NULL;
            if (via) {
                sb_puts(resp, "{\"ok\":true,\"via\":");
                json_put_string(resp, via);
                sb_putc(resp, '}');
            } else {
                if (job) file_delete(job);
                if (cookies) file_delete(cookies);
                sb_puts(resp, "{\"ok\":false,\"error\":\"could not start Open Download Accelerator\"}");
            }
            free(job); free(mode); free(ref); free(ua); free(name); free(dir);
            free(conn); free(qual); free(cookies);
        }
        free(url);
    } else if (action && !strcmp(action, "open")) {
        int ok = window_show();
        sb_puts(resp, ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"Open Download Accelerator window not found\"}");
    } else {
        sb_puts(resp, "{\"ok\":false,\"error\":\"unknown action\"}");
    }
    free(action);
}

int native_host_main(void)
{
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    for (;;) {
        uint32_t len;
        if (!read_exact(in, &len, 4)) return 0;            /* browser closed the pipe */
        if (len == 0 || len > MAX_MSG) return 1;
        char *msg = xmalloc((size_t)len + 1);
        if (!read_exact(in, msg, len)) { free(msg); return 1; }
        msg[len] = 0;
        static int marked;
        if (!marked) { marked = 1; browser_mark_connected(); }   /* the extension is in the browser (#13) */
        sbuf resp = { 0 };
        handle(msg, &resp);
        int ok = write_msg(out, resp.s);
        sb_free(&resp);
        free(msg);
        if (!ok) return 1;
    }
}

/* ------------------------------------------------------------------ */
/* registration (per user, no admin rights needed)                     */
/* ------------------------------------------------------------------ */
/* one connection: its description file, and where each browser finds it */
static int host_register(const char *name, const char *manifest, const char *self)
{
    sbuf js = { 0 };
    sb_puts(&js, "{\n  \"name\": ");
    json_put_string(&js, name);
    sb_puts(&js, ",\n  \"description\": \"Open Download Accelerator\",\n  \"path\": ");
    json_put_string(&js, self);
    sb_puts(&js, ",\n  \"type\": \"stdio\",\n  \"allowed_origins\": [\"chrome-extension://" UL_EXT_ID "/\"]\n}\n");
    FILE *f = fopen_u8(manifest, "wb");
    int wok = f && fwrite(js.s, 1, js.len, f) == js.len;
    if (f && fclose(f) != 0) wok = 0;              /* a full disk shows up at fclose */
    sb_free(&js);
    if (!wok) {
        ul_log(LOG_ERR, "cannot write %s", manifest);
        file_delete(manifest);
        return -1;
    }
#ifdef _WIN32
    wchar_t *wm = u8_to_w(manifest);
    int okc = 0;
    for (size_t i = 0; i < sizeof BROWSER_KEYS / sizeof *BROWSER_KEYS; i++) {
        wchar_t key[256];
        swprintf(key, 256, L"%ls%hs", BROWSER_KEYS[i], name);
        HKEY hk;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, NULL, 0, KEY_SET_VALUE, NULL, &hk, NULL) == ERROR_SUCCESS) {
            if (RegSetValueExW(hk, NULL, 0, REG_SZ, (const BYTE *)wm, (DWORD)((wcslen(wm) + 1) * sizeof(wchar_t))) == ERROR_SUCCESS)
                okc++;
            RegCloseKey(hk);
        }
    }
    free(wm);
    if (!okc) { ul_log(LOG_ERR, "could not register with any browser"); return -1; }
#endif
    return 0;
}

static void host_unregister(const char *name, const char *manifest)
{
#ifdef _WIN32
    for (size_t i = 0; i < sizeof BROWSER_KEYS / sizeof *BROWSER_KEYS; i++) {
        wchar_t key[256];
        swprintf(key, 256, L"%ls%hs", BROWSER_KEYS[i], name);
        RegDeleteKeyW(HKEY_CURRENT_USER, key);
    }
#endif
    (void)name;
    file_delete(manifest);
}

/* how to add the extension, after the connection is there */
static void tell_about_extension(const char *dir, const char *browsers)
{
    char *ext = path_join(dir, "extension");
    ul_log(LOG_OK, "Browser integration registered for %s.", browsers);
    ul_log(LOG_INFO, "\nNow add the extension to your browser (one time):");
    ul_log(LOG_INFO, "  1. Open  chrome://extensions  (Edge: edge://extensions)");
    ul_log(LOG_INFO, "  2. Turn on \"Developer mode\"");
    ul_log(LOG_INFO, "  3. Click \"Load unpacked\" and choose:  %s", dir_exists(ext) ? ext : "the 'extension' folder");
    ul_log(LOG_DIM, "\nTo remove it later:  oda --uninstall");
    free(ext);
}

#ifdef _WIN32
int host_install(int uninstall)
{
    char *dir = exe_dir();
    char *self = exe_path();
    int rc = 0;
    /* under the earlier names too: a browser that has not reloaded the extension
       since the program got its name still asks for them */
    static const struct { const char *name, *json; } HOSTS[] = { { UL_HOST_NAME, "oda-host.json" }, OLD_HOSTS };

    if (uninstall) {
        for (size_t i = 0; i < sizeof HOSTS / sizeof *HOSTS; i++) {
            char *manifest = path_join(dir, HOSTS[i].json);
            host_unregister(HOSTS[i].name, manifest);
            free(manifest);
        }
        ul_log(LOG_OK, "Browser integration removed.");
        goto done;
    }
    if (!self) {
        /* the browser needs the full path; a bare "oda.exe" would be
           looked up in the browser's own folder */
        ul_log(LOG_ERR, "cannot find the path of oda.exe - browser integration not installed.");
        rc = 1;
        goto done;
    }
    for (size_t i = 0; i < sizeof HOSTS / sizeof *HOSTS && !rc; i++) {
        char *manifest = path_join(dir, HOSTS[i].json);
        if (host_register(HOSTS[i].name, manifest, self) != 0) rc = 1;
        free(manifest);
    }
    if (!rc) tell_about_extension(dir, "Chrome, Edge, Brave and Chromium");
done:
    free(dir);
    free(self);
    return rc;
}
#else
/* each browser has a folder for the description files of its native hosts */
int host_install(int uninstall)
{
    char *cfg = config_home(), *self = exe_path(), *dir = exe_dir();
    int rc = 0;
    sbuf found = { 0 };
    for (size_t i = 0; cfg && self && i < sizeof BROWSER_DIRS / sizeof *BROWSER_DIRS; i++) {
        char *b = path_join(cfg, BROWSER_DIRS[i][0]), *h = path_join(b, "NativeMessagingHosts");
        char *file = xasprintf("%s/%s.json", h, UL_HOST_NAME);
        if (uninstall) host_unregister(UL_HOST_NAME, file);
        else if (dir_exists(b)) {
            if (dir_create(h) == 0 && host_register(UL_HOST_NAME, file, self) == 0)
                sb_printf(&found, "%s%s", found.len ? ", " : "", BROWSER_DIRS[i][1]);
            else rc = 1;
        }
        free(b); free(h); free(file);
    }
    if (uninstall) ul_log(LOG_OK, "Browser integration removed.");
    else if (found.len) tell_about_extension(dir, found.s);
    else if (!rc) {
        ul_log(LOG_ERR, "No Chrome, Edge, Brave or Chromium found for this user. Start the browser once, then try again.");
        rc = 1;
    }
    sb_free(&found);
    free(cfg);
    free(self);
    free(dir);
    return rc;
}
#endif
