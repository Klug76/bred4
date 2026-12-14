#include "win_main_internal.h"
#include "win_chrome.h"
#include "res_ids.h"
#include <shlwapi.h>

/* Toolbar: bred3's 24px icon strip. Buttons are autosized to the image
 * plus TB_ICON_PAD on every side (4px at 96 dpi -> 32x32), which centers
 * the image vertically as well. The bitmap is rebuilt for the current
 * DPI by a nearest-neighbour stretch, which keeps the palette's
 * COLOR_BTNFACE background exact so the toolbar's colour-key mask stays
 * clean. */

#define TB_ICON_PAD    4   /* per side at 96 dpi */
#define TB_LEFT_INSET  6   /* first button offset at 96 dpi */
#define TB_BTN         (TBSTYLE_BUTTON | TBSTYLE_AUTOSIZE)
#define TB_BTN_CHECK   (TB_BTN | TBSTYLE_CHECK)

static HIMAGELIST s_imagelist; /* owned until the toolbar is destroyed */
static uint32_t s_bits;        /* last applied enabled-button mask */
static bool     s_state_valid;
static bool     s_wrap;
static bool     s_can_paste;

enum {
    TB_BIT_SAVE  = 1u << 0,
    TB_BIT_UNDO  = 1u << 1,
    TB_BIT_REDO  = 1u << 2,
    TB_BIT_CUT   = 1u << 3,
    TB_BIT_COPY  = 1u << 4,
    TB_BIT_PASTE = 1u << 5,
    TB_BIT_FIND  = 1u << 6,
    TB_BIT_REPLACE = 1u << 7,
};

/* iBitmap indices into tools24.bmp (bred3 order). Buttons carry no text:
 * TBN_GETINFOTIP supplies the tooltips (see win_toolbar_tip). */
static const TBBUTTON k_buttons[] = {
    { .iBitmap = 0, .idCommand = IDM_FILE_NEW, .fsState = TBSTATE_ENABLED,
      .fsStyle = TB_BTN, .iString = -1 },
    { .iBitmap = 1, .idCommand = IDM_FILE_OPEN, .fsState = TBSTATE_ENABLED,
      .fsStyle = TB_BTN | TBSTYLE_DROPDOWN, .iString = -1 },
    { .iBitmap = 2, .idCommand = IDM_FILE_SAVE, .fsState = TBSTATE_ENABLED,
      .fsStyle = TB_BTN, .iString = -1 },
    { .fsStyle = TBSTYLE_SEP, .iString = -1 },
    { .iBitmap = 5, .idCommand = IDM_EDIT_UNDO, .fsState = TBSTATE_ENABLED,
      .fsStyle = TB_BTN, .iString = -1 },
    { .iBitmap = 6, .idCommand = IDM_EDIT_REDO, .fsState = TBSTATE_ENABLED,
      .fsStyle = TB_BTN, .iString = -1 },
    { .fsStyle = TBSTYLE_SEP, .iString = -1 },
    { .iBitmap = 8, .idCommand = IDM_EDIT_CUT, .fsState = TBSTATE_ENABLED,
      .fsStyle = TB_BTN, .iString = -1 },
    { .iBitmap = 3, .idCommand = IDM_EDIT_COPY, .fsState = TBSTATE_ENABLED,
      .fsStyle = TB_BTN, .iString = -1 },
    { .iBitmap = 4, .idCommand = IDM_EDIT_PASTE, .fsState = TBSTATE_ENABLED,
      .fsStyle = TB_BTN, .iString = -1 },
    { .fsStyle = TBSTYLE_SEP, .iString = -1 },
    { .iBitmap = 9, .idCommand = IDM_SEARCH_FIND, .fsState = TBSTATE_ENABLED,
      .fsStyle = TB_BTN, .iString = -1 },
    { .iBitmap = 10, .idCommand = IDM_SEARCH_REPLACE,
      .fsState = TBSTATE_ENABLED, .fsStyle = TB_BTN, .iString = -1 },
    { .fsStyle = TBSTYLE_SEP, .iString = -1 },
    { .iBitmap = 11, .idCommand = IDM_VIEW_WRAP, .fsState = TBSTATE_ENABLED,
      .fsStyle = TB_BTN_CHECK, .iString = -1 },
    { .iBitmap = 12, .idCommand = IDM_VIEW_SYNTAX, .fsState = TBSTATE_ENABLED,
      .fsStyle = TB_BTN | TBSTYLE_DROPDOWN, .iString = -1 },
};

