/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/*
 * Open Download Accelerator - video sites (YouTube, Facebook, TikTok, ... 1800+ sites).
 *
 * Every site hides its video links differently and changes them often, so
 * the link discovery is delegated to yt-dlp (which is maintained daily).
 * yt-dlp is only asked for the direct media URLs; the actual transfer is
 * done by Open Download Accelerator's own multi-connection engine.
 */
#include "oda.h"
#include <time.h>

static const char *VIDEO_SITES[] = {
    "youtube.com", "youtu.be", "youtube-nocookie.com", "facebook.com", "fb.watch",
    "instagram.com", "tiktok.com", "twitter.com", "x.com", "vimeo.com", "dailymotion.com",
    "dai.ly", "twitch.tv", "reddit.com", "redd.it", "soundcloud.com", "bilibili.com",
    "linkedin.com", "pinterest.com", "pin.it", "streamable.com", "vk.com", "vkvideo.ru",
    "ok.ru", "rumble.com", "bandcamp.com", "mixcloud.com", "ted.com", "threads.net",
    "bitchute.com", "odysee.com", "nicovideo.jp", "kick.com", "likee.video", "snapchat.com",
    "9gag.com", "imgur.com", "tumblr.com", "weibo.com", "douyin.com", "coub.com",
};

int is_video_site(const char *url)
{
    char *host = url_host(url);
    int hit = 0;
    for (size_t i = 0; i < sizeof VIDEO_SITES / sizeof *VIDEO_SITES && !hit; i++)
        hit = host_matches(host, VIDEO_SITES[i]);
    free(host);
    return hit;
}

static void parse_headers_json(const char *js, ul_headers *h)
{
    const char *p = json_skip_ws(js);
    if (*p != '{') return;
    p++;
    for (;;) {
        p = json_skip_ws(p);
        sbuf k = { 0 }, v = { 0 };
        if (!json_parse_string(&p, &k)) { sb_free(&k); return; }
        p = json_skip_ws(p);
        if (*p != ':') { sb_free(&k); return; }
        p = json_skip_ws(p + 1);
        if (json_parse_string(&p, &v)) {
            if (k.s && v.s) headers_set(h, k.s, v.s);
        } else {
            const char *e = json_skip(p);
            if (!e) { sb_free(&k); sb_free(&v); return; }   /* v may hold a half-parsed string */
            p = e;
        }
        sb_free(&k);
        sb_free(&v);
        p = json_skip_ws(p);
        if (*p != ',') return;
        p++;
    }
}

/* ------------------------------------------------------------------ */
typedef struct {
    char      *ext, *vext, *aext, *title;
    ul_headers hd;          /* headers yt-dlp says the (video) link needs */
    ul_headers ahd;         /* ... and the separate audio link */
    char      *urls[4];
    int        nurls;
} yt_item;

/* headers that carry a login: yt-dlp's --add-header sends a header to
   every site it contacts, so these never go that way */
static int is_secret_header(const char *h)
{
    size_t n = strcspn(h, ":");
    while (n && (h[n - 1] == ' ' || h[n - 1] == '\t')) n--;
    return (n == 6 && !_strnicmp(h, "Cookie", 6)) || (n == 13 && !_strnicmp(h, "Authorization", 13)) ||
           (n == 19 && !_strnicmp(h, "Proxy-Authorization", 19));
}

/* The -b cookie belongs to one host (cfg->cookie_host). For yt-dlp it goes
   into a cookies.txt scoped to that host - together with the -c cookie
   file, if any (yt-dlp takes one). NULL = nothing to add. */
