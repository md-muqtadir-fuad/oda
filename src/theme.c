/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/*
 * Open Download Accelerator window - dark and light theme (#20). See theme.h.
 */
#include "oda.h"
#include "theme.h"
#include <uxtheme.h>

static const ul_palette LIGHT = {
    .text = RGB(0x1B, 0x1B, 0x1B), .text2 = RGB(0x3C, 0x3C, 0x3C), .dim = RGB(0x6E, 0x6E, 0x6E),
    .faint = RGB(0x9A, 0x9A, 0x9A),
    .run_text = RGB(0x00, 0x5F, 0xB8), .ok_text = RGB(0x0E, 0x7A, 0x36), .warn_text = RGB(0x9A, 0x5B, 0x00),
    .err_text = RGB(0xC4, 0x2B, 0x1C),
    .base = RGB(0xFF, 0xFF, 0xFF), .panel = RGB(0xF6, 0xF6, 0xF6), .line = RGB(0xE1, 0xE1, 0xE1),
    .frame = RGB(0xD6, 0xD6, 0xD6), .sel = RGB(0xCC, 0xE8, 0xFF),
    .track = RGB(0xE3, 0xE3, 0xE3), .blue = RGB(0x00, 0x78, 0xD4), .green = RGB(0x10, 0x89, 0x3E),
    .amber = RGB(0xC8, 0x7A, 0x00), .red = RGB(0xC4, 0x2B, 0x1C), .gray = RGB(0x8C, 0x8C, 0x8C),
    .on_bar = RGB(0xFF, 0xFF, 0xFF),
    .disabled = RGB(0xB8, 0xB8, 0xB8),
};

static const ul_palette DARK = {
    .text = RGB(0xEC, 0xEC, 0xEC), .text2 = RGB(0xCC, 0xCC, 0xCC), .dim = RGB(0xA2, 0xA2, 0xA2),
    .faint = RGB(0x86, 0x86, 0x86),
    .run_text = RGB(0x6C, 0xB6, 0xFF), .ok_text = RGB(0x62, 0xCC, 0x82), .warn_text = RGB(0xE8, 0xAE, 0x4E),
    .err_text = RGB(0xFF, 0x8A, 0x7A),
    .base = RGB(0x1E, 0x1E, 0x1E), .panel = RGB(0x26, 0x26, 0x26), .line = RGB(0x3A, 0x3A, 0x3A),
    .frame = RGB(0x45, 0x45, 0x45), .sel = RGB(0x26, 0x4F, 0x78),
    .track = RGB(0x3C, 0x3C, 0x3C), .blue = RGB(0x10, 0x74, 0xC8), .green = RGB(0x12, 0x80, 0x3C),
    .amber = RGB(0xA8, 0x64, 0x00), .red = RGB(0xC4, 0x3A, 0x2C), .gray = RGB(0x6A, 0x6A, 0x6A),
    .on_bar = RGB(0xFF, 0xFF, 0xFF),
    .hot = RGB(0x38, 0x38, 0x38), .pressed = RGB(0x46, 0x46, 0x46), .disabled = RGB(0x6A, 0x6A, 0x6A),
    .dlg = RGB(0x26, 0x26, 0x26), .edit = RGB(0x38, 0x38, 0x38), .border = RGB(0x5A, 0x5A, 0x5A),
    .accent = RGB(0x10, 0x74, 0xC8), .link = RGB(0x6C, 0xB6, 0xFF),
};

const ul_palette *g_pal = &LIGHT;

/* ------------------------------------------------------------------ */
/* Windows' own dark mode. The menu and scroll bar part has no public  */
/* API: Explorer and others use these uxtheme.dll functions by number. */
/* ------------------------------------------------------------------ */
static DWORD g_build;                                  /* 0 until looked up */
static BOOL    (WINAPI *pAllowForWindow)(HWND, BOOL);       /* 133 */
static int     (WINAPI *pSetAppMode)(int);                  /* 135: 1903+ a mode, 1809 a BOOL */
static void    (WINAPI *pFlushMenuThemes)(void);            /* 136 */
static HRESULT (WINAPI *pDwmSet)(HWND, DWORD, LPCVOID, DWORD);

