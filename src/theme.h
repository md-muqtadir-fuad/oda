/* Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only */
/*
 * Open Download Accelerator window - dark and light theme (#20).
 *
 * Windows draws menus, scroll bars, push buttons, boxes and the title bar
 * dark itself (Windows 10 1809+; older versions keep them light). What it
 * cannot color - check boxes, group boxes, the status bar, message boxes -
 * is drawn in theme.c. In the light theme everything is left to Windows.
 */
#ifndef THEME_H
#define THEME_H

#include <windows.h>
#include <commctrl.h>

enum { THEME_DARK, THEME_LIGHT, THEME_SYSTEM, THEME_COUNT };   /* THEME_SYSTEM: the same as Windows */

typedef struct {
    /* text on `base` and `panel` */
    COLORREF text, text2, dim, faint;
    COLORREF run_text, ok_text, warn_text, err_text;
    /* surfaces */
    COLORREF base, panel, line, frame, sel;
    /* progress bars: background, fills, text on a fill */
    COLORREF track, blue, green, amber, red, gray, on_bar;
    /* toolbar buttons (dark only) and disabled glyphs */
    COLORREF hot, pressed, disabled;
    /* dialogs (dark only) */
    COLORREF dlg, edit, border, accent, link;
} ul_palette;

extern const ul_palette *g_pal;          /* the colors in use */

int  theme_is_dark(void);
int  theme_taskbar_is_dark(void);        /* Windows' own setting, whatever theme the window has */
/* Choose a theme. Returns 1 if the look changed: re-apply it to every
   window with the functions below. Also for "Windows' own setting changed". */
int  theme_select(int mode);

void theme_frame(HWND top);              /* title bar */
void theme_control(HWND ctl);            /* scroll bars, tool tips, standard controls */
void theme_list(HWND lv);                /* a list view and its header */
void theme_statusbar(HWND sb);
void theme_dialog(HWND d);               /* a dialog and everything in it: call in WM_INITDIALOG */
void theme_dim(HWND label);              /* a label in a themed dialog: quieter text */
HBRUSH theme_brush(COLORREF c);          /* to answer WM_CTLCOLOR* with; never deleted */
void theme_open_dialogs(void);           /* themed dialogs that are open now */
LRESULT theme_toolbar_draw(NMTBCUSTOMDRAW *cd);   /* the answer to a toolbar's NM_CUSTOMDRAW */

/* MessageBoxW in the current theme (MB_OK, MB_OKCANCEL and MB_YESNO) */
int  theme_message(HWND owner, const wchar_t *text, const wchar_t *title, UINT flags, HFONT font, UINT dpi);

#endif