static char *scoped_cookie_jar(const ul_config *cfg)
{
    if (!cfg->cookie || !*cfg->cookie || !cfg->cookie_host || !*cfg->cookie_host ||
        strpbrk(cfg->cookie_host, " \t\r\n/"))
        return NULL;
    wchar_t tdir[MAX_PATH + 1], tfile[MAX_PATH + 1];
    if (!GetTempPathW(MAX_PATH + 1, tdir) || !GetTempFileNameW(tdir, L"ulc", 0, tfile)) return NULL;
    char *path = w_to_u8(tfile);
    FILE *f = fopen_u8(path, "wb");
    if (!f) { file_delete(path); free(path); return NULL; }
    fputs("# Netscape HTTP Cookie File\n", f);
    if (cfg->cookie_file) {
        size_t len;
        char *old = read_file(cfg->cookie_file, &len);
        if (old) {
            for (char *l = old; *l;) {
                size_t ll = strcspn(l, "\n");
                if (strncmp(l, "# Netscape", 10) != 0) fprintf(f, "%.*s\n", (int)ll, l);
                l += ll;
                if (*l) l++;
            }
            free(old);
        }
    }
    const char *host = cfg->cookie_host[0] == '.' ? cfg->cookie_host + 1 : cfg->cookie_host;
    for (const char *p = cfg->cookie; *p;) {
        size_t n = strcspn(p, ";");
        char *pair = str_trim(xstrndup(p, n));
        char *eq = strchr(pair, '=');
        if (eq && eq != pair && !strpbrk(pair, "\t\r\n")) {
            *eq = 0;
            fprintf(f, ".%s\tTRUE\t/\tFALSE\t0\t%s\t%s\n", host, str_trim(pair), eq + 1);
        }
        free(pair);
        p += n;
        if (*p) p++;
    }
    int ok = fclose(f) == 0;
    if (!ok) { file_delete(path); free(path); return NULL; }
    return path;
}

static char *ytdlp_format(const ul_config *cfg, int have_ffmpeg)
{
    if (cfg->format) return xstrdup(cfg->format);
    /* the sound only: the best audio stream (plain HTTP first), a file with
       sound as the last resort (#3) */
    if (cfg->max_height == UL_AUDIO_ONLY) return xstrdup("ba[protocol^=http][protocol!*=dash]/ba/b");
    char h[32] = "";
    if (cfg->max_height > 0) snprintf(h, sizeof h, "[height<=%d]", cfg->max_height);
    /* Prefer plain HTTP(S) files: those get the multi-connection boost. */
    const char *http = "[protocol^=http][protocol!*=dash]";
    /* best choice first, then progressively anything that still works */
    if (have_ffmpeg)
        return xasprintf("bv*%s%s+ba%s/b%s%s/bv*%s+ba/b%s/bv*+ba/b", h, http, http, h, http, h, h);
    /* no ffmpeg: one file that already has sound; else video + audio as separate files */
    return xasprintf("b%s%s/b%s/bv*%s+ba/b/bv*+ba", h, http, h, h);
}

/* last resort when yt-dlp says the requested format is not available */
#define YTDLP_ANY_FORMAT "bv*+ba/b/bv*/ba*"

#define ULVID2_TEMPLATE "ULVID2\t%(ext)j\t%(requested_formats.0.ext)j\t%(requested_formats.1.ext)j\t" \
                        "%(requested_formats.0.http_headers,http_headers)j\t%(requested_formats.1.http_headers)j\t" \
                        "%(title)j\t%(id)j\t%(urls)j"

/* print_tmpl: what yt-dlp prints for each video (ULVID2_TEMPLATE to download) */
static char *ytdlp_command(const char *exe, const ul_config *cfg, const char *url, const char *fmt,
                           const char *jar, const char *print_tmpl)
{
    sbuf cmd = { 0 };
    cmd_append_arg(&cmd, exe);
    cmd_append_arg(&cmd, "--encoding");
    cmd_append_arg(&cmd, "utf-8");
    cmd_append_arg(&cmd, cfg->playlist ? "--yes-playlist" : "--no-playlist");
    cmd_append_arg(&cmd, "-f");
    cmd_append_arg(&cmd, fmt);
    /* YouTube needs a JavaScript runtime. Hand yt-dlp the Deno we can find
       (next to Open Download Accelerator, on PATH, or installed after we started) */
    char *deno = find_tool("deno.exe");
    if (deno) {
        char *rt = xasprintf("deno:%s", deno);
        cmd_append_arg(&cmd, "--js-runtimes");
        cmd_append_arg(&cmd, rt);
        free(rt);
        free(deno);
    }
    if (cfg->referer) { cmd_append_arg(&cmd, "--referer"); cmd_append_arg(&cmd, cfg->referer); }
    /* cookies only through a cookies.txt (scoped per site); never as an
       --add-header, which yt-dlp would send to every host */
    const char *cookies = jar ? jar : cfg->cookie_file;
    if (cookies) { cmd_append_arg(&cmd, "--cookies"); cmd_append_arg(&cmd, cookies); }
    for (int i = 0; i < cfg->nheaders; i++) {
        if (is_secret_header(cfg->headers[i])) continue;
        cmd_append_arg(&cmd, "--add-header");
        cmd_append_arg(&cmd, cfg->headers[i]);
    }
    if (cfg->user_agent) { cmd_append_arg(&cmd, "--user-agent"); cmd_append_arg(&cmd, cfg->user_agent); }
    if (cfg->proxy) { cmd_append_arg(&cmd, "--proxy"); cmd_append_arg(&cmd, cfg->proxy); }
    /* One line per video, every value JSON-encoded: a title with line
       breaks (or anything yt-dlp writes to stderr) can never pose as a
       media link. Fields: ext, video ext, audio ext, video headers, audio
       headers, title, id, links ("\n"-separated). */
    cmd_append_arg(&cmd, "--print");
    cmd_append_arg(&cmd, print_tmpl);
    /* --ytdlp-args: the user's own extra command line, spliced as typed */
    if (cfg->ytdlp_args) { sb_putc(&cmd, ' '); sb_puts(&cmd, cfg->ytdlp_args); }
    cmd_append_arg(&cmd, "--");
    cmd_append_arg(&cmd, url);
    return sb_steal(&cmd);
}