static void load_api(void)
{
    if (g_build) return;
    g_build = 1;
    LONG (WINAPI *ver)(OSVERSIONINFOW *) =
        (LONG (WINAPI *)(OSVERSIONINFOW *))(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    OSVERSIONINFOW v;
    memset(&v, 0, sizeof v);
    v.dwOSVersionInfoSize = sizeof v;
    if (ver && ver(&v) == 0 && v.dwMajorVersion >= 10) g_build = v.dwBuildNumber;
    HMODULE dwm = LoadLibraryExW(L"dwmapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (dwm) pDwmSet = (HRESULT (WINAPI *)(HWND, DWORD, LPCVOID, DWORD))(void *)GetProcAddress(dwm, "DwmSetWindowAttribute");
    HMODULE ux = g_build >= 17763 ? LoadLibraryExW(L"uxtheme.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32) : NULL;
    if (ux) {
        pAllowForWindow = (BOOL (WINAPI *)(HWND, BOOL))(void *)GetProcAddress(ux, MAKEINTRESOURCEA(133));
        pSetAppMode = (int (WINAPI *)(int))(void *)GetProcAddress(ux, MAKEINTRESOURCEA(135));
        pFlushMenuThemes = (void (WINAPI *)(void))(void *)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    }
}

/* a light/dark choice of Windows' Settings; `missing` if Windows has not written it */
static int windows_uses_light(const wchar_t *value, int missing)
{
    DWORD light = 0, n = sizeof light;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     value, RRF_RT_REG_DWORD, NULL, &light, &n) != ERROR_SUCCESS) return missing;
    return light != 0;
}

static int windows_is_dark(void) { return !windows_uses_light(L"AppsUseLightTheme", 1); }

static int high_contrast(void)
{
    HIGHCONTRASTW hc;
    memset(&hc, 0, sizeof hc);
    hc.cbSize = sizeof hc;
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}

int theme_is_dark(void) { return g_pal == &DARK; }

int theme_taskbar_is_dark(void)
{
    if (high_contrast()) {
        COLORREF c = GetSysColor(COLOR_WINDOW);
        return GetRValue(c) + GetGValue(c) + GetBValue(c) < 3 * 128;
    }
    /* before Windows 10 1903 there was no such setting: always dark */
    return !windows_uses_light(L"SystemUsesLightTheme", 0);
}

int theme_select(int mode)
{
    load_api();
    int dark = mode == THEME_DARK || (mode == THEME_SYSTEM && windows_is_dark());
    if (high_contrast()) dark = 0;                     /* the user's own colors win */
    const ul_palette *p = dark ? &DARK : &LIGHT;
    int changed = p != g_pal;
    g_pal = p;
    if (pSetAppMode) pSetAppMode(g_build >= 18362 ? (dark ? 2 : 3) : dark);      /* force dark / force light */
    if (pFlushMenuThemes) pFlushMenuThemes();
    return changed;
}

/* ------------------------------------------------------------------ */
/* drawing helpers                                                     */
/* ------------------------------------------------------------------ */
static HBRUSH brush(HDC dc, COLORREF c)                /* valid until the DC's brush color changes */
{
    SetDCBrushColor(dc, c);
    return GetStockObject(DC_BRUSH);
}

static void fill(HDC dc, const RECT *r, COLORREF c) { FillRect(dc, r, brush(dc, c)); }

/* A brush to answer WM_CTLCOLOR* with: a real one, as some controls use it
   on another DC (there DC_BRUSH is white). Kept for good, a few colors. */
HBRUSH theme_brush(COLORREF c)
{
    static struct { COLORREF c; HBRUSH b; } made[8];
    static int n;
    for (int i = 0; i < n; i++) if (made[i].c == c) return made[i].b;
    if (n == 8) return GetStockObject(BLACK_BRUSH);
    made[n].c = c;
    made[n].b = CreateSolidBrush(c);
    return made[n++].b;
}

/* a shape in the DC's pen and brush colors */
static void shape(HDC dc, const RECT *r, COLORREF line, COLORREF inside, int round)
{
    HGDIOBJ op = SelectObject(dc, GetStockObject(DC_PEN)), ob = SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCPenColor(dc, line);
    SetDCBrushColor(dc, inside);
    if (round < 0) Ellipse(dc, r->left, r->top, r->right, r->bottom);
    else RoundRect(dc, r->left, r->top, r->right, r->bottom, round, round);
    SelectObject(dc, op);
    SelectObject(dc, ob);
}

static int font_height(HDC dc)
{
    TEXTMETRICW tm;
    return GetTextMetricsW(dc, &tm) ? tm.tmHeight : 16;
}

static HGDIOBJ select_font_of(HDC dc, HWND h)
{
    HFONT f = (HFONT)SendMessageW(h, WM_GETFONT, 0, 0);
    return SelectObject(dc, f ? (HGDIOBJ)f : GetStockObject(DEFAULT_GUI_FONT));
}

/* ------------------------------------------------------------------ */
/* windows and single controls                                         */
/* ------------------------------------------------------------------ */
static void allow(HWND h)
{
    if (pAllowForWindow) pAllowForWindow(h, theme_is_dark());
}

void theme_frame(HWND top)
{
    load_api();
    allow(top);
    BOOL dark = theme_is_dark();
    if (!pDwmSet || g_build < 17763) return;
    pDwmSet(top, g_build >= 18985 ? 20 : 19, &dark, sizeof dark);      /* DWMWA_USE_IMMERSIVE_DARK_MODE */
    if (IsWindowVisible(top)) {                        /* Windows 10 repaints the title only when it changes state */
        BOOL active = GetActiveWindow() == top;
        DefWindowProcW(top, WM_NCACTIVATE, !active, 0);
        DefWindowProcW(top, WM_NCACTIVATE, active, 0);
    }
}

void theme_control(HWND ctl)
{
    if (!ctl) return;
    wchar_t cls[32] = L"";
    GetClassNameW(ctl, cls, 32);
    int dark = theme_is_dark();
    const wchar_t *name = dark ? L"DarkMode_Explorer" : NULL;
    if (!_wcsicmp(cls, L"ListBox") || !_wcsicmp(cls, WC_LISTVIEWW)) name = dark ? L"DarkMode_Explorer" : L"Explorer";
    else if (!_wcsicmp(cls, L"ComboBox")) {
        if (dark) name = L"DarkMode_CFD";
        COMBOBOXINFO ci;
        memset(&ci, 0, sizeof ci);
        ci.cbSize = sizeof ci;
        if (GetComboBoxInfo(ctl, &ci) && ci.hwndList) {
            allow(ci.hwndList);
            SetWindowTheme(ci.hwndList, dark ? L"DarkMode_Explorer" : NULL, NULL);
        }
    } else if (!_wcsicmp(cls, L"Edit")) {
        /* the multi-line boxes need the theme with dark scroll bars */
        if (dark && !(GetWindowLongPtrW(ctl, GWL_STYLE) & ES_MULTILINE)) name = L"DarkMode_CFD";
    } else if (!_wcsicmp(cls, WC_LINK)) {
        LITEM li;
        memset(&li, 0, sizeof li);
        li.mask = LIF_ITEMINDEX | LIF_STATE;
        li.stateMask = LIS_DEFAULTCOLORS;              /* the link in WM_CTLCOLORSTATIC's text color */
        li.state = dark ? LIS_DEFAULTCOLORS : 0;
        SendMessageW(ctl, LM_SETITEM, 0, (LPARAM)&li);
        name = NULL;
    }
    allow(ctl);
    SetWindowTheme(ctl, name, NULL);
}

/* the header's text has its own color: asked for through the list view */
static LRESULT CALLBACK list_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)ref;
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, list_sub, id);
    if (m == WM_NOTIFY && theme_is_dark()) {
        NMCUSTOMDRAW *cd = (NMCUSTOMDRAW *)l;
        if (cd->hdr.code == NM_CUSTOMDRAW && cd->hdr.hwndFrom == ListView_GetHeader(h)) {
            if (cd->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->dwDrawStage == CDDS_ITEMPREPAINT) SetTextColor(cd->hdc, g_pal->text2);
            return CDRF_DODEFAULT;
        }
    }
    return DefSubclassProc(h, m, w, l);
}