static const struct { int cmd; const WCHAR *tip; } k_tips[] = {
    { IDM_FILE_NEW,      L"New" },
    { IDM_FILE_OPEN,     L"Open" },
    { IDM_FILE_SAVE,     L"Save" },
    { IDM_EDIT_UNDO,     L"Undo" },
    { IDM_EDIT_REDO,     L"Redo" },
    { IDM_EDIT_CUT,      L"Cut" },
    { IDM_EDIT_COPY,     L"Copy" },
    { IDM_EDIT_PASTE,    L"Paste" },
    { IDM_SEARCH_FIND,   L"Find" },
    { IDM_SEARCH_REPLACE, L"Replace" },
    { IDM_VIEW_WRAP,     L"Word Wrap" },
    { IDM_VIEW_SYNTAX,   L"Syntax" },
};

static void syntax_tip(WCHAR *out, int cap)
{
    const char *name = g_session.meta.lang;
    const char *display = "Auto";
    if (name[0]) {
        if (strcmp(name, "none") == 0) display = "Off";
        else {
            BrdLang lang = brd_lang_from_name(name);
            display = lang == BRD_LANG_NONE ? "Auto"
                                            : brd_lang_display_name(lang);
        }
    }
    WCHAR wide[64];
    if (!MultiByteToWideChar(CP_UTF8, 0, display, -1, wide,
                             (int)(sizeof wide / sizeof wide[0])))
        return;
    swprintf(out, (size_t)cap, L"Syntax: %ls", wide);
}

void win_toolbar_tip(int cmd, WCHAR *out, int cap)
{
    if (!out || cap <= 0) return;
    out[0] = 0;
    if (cmd == IDM_VIEW_SYNTAX) {
        syntax_tip(out, cap);
        return;
    }
    for (size_t i = 0; i < sizeof(k_tips) / sizeof(k_tips[0]); i++) {
        if (k_tips[i].cmd != cmd) continue;
        wcsncpy(out, k_tips[i].tip, (size_t)cap - 1);
        out[cap - 1] = 0;
        return;
    }
}

static unsigned ref_luminance(COLORREF c)
{
    return (GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114)
        / 1000;
}

/* The toolbar follows the system palette in high contrast, so a dark
 * contrast scheme needs the same lightness flip as the dark theme. */
static bool toolbar_bg_is_dark(void)
{
    return ref_luminance(GetSysColor(COLOR_BTNFACE)) < 128;
}

static bool strip_needs_recolor(void)
{
    return win_chrome_is_dark() || toolbar_bg_is_dark();
}

/* The strip is drawn for a light background. Face pixels keep the
 * transparency key; glyph pixels invert their HSL lightness so dark art
 * turns light with the hue and shading intact. The key is the button
 * face colour, which LR_LOADMAP3DCOLORS bakes into the loaded strip; under
 * a dark system palette it is not light enough for the luminance test to
 * spare it. */
static void recolor_strip_for_dark(HBITMAP bmp, int w, int h)
{
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    size_t n = (size_t)w * (size_t)h;
    DWORD *px = malloc(n * sizeof *px);
    if (!px) return;
    HDC dc = GetDC(NULL);
    if (!dc) {
        free(px);
        return;
    }
    COLORREF key = GetSysColor(COLOR_BTNFACE);
    if (GetDIBits(dc, bmp, 0, h, px, &bi, DIB_RGB_COLORS) == h) {
        for (size_t i = 0; i < n; i++) {
            COLORREF c = px[i];
            if (c == key) continue;
            if (ref_luminance(c) >= 200) continue;
            WORD hue, lightness, saturation;
            ColorRGBToHLS(c, &hue, &lightness, &saturation);
            px[i] = ColorHLSToRGB(hue, (WORD)(255 - lightness), saturation);
        }
        SetDIBits(dc, bmp, 0, h, px, &bi, DIB_RGB_COLORS);
    }
    ReleaseDC(NULL, dc);
    free(px);
}