/* What yt-dlp's messages say about why nothing could be found. */
typedef struct {
    int  need_js;            /* no JavaScript runtime */
    int  js_failed;          /* there is one, but yt-dlp could not solve YouTube's puzzle: too old */
    int  need_login, no_format, unsupported, geo;
    char error[400];
    char warn[3][300];
    int  nwarn;
} yt_diag;

static void diag_line(yt_diag *d, const char *line)
{
    /* "n challenge solving failed ... Ensure you have a supported JavaScript
       runtime" says nothing about whether there is one */
    if (str_istr(line, "n challenge") || str_istr(line, "nsig"))
        d->js_failed = 1;
    else if (str_istr(line, "JavaScript runtime") || str_istr(line, "JS runtime") || str_istr(line, "js-runtimes"))
        d->need_js = 1;
    if (str_istr(line, "Sign in to confirm") || str_istr(line, "not a bot") ||
        str_istr(line, "Private video") || str_istr(line, "members-only") ||
        str_istr(line, "confirm your age") || str_istr(line, "login required") || str_istr(line, "--cookies"))
        d->need_login = 1;
    if (str_istr(line, "Requested format is not available") || str_istr(line, "Only images are available"))
        d->no_format = 1;
    if (str_istr(line, "Unsupported URL")) d->unsupported = 1;
    if (str_istr(line, "not available in your country") || str_istr(line, "geo")) d->geo = 1;
    if (str_istarts(line, "ERROR:")) {
        snprintf(d->error, sizeof d->error, "%s", str_trim((char *)line + 6));
    } else if (str_istarts(line, "WARNING:") && d->nwarn < 3) {
        const char *w = line + 8;
        while (*w == ' ') w++;
        for (int i = 0; i < d->nwarn; i++) if (!strcmp(d->warn[i], w)) return;
        snprintf(d->warn[d->nwarn++], sizeof d->warn[0], "%s", w);
    }
}

/* yt-dlp says "failed" with and without a runtime: what is it here? */
static void diag_js(yt_diag *d)
{
    if (!d->js_failed) return;
    char *deno = find_tool("deno.exe");
    if (!deno) d->need_js = 1;
    if (d->need_js) d->js_failed = 0;
    free(deno);
}