void theme_list(HWND lv)
{
    if (!lv) return;
    theme_control(lv);
    ListView_SetBkColor(lv, g_pal->base);
    ListView_SetTextBkColor(lv, g_pal->base);
    ListView_SetTextColor(lv, g_pal->text);
    HWND hdr = ListView_GetHeader(lv);
    allow(hdr);
    SetWindowTheme(hdr, theme_is_dark() ? L"DarkMode_ItemsView" : NULL, NULL);
    theme_control(ListView_GetToolTips(lv));
    SetWindowSubclass(lv, list_sub, 1, 0);
    InvalidateRect(lv, NULL, TRUE);
}

/* The status bar has no colors to set: painted here in the dark theme. */
static void paint_statusbar(HWND h)
{
    PAINTSTRUCT ps;
    HDC wdc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, rc.right > 0 ? rc.right : 1, rc.bottom > 0 ? rc.bottom : 1);
    HGDIOBJ ob = SelectObject(dc, bmp), of = select_font_of(dc, h);
    fill(dc, &rc, g_pal->panel);
    RECT top = { 0, 0, rc.right, 1 };
    fill(dc, &top, g_pal->line);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, g_pal->text2);
    int pad = font_height(dc) / 3, n = (int)SendMessageW(h, SB_GETPARTS, 0, 0);
    for (int i = 0; i < n; i++) {
        RECT r;
        int len = LOWORD(SendMessageW(h, SB_GETTEXTLENGTHW, (WPARAM)i, 0));
        if (!SendMessageW(h, SB_GETRECT, (WPARAM)i, (LPARAM)&r)) continue;
        if (i) {
            RECT s = { r.left, r.top + pad, r.left + 1, r.bottom - pad };
            fill(dc, &s, g_pal->frame);
        }
        wchar_t *t = xcalloc((size_t)len + 1, sizeof *t);
        SendMessageW(h, SB_GETTEXTW, (WPARAM)i, (LPARAM)t);
        r.left += pad;
        r.right -= pad;
        DrawTextW(dc, t, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        free(t);
    }
    if ((GetWindowLongPtrW(h, GWL_STYLE) & SBARS_SIZEGRIP) && !IsZoomed(GetParent(h))) {
        int d = pad / 2 > 2 ? pad / 2 : 2;
        for (int y = 0; y < 3; y++)
            for (int x = 0; x <= y; x++) {
                RECT g = { rc.right - 2 * d * (x + 1), rc.bottom - 2 * d * (3 - y), 0, 0 };
                g.right = g.left + d;
                g.bottom = g.top + d;
                fill(dc, &g, g_pal->border);
            }
    }
    BitBlt(wdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, of);
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
    EndPaint(h, &ps);
}