static HBITMAP load_toolbar_bitmap(HINSTANCE inst, UINT dpi, int *out_icon,
                                   int *out_count)
{
    HBITMAP src = (HBITMAP)LoadImageW(inst, MAKEINTRESOURCEW(IDB_TOOLBAR24),
                                      IMAGE_BITMAP, 0, 0,
                                      LR_DEFAULTSIZE | LR_LOADMAP3DCOLORS);
    if (!src) {
        win_log(WIN_LOG_ERROR, "toolbar: bitmap load failed (err %lu)",
                GetLastError());
        return NULL;
    }

    BITMAP bm;
    if (!GetObjectW(src, (int)sizeof bm, &bm)
        || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        DeleteObject(src);
        return NULL;
    }

    int icon  = bm.bmHeight;
    int count = bm.bmWidth / bm.bmHeight;
    if (count < 1) count = 1;

    int scaled = MulDiv(icon, (int)dpi, 96);
    if (scaled < icon) scaled = icon;

    /* TB_ADDBITMAP splits the returned strip using this size, so it must
     * describe the stretched bitmap, not the source. */
    *out_icon = scaled;
    *out_count = count;
    if (scaled == icon) {
        if (strip_needs_recolor())
            recolor_strip_for_dark(src, bm.bmWidth, bm.bmHeight);
        return src;
    }

    HDC screen = GetDC(NULL);
    if (!screen) {
        DeleteObject(src);
        return NULL;
    }

    /* A plain DDB, not a 32bpp DIB: TB_ADDBITMAP uses the button-face
     * colour as the transparency key, so the bitmap must not carry an
     * alpha channel (zeros would be read as fully transparent). */
    HBITMAP dst = CreateCompatibleBitmap(screen, count * scaled, scaled);
    HDC mem = CreateCompatibleDC(screen);
    HDC src_dc = CreateCompatibleDC(screen);
    bool ok = dst && mem && src_dc;
    if (ok) {
        HGDIOBJ old_dst = SelectObject(mem, dst);
        HGDIOBJ old_src = SelectObject(src_dc, src);
        SetStretchBltMode(mem, COLORONCOLOR);
        ok = StretchBlt(mem, 0, 0, count * scaled, scaled,
                        src_dc, 0, 0, bm.bmWidth, bm.bmHeight,
                        SRCCOPY) != 0;
        SelectObject(mem, old_dst);
        SelectObject(src_dc, old_src);
    }
    if (mem) DeleteDC(mem);
    if (src_dc) DeleteDC(src_dc);
    ReleaseDC(NULL, screen);
    DeleteObject(src);
    if (!ok) {
        if (dst) DeleteObject(dst);
        return NULL;
    }
    if (strip_needs_recolor())
        recolor_strip_for_dark(dst, count * scaled, scaled);
    return dst;
}

static void toolbar_enable(int cmd, bool on)
{
    SendMessageW(g_toolbar, TB_ENABLEBUTTON, (WPARAM)cmd,
                 (LPARAM)MAKELONG(on ? 1 : 0, 0));
}

void win_toolbar_update_state(void)
{
    if (!g_toolbar || !IsWindow(g_toolbar)) return;

    BrdDoc *doc = g_session.doc;
    uint32_t bits = 0;
    if (win_session_save_enabled(&g_session)) bits |= TB_BIT_SAVE;
    if (doc && brd_doc_can_undo(doc)) bits |= TB_BIT_UNDO;
    if (doc && brd_doc_can_redo(doc)) bits |= TB_BIT_REDO;
    if (doc && g_active_pane && win_edit_can_copy(g_active_pane))
        bits |= TB_BIT_CUT | TB_BIT_COPY;
    if (doc && s_can_paste) bits |= TB_BIT_PASTE;
    if (win_session_has_text(&g_session))
        bits |= TB_BIT_FIND | TB_BIT_REPLACE;
    bool wrap = g_ui.wrap;

    static const struct { uint32_t bit; int cmd; } buttons[] = {
        { TB_BIT_SAVE,  IDM_FILE_SAVE },
        { TB_BIT_UNDO,  IDM_EDIT_UNDO },
        { TB_BIT_REDO,  IDM_EDIT_REDO },
        { TB_BIT_CUT,   IDM_EDIT_CUT },
        { TB_BIT_COPY,  IDM_EDIT_COPY },
        { TB_BIT_PASTE, IDM_EDIT_PASTE },
        { TB_BIT_FIND,  IDM_SEARCH_FIND },
        { TB_BIT_REPLACE, IDM_SEARCH_REPLACE },
    };
    for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        bool was = s_state_valid && (s_bits & buttons[i].bit) != 0;
        bool now = (bits & buttons[i].bit) != 0;
        if (!s_state_valid || was != now)
            toolbar_enable(buttons[i].cmd, now);
    }
    if (!s_state_valid || wrap != s_wrap) {
        SendMessageW(g_toolbar, TB_CHECKBUTTON, (WPARAM)IDM_VIEW_WRAP,
                     (LPARAM)MAKELONG(wrap ? 1 : 0, 0));
        s_wrap = wrap;
    }
    s_bits = bits;
    s_state_valid = true;
}