static void diag_report(ul_task *t, const yt_diag *d, int code)
{
    if (d->error[0]) tlog(t, LOG_ERR, "yt-dlp: %s", d->error);
    else if (code == RUN_FAILED) tlog(t, LOG_ERR, "yt-dlp could not be started.");
    else if (code != 0) tlog(t, LOG_ERR, "yt-dlp could not get this video (exit code %d).", code);
    else tlog(t, LOG_ERR, "no downloadable video found on this page.");
    for (int i = 0; i < d->nwarn; i++) tlog(t, LOG_DIM, "  yt-dlp warning: %s", d->warn[i]);
    if (d->need_js)
        tlog(t, LOG_INFO, "  -> YouTube needs a JavaScript runtime for yt-dlp. Install Deno once:\n"
                          "     " UL_DENO_HOW "   (or put " UL_DENO_FILE "), then restart Open Download Accelerator.");
    if (d->js_failed)
        tlog(t, LOG_INFO, "  -> YouTube changed something this yt-dlp does not know yet. Update yt-dlp\n"
                          "     (" UL_YTDLP_HOW ") and try again.");
    if (d->need_login)
        tlog(t, LOG_INFO, "  -> The site wants you signed in: send the link from the browser extension\n"
                          "     (right-click > Download with Open Download Accelerator) so your login cookies come along.");
    if (d->no_format && !d->need_js && !d->js_failed && !d->need_login)
        tlog(t, LOG_INFO, "  -> yt-dlp got no downloadable formats. Usually the fix is to update yt-dlp\n"
                          "     (" UL_YTDLP_HOW ") and to install Deno: " UL_DENO_HOW);
    if (d->geo) tlog(t, LOG_INFO, "  -> The video may be blocked in your country.");
    if (d->unsupported) tlog(t, LOG_INFO, "  -> yt-dlp does not know this site or page.");
    if (!d->need_js && !d->js_failed && !d->need_login && !d->no_format && !d->geo && !d->unsupported)
        tlog(t, LOG_INFO, "  Tip: update yt-dlp (" UL_YTDLP_HOW ").");
}

/* yt-dlp may print anything it likes; only keep plain extension words */
static char *safe_ext(const char *e, const char *fallback)
{
    size_t n = strlen(e);
    if (n == 0 || n > 8 || strcmp(e, "NA") == 0) return xstrdup(fallback);
    for (size_t i = 0; i < n; i++) if (!isalnum((unsigned char)e[i])) return xstrdup(fallback);
    return xstrdup(e);
}

/* A JSON string value from the ULVID2 line; NULL when missing ("NA",
   null, or not a string) */
static char *json_value_str(const char *v)
{
    const char *p = json_skip_ws(v);
    if (*p != '"') return NULL;
    sbuf b = { 0 };
    if (!json_parse_string(&p, &b)) { sb_free(&b); return NULL; }
    return sb_steal(&b);
}

/* "ULVID2\t<8 tab-separated JSON values>" -> one item. 0 if malformed. */
static int parse_ulvid(char *line, yt_item *it)
{
    char *f[8];
    char *p = line + 7;
    int k = 0;
    while (k < 8) {
        f[k++] = p;
        char *tab = strchr(p, '\t');
        if (!tab) break;
        *tab = 0;
        p = tab + 1;
    }
    if (k < 8) return 0;
    memset(it, 0, sizeof *it);
    char *e0 = json_value_str(f[0]), *e1 = json_value_str(f[1]), *e2 = json_value_str(f[2]);
    it->ext = safe_ext(e0 ? e0 : "", "mp4");
    it->vext = safe_ext(e1 ? e1 : "", "mp4");
    it->aext = safe_ext(e2 ? e2 : "", "m4a");
    free(e0); free(e1); free(e2);
    parse_headers_json(f[3], &it->hd);
    parse_headers_json(f[4], &it->ahd);

    char *title = json_value_str(f[5]), *id = json_value_str(f[6]);
    if (title) for (char *c = title; *c; c++) if (*c == '\r' || *c == '\n' || *c == '\t') *c = ' ';
    if (title) str_trim(title);
    int id_ok = id && *id && strlen(id) <= 64 && !strpbrk(id, "\r\n\t");
    if (title && *title && id_ok) it->title = xasprintf("%s [%s]", title, id);
    else if (title && *title) it->title = xstrdup(title);
    else it->title = xstrdup(id_ok ? id : "video");
    free(title);
    free(id);

    char *urls = json_value_str(f[7]);
    for (char *u = urls; u && *u && it->nurls < 4;) {
        size_t n = strcspn(u, "\n");
        char *one = xstrndup(u, n);
        str_trim(one);
        if ((str_istarts(one, "http://") || str_istarts(one, "https://")) && !strpbrk(one, " \t\r\"<>"))
            it->urls[it->nurls++] = one;                  /* real links have no spaces */
        else
            free(one);
        u += n;
        if (*u) u++;
    }
    free(urls);
    return 1;
}