static LRESULT CALLBACK statusbar_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)ref;
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, statusbar_sub, id);
    if (theme_is_dark()) {
        if (m == WM_PAINT) { paint_statusbar(h); return 0; }
        if (m == WM_ERASEBKGND) return 1;
    }
    return DefSubclassProc(h, m, w, l);
}

void theme_statusbar(HWND sb)
{
    if (!sb) return;
    SetWindowSubclass(sb, statusbar_sub, 1, 0);
    InvalidateRect(sb, NULL, TRUE);
}

LRESULT theme_toolbar_draw(NMTBCUSTOMDRAW *cd)
{
    if (!theme_is_dark()) return CDRF_DODEFAULT;
    NMCUSTOMDRAW *n = &cd->nmcd;
    if (n->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
    if (n->dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
    UINT st = n->uItemState;
    int off = (st & (CDIS_DISABLED | CDIS_GRAYED)) != 0;
    if (!off && (st & (CDIS_HOT | CDIS_SELECTED | CDIS_CHECKED))) {
        int down = (st & (CDIS_SELECTED | CDIS_CHECKED)) != 0;
        shape(n->hdc, &n->rc, down ? g_pal->border : g_pal->hot, down ? g_pal->pressed : g_pal->hot, 4);
    }
    cd->clrText = off ? g_pal->disabled : g_pal->text;
    cd->clrTextHighlight = cd->clrText;
    cd->nStringBkMode = TRANSPARENT;
    n->uItemState &= ~(UINT)(CDIS_HOT | CDIS_SELECTED | CDIS_CHECKED);
    return TBCDRF_USECDCOLORS | TBCDRF_NOBACKGROUND | TBCDRF_NOEDGES | TBCDRF_NOOFFSET | TBCDRF_NOMARK |
           TBCDRF_NOETCHEDEFFECT;
}

/* ------------------------------------------------------------------ */
/* dialogs                                                             */
/* ------------------------------------------------------------------ */
#define DIM_PROP L"OpenDownloadAcceleratorDim"
#define DLG_SUB  7

void theme_dim(HWND label) { SetPropW(label, DIM_PROP, (HANDLE)1); }

static int button_type(HWND b) { return (int)(GetWindowLongPtrW(b, GWL_STYLE) & BS_TYPEMASK); }

static int is_check(int type) { return type == BS_AUTOCHECKBOX || type == BS_CHECKBOX; }
static int is_radio(int type) { return type == BS_AUTORADIOBUTTON || type == BS_RADIOBUTTON; }

/* A check box or radio button: Windows gives neither a text color. */
static void draw_check(NMCUSTOMDRAW *cd)
{
    HWND b = cd->hdr.hwndFrom;
    HDC dc = cd->hdc;
    RECT rc = cd->rc;
    int radio = is_radio(button_type(b)), on = SendMessageW(b, BM_GETCHECK, 0, 0) == BST_CHECKED;
    int off = (cd->uItemState & CDIS_DISABLED) != 0, hot = (cd->uItemState & (CDIS_HOT | CDIS_SELECTED)) != 0;
    int saved = SaveDC(dc);
    select_font_of(dc, b);
    fill(dc, &rc, g_pal->dlg);
    int fh = font_height(dc), sz = (fh * 13 / 15) | 1;           /* 13 px at 96 dpi; odd: it has a middle */
    RECT box = { rc.left, rc.top + (rc.bottom - rc.top - sz) / 2, 0, 0 };
    box.right = box.left + sz;
    box.bottom = box.top + sz;
    COLORREF line = off ? g_pal->frame : on ? g_pal->accent : hot ? g_pal->text2 : g_pal->dim;
    shape(dc, &box, line, on && !off ? g_pal->accent : g_pal->edit, radio ? -1 : 2);
    if (on) {
        COLORREF c = off ? g_pal->dim : g_pal->on_bar;
        if (radio) {
            int k = sz / 3;
            RECT dot = { box.left + k, box.top + k, box.right - k, box.bottom - k };
            shape(dc, &dot, c, c, -1);
        } else {
            LOGBRUSH lb = { BS_SOLID, c, 0 };
            HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_SQUARE | PS_JOIN_MITER,
                                    (DWORD)(sz / 8 > 1 ? sz / 8 : 1), &lb, 0, NULL);
            HGDIOBJ op = SelectObject(dc, pen);
            POINT p[3] = { { box.left + sz * 3 / 13, box.top + sz * 6 / 13 },
                           { box.left + sz * 5 / 13, box.top + sz * 8 / 13 },
                           { box.left + sz * 9 / 13, box.top + sz * 4 / 13 } };
            Polyline(dc, p, 3);
            SelectObject(dc, op);
            DeleteObject(pen);
        }
    }
    wchar_t t[300];
    GetWindowTextW(b, t, 300);
    RECT tr = rc;
    tr.left = box.right + fh / 4 + 1;
    UINT fmt = DT_SINGLELINE | DT_VCENTER;
    if (SendMessageW(b, WM_QUERYUISTATE, 0, 0) & UISF_HIDEACCEL) fmt |= DT_HIDEPREFIX;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, off ? g_pal->faint : g_pal->text);
    DrawTextW(dc, t, -1, &tr, fmt);
    if ((cd->uItemState & CDIS_FOCUS) && !(SendMessageW(b, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
        RECT f = tr;
        DrawTextW(dc, t, -1, &f, DT_SINGLELINE | DT_CALCRECT);
        int h = f.bottom - f.top;
        f.top = tr.top + (tr.bottom - tr.top - h) / 2;
        f.bottom = f.top + h;
        InflateRect(&f, 2, 0);
        SetTextColor(dc, g_pal->text);
        SetBkColor(dc, g_pal->dlg);
        DrawFocusRect(dc, &f);
    }
    RestoreDC(dc, saved);
}

static LRESULT CALLBACK group_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)ref;
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, group_sub, id);
    if (m == WM_PAINT && theme_is_dark()) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        HGDIOBJ of = select_font_of(dc, h);
        int fh = font_height(dc);
        RECT rc, f;
        GetClientRect(h, &rc);
        f = rc;
        f.top += fh / 2;
        FrameRect(dc, &f, brush(dc, g_pal->frame));
        wchar_t t[100];
        GetWindowTextW(h, t, 100);
        SetBkColor(dc, g_pal->dlg);                    /* the text interrupts the line */
        SetTextColor(dc, g_pal->text);
        RECT tr = { rc.left + fh / 2, rc.top, rc.right, rc.top + fh + 2 };
        RECT gap = tr;
        DrawTextW(dc, t, -1, &gap, DT_SINGLELINE | DT_CALCRECT);
        InflateRect(&gap, 2, 0);
        fill(dc, &gap, g_pal->dlg);
        DrawTextW(dc, t, -1, &tr, DT_SINGLELINE | DT_HIDEPREFIX);
        SelectObject(dc, of);
        EndPaint(h, &ps);
        return 0;
    }
    return DefSubclassProc(h, m, w, l);
}