void win_toolbar_refresh_clipboard(void)
{
    s_can_paste = win_edit_can_paste(g_active_pane);
    win_toolbar_update_state();
}

static HIMAGELIST build_image_list(HINSTANCE inst, UINT dpi, int *out_icon)
{
    int icon = 0, count = 0;
    HBITMAP bmp = load_toolbar_bitmap(inst, dpi, &icon, &count);
    if (!bmp) return NULL;
    HIMAGELIST iml = ImageList_Create(icon, icon, ILC_COLOR24 | ILC_MASK,
                                      count, 0);
    if (!iml || ImageList_AddMasked(iml, bmp,
                                    GetSysColor(COLOR_BTNFACE)) < 0) {
        if (iml) ImageList_Destroy(iml);
        DeleteObject(bmp);
        return NULL;
    }
    DeleteObject(bmp);
    *out_icon = icon;
    return iml;
}

static void apply_toolbar_metrics(HWND tb, UINT dpi, int icon)
{
    int pad = MulDiv(TB_ICON_PAD, (int)dpi, 96);
    int btn = icon + 2 * pad;
    SendMessageW(tb, TB_SETINDENT,
                 (WPARAM)MulDiv(TB_LEFT_INSET, (int)dpi, 96), 0);
    SendMessageW(tb, TB_SETBITMAPSIZE, 0, (LPARAM)MAKELONG(icon, icon));
    SendMessageW(tb, TB_SETBUTTONSIZE, 0, (LPARAM)MAKELONG(btn, btn));
    SendMessageW(tb, TB_SETPADDING, 0, (LPARAM)MAKELONG(pad, pad));
}

static HIMAGELIST install_image_list(HWND tb, HINSTANCE inst, UINT dpi)
{
    int icon = 0;
    HIMAGELIST iml = build_image_list(inst, dpi, &icon);
    if (!iml) {
        win_log(WIN_LOG_ERROR, "toolbar: image list failed");
        return NULL;
    }
    SendMessageW(tb, TB_SETIMAGELIST, 0, (LPARAM)iml);
    apply_toolbar_metrics(tb, dpi, icon);
    if (s_imagelist) ImageList_Destroy(s_imagelist);
    s_imagelist = iml;
    return iml;
}

HWND win_toolbar_create(HWND parent, HINSTANCE inst, UINT dpi)
{
    HWND tb = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL,
        WS_CHILD | WS_VISIBLE | TBSTYLE_FLAT | TBSTYLE_TOOLTIPS
            | CCS_NODIVIDER,
        0, 0, 0, 0, parent, NULL, inst, NULL);
    if (!tb) {
        win_log(WIN_LOG_ERROR, "toolbar: create failed (err %lu)",
                GetLastError());
        return NULL;
    }
    SendMessageW(tb, TB_BUTTONSTRUCTSIZE, (WPARAM)sizeof(TBBUTTON), 0);
    SendMessageW(tb, TB_SETEXTENDEDSTYLE, 0,
                 (LPARAM)TBSTYLE_EX_DRAWDDARROWS);

    s_state_valid = false;
    s_bits = 0;
    s_wrap = false;
    if (!install_image_list(tb, inst, dpi)) {
        DestroyWindow(tb);
        return NULL;
    }
    SendMessageW(tb, TB_ADDBUTTONS,
                 (WPARAM)(sizeof(k_buttons) / sizeof(k_buttons[0])),
                 (LPARAM)k_buttons);
    return tb;
}

void win_toolbar_set_dpi(UINT dpi)
{
    if (!g_main) return;

    if (!g_toolbar || !IsWindow(g_toolbar)) {
        g_toolbar = win_toolbar_create(g_main, g_inst, dpi);
        win_toolbar_refresh_clipboard();
        return;
    }
    if (!install_image_list(g_toolbar, g_inst, dpi)) {
        win_toolbar_refresh_clipboard();
        return;
    }
    s_state_valid = false;
    s_bits = 0;
    win_toolbar_refresh_clipboard();
    InvalidateRect(g_toolbar, NULL, TRUE);
}

void win_toolbar_destroy(void)
{
    if (s_imagelist) {
        ImageList_Destroy(s_imagelist);
        s_imagelist = NULL;
    }
    s_state_valid = false;
    s_bits = 0;
}