static void items_free(yt_item *items, int n)
{
    for (int i = 0; i < n; i++) {
        free(items[i].ext); free(items[i].vext); free(items[i].aext); free(items[i].title);
        headers_free(&items[i].hd);
        headers_free(&items[i].ahd);
        for (int k = 0; k < items[i].nurls; k++) free(items[i].urls[k]);
    }
    free(items);
}

/* Where this video goes: *final, or "name (1)" when a file of that name is another video (the same
   -o name for two links). Which video a file is stands in a note with it; without one, a name that
   has the video's own title and number in it is trusted, a name the user gave (`named`) is not.
   Returns 1 when the video is there already. */
static int choose_final(char **final, const char *source, int named)
{
    char *stem = path_strip_ext(*final), *ext = xstrdup(path_ext(*final));
    int there = 0;
    for (int i = 1; i < 1000 && file_exists(*final) && !there; i++) {
        char *note = dir_exists(*final) ? xstrdup("") : file_note_read(*final, "oda.source");
        there = note ? strcmp(note, source) == 0 : !named;
        free(note);
        if (there) break;
        free(*final);
        *final = xasprintf("%s (%d)%s", stem, i, ext);
    }
    free(stem);
    free(ext);
    return there;
}

int ytdlp_run(http_session *s, ul_config *cfg, const char *url)
{
    ul_task *t = http_task(s);
    char *exe = find_tool("yt-dlp.exe");
    if (!exe) {
        tlog(t, LOG_ERR, "this link needs the site extractor (yt-dlp), which is not installed.");
        tlog(t, LOG_INFO, "  Install it once with:   oda --get-ytdlp   (or the button in the Open Download Accelerator window)");
        return 1;
    }
    char *ffmpeg = find_tool("ffmpeg.exe");
    char *fmt = ytdlp_format(cfg, ffmpeg != NULL);

    tlog(t, LOG_DIM, "Finding the video with yt-dlp...");
    task_set_stage(t, "%s", "finding video");
    task_progress(t);

    for (int i = 0; i < cfg->nheaders; i++)
        if (is_secret_header(cfg->headers[i])) {
            tlog(t, LOG_DIM, "  (login headers from -H are not passed to yt-dlp: it would send them to every site it contacts)");
            break;
        }
    char *jar = scoped_cookie_jar(cfg);

    yt_item *items = NULL, *first = NULL;
    int n = 0, cap = 0, code = 0, nfirst = 0;
    yt_diag diag;
    memset(&diag, 0, sizeof diag);
    for (int round = 0; round < 2; round++) {
    if (round == 1) {
        /* Nothing found, and it does not look like a login wall or a
           country block: sites change, and an old yt-dlp stops finding
           videos. Update it and try once more (#10) - at most every few
           hours, so a video that is really gone does not cause a loop.
           The same if it found the video but failed at YouTube's puzzle:
           such links are often refused (403), and qualities are missing. */
        static volatile LONG64 last_try;
        LONG64 now = (LONG64)time(NULL);
        int outdated_look = !diag.need_login && !diag.geo &&
                            (diag.no_format || diag.unsupported || diag.error[0] || code != 0);
        if ((n > 0 ? !diag.js_failed : !outdated_look) || task_aborted(t) || now - last_try < 6 * 3600) break;
        last_try = now;
        tlog(t, LOG_DIM, "  yt-dlp may be out of date - updating it and trying again...");
        char um[300];
        if (ytdlp_self_update(t, um, sizeof um) != 1) {
            tlog(t, LOG_DIM, "  %s", um[0] ? um : "yt-dlp was not updated");
            break;
        }
        tlog(t, LOG_DIM, "  %s", um);
        free(fmt);
        fmt = ytdlp_format(cfg, ffmpeg != NULL);
        first = items;                       /* still there if the second look finds nothing */
        nfirst = n;
        items = NULL;
        n = cap = 0;
    }
    for (int attempt = 0; attempt < 2 && n == 0 && !task_aborted(t); attempt++) {
        if (attempt == 1) {
            /* the preferred formats do not exist: take whatever there is */
            if (!diag.no_format || cfg->format) break;
            tlog(t, LOG_DIM, "  the preferred formats are not offered - asking yt-dlp for any available format");
            free(fmt);
            fmt = xstrdup(cfg->max_height == UL_AUDIO_ONLY ? "ba/b" : YTDLP_ANY_FORMAT);
        }
        memset(&diag, 0, sizeof diag);
        char *cmd = ytdlp_command(exe, cfg, url, fmt, jar, ULVID2_TEMPLATE);
        char *outp = NULL;
        code = run_process(cmd, &outp, t);
        free(cmd);

        /* one "ULVID2\t..." line per video; everything else is a message */
        char *cur = outp, *line;
        while (cur && *cur) {
            char *nl = strchr(cur, '\n');
            if (nl) *nl = 0;
            line = str_trim(cur);
            cur = nl ? nl + 1 : cur + strlen(cur);
            if (strncmp(line, "ULVID2\t", 7) == 0) {
                if (n == cap) { cap = cap ? cap * 2 : 4; items = xrealloc(items, sizeof *items * (size_t)cap); }
                if (parse_ulvid(line, &items[n])) n++;
            } else {
                diag_line(&diag, line);
            }
        }
        free(outp);
        diag_js(&diag);
    }
    if (n > 0 && !diag.js_failed) break;
    }   /* rounds */
    if (n == 0 && nfirst) {
        items = first;
        n = nfirst;
        diag.js_failed = 1;
    } else items_free(first, nfirst);
    if (jar) { file_delete(jar); free(jar); }
    free(fmt);
    free(exe);
    task_set_stage(t, "%s", "");

    if (n == 0) {
        if (!task_aborted(t)) diag_report(t, &diag, code);
        free(ffmpeg);
        return task_aborted(t) ? 2 : 1;
    }
    /* found something, but yt-dlp warned that YouTube formats are limited */
    if (diag.need_js)
        tlog(t, LOG_WARN, "yt-dlp has no JavaScript runtime, so YouTube offers fewer/lower formats. "
                          "Install Deno for full quality: " UL_DENO_HOW);
    else if (diag.js_failed)
        tlog(t, LOG_WARN, "YouTube changed something this yt-dlp does not know yet: some qualities may be missing, or "
                          "the download may be refused (403). A newer yt-dlp usually helps (" UL_YTDLP_HOW ").");
    if (n > 1) tlog(t, LOG_INFO, "Playlist: %d videos", n);

    int failures = 0, rc = 0;
    for (int i = 0; i < n && !task_aborted(t); i++) {
        yt_item *it = &items[i];
        if (it->nurls == 0) { tlog(t, LOG_ERR, "no media URL for \"%s\"", it->title); failures++; continue; }
        if (n > 1) tlog(t, LOG_INFO, "[%d/%d]", i + 1, n);

        char *final, *source = xstrndup(it->title, 500);
        int named = cfg->out_name && n == 1;
        {
            char *clean;
            if (named) {
                /* "-o clip": the name needs the video's extension; ffmpeg picks the format of a
                   merged file by it, so there it must be one ffmpeg knows */
                static const char *const known[] = { ".mp4", ".mkv", ".webm", ".mov", ".m4v", ".ts" };
                const char *given = path_basename(cfg->out_name), *e = path_ext(given);
                int fits = it->nurls == 1 && *e && e[1];
                for (size_t k = 0; k < sizeof known / sizeof *known; k++) fits |= _stricmp(e, known[k]) == 0;
                char *nm = fits ? xstrdup(given) : xasprintf("%s.%s", given, it->ext);
                clean = sanitize_filename(nm);
                free(nm);
            } else {
                char *nm = xasprintf("%s.%s", it->title, it->ext);
                clean = sanitize_filename(nm);
                free(nm);
            }
            char *dir = category_folder(cfg, clean);   /* Video\ or Music\ (#1) */
            final = path_join(dir, clean);
            free(dir);
            free(clean);
        }
        if (!cfg->overwrite && choose_final(&final, source, named)) {
            tlog(t, LOG_OK, "Already downloaded: %s", path_basename(final));
            task_set_file(t, path_basename(final), final);
            free(final);
            free(source);
            continue;
        }

        /* YouTube & co. throttle long single requests: fetch in 10 MB chunks */
        const int64_t chunk = 10LL * 1024 * 1024;
        cfg->source = source;
        if (it->nurls == 1) {
            rc = download_url(s, cfg, it->urls[0], final, &it->hd, chunk, 0);
            if (rc == 0) { free(final); final = task_file(t); }
        } else {
            char *stem = path_strip_ext(final);
            /* to be merged: unfinished data. Without ffmpeg, or when an earlier merge failed, two files
               next to the others. */
            char *vpath = xasprintf("%s.f-video.%s", stem, it->vext);
            char *apath = xasprintf("%s.f-audio.%s", stem, it->aext);
            for (int k = 0; k < 2 && ffmpeg; k++) {
                char **p = k ? &apath : &vpath, *w = file_exists(*p) ? NULL : work_base(*p);
                if (w) { free(*p); *p = w; }
            }
            task_set_stage(t, "%s", "video stream");
            int scan = cfg->scan;
            if (ffmpeg) cfg->scan = 0;               /* the merged file is checked instead */
            rc = download_url(s, cfg, it->urls[0], vpath, &it->hd, chunk, 0);
            if (rc == 0) {
                free(vpath);
                vpath = task_file(t);                /* another name when that one was taken */
                task_set_stage(t, "%s", "audio stream");
                rc = download_url(s, cfg, it->urls[1], apath, it->ahd.n ? &it->ahd : &it->hd, chunk, 0);
            }
            if (rc == 0) { free(apath); apath = task_file(t); }
            cfg->scan = scan;
            if (rc == 0) {
                if (ffmpeg) {
                    tlog(t, LOG_DIM, "Merging video + audio...");
                    task_set_file(t, path_basename(final), final);   /* show the real name, not the part */
                    task_set_stage(t, "%s", "merging");
                    task_progress(t);
                    if (ffmpeg_merge(ffmpeg, vpath, apath, &final, cfg->overwrite, t) == 0) {
                        file_delete(vpath);
                        file_delete(apath);
                        task_set_file(t, path_basename(final), final);
                        t->done = t->total = file_size(final);
                        tlog(t, LOG_OK, "Saved: %s", final);
                        rc = task_scan(t, cfg, final, it->urls[0]);
                    } else {
                        if (!task_aborted(t)) {
                            for (int k = 0; k < 2; k++) {
                                char **p = k ? &apath : &vpath, *o = work_outside(*p);
                                if (strcmp(o, *p) != 0 && file_place(*p, &o, 0) == 0) { char *x = *p; *p = o; o = x; }
                                free(o);
                            }
                            task_scan(t, cfg, vpath, it->urls[0]);
                            task_scan(t, cfg, apath, it->urls[1]);
                        }
                        tlog(t, LOG_ERR, "ffmpeg could not merge the streams; kept the separate files.");
                        rc = task_aborted(t) ? 2 : 1;
                    }
                } else {
                    tlog(t, LOG_WARN, "This site sends picture and sound separately: saved as two files. "
                                      "To get one file, install ffmpeg (" UL_FFMPEG_HOW ") and download it again.");
                }
            }
            task_set_stage(t, "%s", "");
            free(stem);
            free(vpath);
            free(apath);
        }
        if (rc == 0 && file_exists(final)) file_note_write(final, "oda.source", source);
        cfg->source = NULL;
        work_tidy(final);
        free(final);
        free(source);
        if (rc == 2) break;
        if (rc != 0) failures++;
    }

    items_free(items, n);
    free(ffmpeg);
    if (task_aborted(t)) return 2;
    return failures ? 1 : 0;
}