/* The up/down arrows next to a number: no dark version in Windows. */
static LRESULT CALLBACK spin_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)ref;
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, spin_sub, id);
    if (m == WM_ERASEBKGND && theme_is_dark()) return 1;
    if (m == WM_PAINT && theme_is_dark()) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        POINT pt;
        GetClientRect(h, &rc);
        GetCursorPos(&pt);
        ScreenToClient(h, &pt);
        int mid = (rc.top + rc.bottom) / 2, cx = (rc.left + rc.right) / 2, k = (rc.bottom - rc.top) / 8;
        if (k < 2) k = 2;
        for (int up = 1; up >= 0; up--) {
            RECT r = { rc.left, up ? rc.top : mid, rc.right, up ? mid : rc.bottom };
            int hot = PtInRect(&r, pt), down = hot && GetCapture() == h;
            shape(dc, &r, g_pal->border, down ? g_pal->border : hot ? g_pal->pressed : g_pal->edit, 0);
            int cy = (r.top + r.bottom) / 2;
            for (int i = 0; i < k; i++) {                    /* a small triangle, line by line */
                int y = up ? cy - k / 2 + i : cy + (k - 1) / 2 - i;
                RECT t = { cx - i - 1, y, cx + i, y + 1 };
                fill(dc, &t, IsWindowEnabled(h) ? g_pal->text : g_pal->faint);
            }
        }
        EndPaint(h, &ps);
        return 0;
    }
    return DefSubclassProc(h, m, w, l);
}