/* Download (or update) yt-dlp.exe next to oda.exe. */
int ytdlp_heights(const ul_config *cfg, const char *url, int *heights, int max, const ul_task *t,
                  char *err, size_t errlen)
{
    err[0] = 0;
    char *exe = find_tool("yt-dlp.exe");
    if (!exe) { snprintf(err, errlen, "yt-dlp is not installed"); return -1; }
    ul_config one = *cfg;                 /* a shallow copy: only the playlist flag differs */
    one.playlist = 0;
    char *jar = scoped_cookie_jar(cfg);
    /* the heights of every format (JSON list, null for audio-only ones);
       a permissive format choice so the listing itself never fails */
    char *cmd = ytdlp_command(exe, &one, url, YTDLP_ANY_FORMAT, jar, "ULHEIGHTS\t%(formats.:.height)j");
    char *out = NULL;
    int code = run_process(cmd, &out, t);
    free(cmd);
    free(exe);
    if (jar) { file_delete(jar); free(jar); }

    int n = 0, found = 0;
    yt_diag diag;
    memset(&diag, 0, sizeof diag);
    for (char *cur = out, *line; cur && *cur;) {
        char *nl = strchr(cur, '\n');
        if (nl) *nl = 0;
        line = str_trim(cur);
        cur = nl ? nl + 1 : cur + strlen(cur);
        if (strncmp(line, "ULHEIGHTS\t", 10) != 0) { diag_line(&diag, line); continue; }
        found = 1;
        for (const char *p = line + 10; *p;) {          /* [144, null, 1080, ...] */
            if (!isdigit((unsigned char)*p)) { p++; continue; }
            long h = strtol(p, (char **)&p, 10);
            if (h < 100 || h > 10000) continue;
            int i = 0;
            while (i < n && heights[i] > h) i++;          /* keep them sorted, highest first */
            if (i < n && heights[i] == h) continue;
            if (n == max) { if (i >= n) continue; n--; }
            memmove(&heights[i + 1], &heights[i], sizeof *heights * (size_t)(n - i));
            heights[i] = (int)h;
            n++;
        }
    }
    free(out);
    if (!found) {
        if (diag.error[0]) snprintf(err, errlen, "%s", diag.error);
        else if (code == RUN_FAILED) snprintf(err, errlen, "yt-dlp could not be started");
        else snprintf(err, errlen, "yt-dlp found no video formats (exit code %d)", code);
        return -1;
    }
    return n;
}

int ytdlp_self_update(const ul_task *t, char *msg, size_t msglen)
{
    msg[0] = 0;
    char *exe = find_tool("yt-dlp.exe");
    if (!exe) { snprintf(msg, msglen, "yt-dlp is not installed"); return -1; }
    sbuf cmd = { 0 };
    cmd_append_arg(&cmd, exe);
    cmd_append_arg(&cmd, "-U");
    char *out = NULL;
    int r = run_process(cmd.s, &out, t);
    sb_free(&cmd);
    free(exe);
    int res = -1;
    if (out) {
        if (str_istr(out, "Updated yt-dlp to")) res = 1;          /* "Updated yt-dlp to stable@..." */
        else if (str_istr(out, "is up to date")) res = 0;         /* "yt-dlp is up to date (...)" */
        char *last = str_trim(out);
        char *nl = strrchr(last, '\n');
        snprintf(msg, msglen, "%s", nl ? nl + 1 : last);
    }
    if (res < 0 && !msg[0])
        snprintf(msg, msglen, r == RUN_FAILED ? "yt-dlp could not be started" : "yt-dlp -U failed (exit code %d)", r);
    free(out);
    return res;
}

int ytdlp_install(http_session *s, ul_config *cfg)
{
    ul_task *t = http_task(s);
    char *existing = find_tool("yt-dlp.exe");
    if (existing) {
        tlog(t, LOG_INFO, "yt-dlp found at %s - checking for updates...", existing);
        free(existing);
        char msg[300];
        int r = ytdlp_self_update(t, msg, sizeof msg);
        if (msg[0]) tlog(t, r >= 0 ? LOG_OK : LOG_WARN, "%s", msg);
        if (r < 0 && task_aborted(t)) return 2;                  /* stopped, not failed */
        return r >= 0 ? 0 : 1;
    }
    char *dir = tools_dir();
#ifdef _WIN32
    char *dest = path_join(dir, "yt-dlp.exe");
#else
    char *dest = path_join(dir, "yt-dlp");
#endif
    char *from = xasprintf("https://github.com/yt-dlp/yt-dlp/releases/latest/download/%s", ytdlp_asset());
    free(dir);
    tlog(t, LOG_INFO, "Downloading yt-dlp (the site extractor)...");
    int saved = cfg->overwrite;
    cfg->overwrite = 1;
    int r = download_url(s, cfg, from, dest, NULL, 0, 0);
    cfg->overwrite = saved;
    free(from);
    if (r == 0 && make_executable(dest) != 0) {
        tlog(t, LOG_ERR, "cannot make %s executable", dest);
        r = 1;
    }
    if (r == 0) tlog(t, LOG_OK, "yt-dlp installed: %s", dest);
    free(dest);
    return r;
}