/* A multi-line box: its dark theme has dark scroll bars but a white border. */
static LRESULT CALLBACK edit_sub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)ref;
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, edit_sub, id);
    LRESULT r = DefSubclassProc(h, m, w, l);
    if (m == WM_NCPAINT && theme_is_dark()) {
        RECT rc, c;
        GetWindowRect(h, &rc);
        GetClientRect(h, &c);
        MapWindowPoints(h, NULL, (POINT *)&c, 2);
        int edge = c.top - rc.top;
        OffsetRect(&rc, -rc.left, -rc.top);
        HDC dc = GetWindowDC(h);
        int ro = (GetWindowLongPtrW(h, GWL_STYLE) & ES_READONLY) != 0;
        for (int i = 0; i < edge; i++) {
            COLORREF col = i ? (ro ? g_pal->base : g_pal->edit) : GetFocus() == h && !ro ? g_pal->link : g_pal->border;
            FrameRect(dc, &rc, theme_brush(col));
            InflateRect(&rc, -1, -1);
        }
        ReleaseDC(h, dc);
    }
    return r;
}

static LRESULT CALLBACK dialog_sub(HWND d, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)ref;
    HDC dc = (HDC)w;
    int dark = theme_is_dark();
    switch (m) {
    case WM_NCDESTROY:
        RemoveWindowSubclass(d, dialog_sub, id);
        break;
    case WM_CTLCOLORDLG:
        if (dark) return (LRESULT)theme_brush(g_pal->dlg);
        break;
    case WM_CTLCOLORSTATIC:                            /* also read-only edit boxes */
    case WM_CTLCOLORBTN: {
        HWND c = (HWND)l;
        int dim = GetPropW(c, DIM_PROP) != NULL;
        if (!dark && !dim) break;
        wchar_t cls[16] = L"";
        GetClassNameW(c, cls, 16);
        int link = !_wcsicmp(cls, WC_LINK);
        SetTextColor(dc, dim ? g_pal->dim : link ? g_pal->link : g_pal->text);
        SetBkMode(dc, TRANSPARENT);
        if (!dark) return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        COLORREF bg = _wcsicmp(cls, L"Edit") ? g_pal->dlg : g_pal->base;
        SetBkColor(dc, bg);
        return (LRESULT)theme_brush(bg);
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        if (!dark) break;
        SetTextColor(dc, g_pal->text);
        SetBkColor(dc, g_pal->edit);
        return (LRESULT)theme_brush(g_pal->edit);
    case WM_NOTIFY: {
        NMCUSTOMDRAW *cd = (NMCUSTOMDRAW *)l;
        if (!dark || cd->hdr.code != NM_CUSTOMDRAW) break;
        wchar_t cls[16] = L"";
        GetClassNameW(cd->hdr.hwndFrom, cls, 16);
        if (_wcsicmp(cls, L"Button")) break;
        int type = button_type(cd->hdr.hwndFrom);
        if (!is_check(type) && !is_radio(type)) break;
        draw_check(cd);                                /* the first stage (CDDS_PREERASE) is also the last */
        return CDRF_SKIPDEFAULT;
    }
    default:
        break;
    }
    return DefSubclassProc(d, m, w, l);
}

static BOOL CALLBACK theme_child(HWND c, LPARAM l)
{
    (void)l;
    wchar_t cls[32] = L"";
    GetClassNameW(c, cls, 32);
    if (!_wcsicmp(cls, L"Button") && button_type(c) == BS_GROUPBOX) SetWindowSubclass(c, group_sub, 1, 0);
    if (!_wcsicmp(cls, UPDOWN_CLASSW)) SetWindowSubclass(c, spin_sub, 1, 0);
    if (!_wcsicmp(cls, L"Edit") && (GetWindowLongPtrW(c, GWL_STYLE) & ES_MULTILINE)) SetWindowSubclass(c, edit_sub, 1, 0);
    if (_wcsicmp(cls, L"Static")) theme_control(c);
    return TRUE;
}

void theme_dialog(HWND d)
{
    SetWindowSubclass(d, dialog_sub, DLG_SUB, 0);
    theme_frame(d);
    EnumChildWindows(d, theme_child, 0);
    RedrawWindow(d, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

static BOOL CALLBACK retheme_dialog(HWND h, LPARAM l)
{
    (void)l;
    DWORD_PTR ref;
    if (GetWindowSubclass(h, dialog_sub, DLG_SUB, &ref)) theme_dialog(h);
    return TRUE;
}

void theme_open_dialogs(void) { EnumThreadWindows(GetCurrentThreadId(), retheme_dialog, 0); }

/* ------------------------------------------------------------------ */
/* message box                                                         */
/* ------------------------------------------------------------------ */
typedef struct {
    const wchar_t *text, *title;
    UINT  flags, dpi;
    HFONT font;
} msgreq;

#define MSG_TEXT_ID 0xFFFF                             /* as in Windows' own message box */

static INT_PTR CALLBACK message_proc(HWND d, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_INITDIALOG) {
        const msgreq *q = (const msgreq *)l;
        SetWindowLongPtrW(d, DWLP_USER, (LONG_PTR)(q->flags & MB_TYPEMASK));
        SetWindowTextW(d, q->title);
#define P(x) MulDiv(x, (int)q->dpi, 96)
        static const struct { UINT type; int id[2]; const wchar_t *name[2]; } SETS[] = {
            { MB_OK,       { IDOK, 0 },         { L"OK", NULL } },
            { MB_OKCANCEL, { IDOK, IDCANCEL },  { L"OK", L"Cancel" } },
            { MB_YESNO,    { IDYES, IDNO },     { L"&Yes", L"&No" } },
        };
        int s = 0;
        for (int i = 0; i < 3; i++) if (SETS[i].type == (q->flags & MB_TYPEMASK)) s = i;
        int nb = SETS[s].id[1] ? 2 : 1, bw = P(88), bh = P(26), gap = P(8), pad = P(20), isz = P(32);

        const wchar_t *icon = NULL;
        switch (q->flags & MB_ICONMASK) {
        case MB_ICONINFORMATION: icon = IDI_INFORMATION; break;
        case MB_ICONWARNING:     icon = IDI_WARNING; break;
        case MB_ICONERROR:       icon = IDI_ERROR; break;
        case MB_ICONQUESTION:    icon = IDI_QUESTION; break;
        default: break;
        }
        int tx = icon ? pad + isz + P(12) : pad;
        HDC dc = GetDC(d);
        HGDIOBJ of = SelectObject(dc, q->font);
        RECT tr = { 0, 0, P(400), 0 };
        DrawTextW(dc, q->text, -1, &tr, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
        SelectObject(dc, of);
        ReleaseDC(d, dc);
        int buttons = nb * bw + (nb - 1) * gap, cw = tx + tr.right + pad;
        if (cw < buttons + 2 * pad) cw = buttons + 2 * pad;
        int body = icon && tr.bottom < isz ? isz : tr.bottom, by = pad + body + pad;
        if (icon) {
            HWND ic = CreateWindowExW(0, L"STATIC", NULL, WS_CHILD | WS_VISIBLE | SS_ICON | SS_REALSIZECONTROL,
                                      pad, pad, isz, isz, d, (HMENU)(INT_PTR)20, NULL, NULL);
            SendMessageW(ic, STM_SETICON, (WPARAM)LoadImageW(NULL, icon, IMAGE_ICON, 0, 0, LR_SHARED | LR_DEFAULTSIZE), 0);
        }
        HWND t = CreateWindowExW(0, L"STATIC", q->text, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_EDITCONTROL,
                                 tx, pad + (body - tr.bottom) / 2, tr.right + 2, tr.bottom, d,
                                 (HMENU)(INT_PTR)MSG_TEXT_ID, NULL, NULL);
        SendMessageW(t, WM_SETFONT, (WPARAM)q->font, FALSE);
        int def = nb == 2 && (q->flags & MB_DEFMASK) == MB_DEFBUTTON2;
        HWND focus = NULL;
        for (int i = 0; i < nb; i++) {
            HWND b = CreateWindowExW(0, L"BUTTON", SETS[s].name[i],
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | (i == def ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON),
                                     cw - pad - buttons + i * (bw + gap), by, bw, bh, d,
                                     (HMENU)(INT_PTR)SETS[s].id[i], NULL, NULL);
            SendMessageW(b, WM_SETFONT, (WPARAM)q->font, FALSE);
            if (i == def) focus = b;
        }
        SendMessageW(d, DM_SETDEFID, (WPARAM)SETS[s].id[def], 0);
        if (SETS[s].type == MB_YESNO)                  /* a question to answer: no way around it */
            EnableMenuItem(GetSystemMenu(d, FALSE), SC_CLOSE, MF_BYCOMMAND | MF_GRAYED);

        RECT wr = { 0, 0, cw, by + bh + P(14) }, o;
        AdjustWindowRectEx(&wr, (DWORD)GetWindowLongPtrW(d, GWL_STYLE), FALSE, (DWORD)GetWindowLongPtrW(d, GWL_EXSTYLE));
        int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
        HWND owner = GetWindow(d, GW_OWNER);
        MONITORINFO mi;
        memset(&mi, 0, sizeof mi);
        mi.cbSize = sizeof mi;
        GetMonitorInfoW(MonitorFromWindow(owner ? owner : d, MONITOR_DEFAULTTONEAREST), &mi);
        if (!owner || !IsWindowVisible(owner) || IsIconic(owner) || !GetWindowRect(owner, &o)) o = mi.rcWork;
        int x = (o.left + o.right - ww) / 2, y = (o.top + o.bottom - wh) / 2;
        if (x + ww > mi.rcWork.right) x = mi.rcWork.right - ww;
        if (y + wh > mi.rcWork.bottom) y = mi.rcWork.bottom - wh;
        if (x < mi.rcWork.left) x = mi.rcWork.left;
        if (y < mi.rcWork.top) y = mi.rcWork.top;
        SetWindowPos(d, NULL, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
#undef P
        theme_dialog(d);
        MessageBeep(q->flags & MB_ICONMASK);
        SetFocus(focus);
        return FALSE;
    }
    if (m == WM_COMMAND) {
        UINT type = (UINT)GetWindowLongPtrW(d, DWLP_USER);
        int id = LOWORD(w);
        if (id == IDCANCEL && type == MB_OK) id = IDOK;           /* Esc, the close button */
        if (id == IDOK || id == IDYES || id == IDNO || (id == IDCANCEL && type == MB_OKCANCEL)) EndDialog(d, id);
        return TRUE;
    }
    return FALSE;
}

int theme_message(HWND owner, const wchar_t *text, const wchar_t *title, UINT flags, HFONT font, UINT dpi)
{
    if (!theme_is_dark()) return MessageBoxW(owner, text, title, flags);
    /* an empty dialog; message_proc fills it */
    struct { DLGTEMPLATE t; WORD menu, cls, title; } tpl;
    memset(&tpl, 0, sizeof tpl);
    tpl.t.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
    tpl.t.dwExtendedStyle = WS_EX_DLGMODALFRAME;                  /* no icon in the title bar */
    msgreq q = { text, title, flags, dpi, font };
    INT_PTR r = DialogBoxIndirectParamW(GetModuleHandleW(NULL), &tpl.t, owner, message_proc, (LPARAM)&q);
    return r > 0 ? (int)r : MessageBoxW(owner, text, title, flags);
}
