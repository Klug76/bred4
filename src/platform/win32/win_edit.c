#include <windows.h>
#include "win_edit.h"
#include "win_log.h"
#include "render/win_edit_renderer.h"
#include "core/brd_grid.h"
#include "core/brd_wtf8.h"
#include <stdlib.h>

#define EDIT_WND_CLASS  L"Bred4EditCtrl"
#define WHEEL_CELLS     3
#define WHEEL_LINES     3

typedef struct {
    const EditRendererVtbl *vt;
    EditRenderer           *renderer;
    BrdView                 view;
    HWND                    self;
} EditState;

static UINT window_dpi(HWND wnd)
{
    HDC dc = GetDC(wnd);
    UINT dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(wnd, dc);
    return dpi ? dpi : 96;
}

static void clamp_scroll(EditState *st)
{
    BrdView *v = &st->view;
    if (!v->doc || !st->renderer) return;

    float cw, lh, pad_l, pad_t, pad_r;
    st->vt->get_geometry(st->renderer, v->doc,
                         &cw, &lh, &pad_l, &pad_t, &pad_r);

    RECT rc;
    GetClientRect(st->self, &rc);
    float area_w = (float)rc.right - pad_l - pad_r;
    int32_t vp_cells = area_w > 0.0f && cw > 0.0f
        ? (int32_t)(area_w / cw) + 1 : 1;

    int32_t max_h = (int32_t)v->doc->max_cells - vp_cells;
    if (max_h < 0) max_h = 0;
    if (v->h_scroll < 0) v->h_scroll = 0;
    if (v->h_scroll > max_h) v->h_scroll = max_h;

    int32_t vp_rows = lh > 0.0f
        ? (int32_t)(((float)rc.bottom - pad_t) / lh) : 1;
    if (vp_rows < 1) vp_rows = 1;
    int32_t max_v = v->doc->line_count - vp_rows;
    if (max_v < 0) max_v = 0;
    if (v->v_scroll < 0) v->v_scroll = 0;
    if (v->v_scroll > max_v) v->v_scroll = max_v;
}

static void scroll_delta(EditState *st, int32_t rows, int32_t cells)
{
    st->view.v_scroll += rows;
    st->view.h_scroll += cells;
    clamp_scroll(st);
    InvalidateRect(st->self, NULL, FALSE);
}

static LRESULT CALLBACK edit_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    EditState *st = (EditState *)GetWindowLongPtrW(wnd, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE:
        st = (EditState *)calloc(1, sizeof(EditState));
        if (!st) return FALSE;
        st->vt   = win_edit_renderer_d2d();
        st->self = wnd;
#ifdef _DEBUG
        st->view.show_invisibles = true;
#endif
        SetWindowLongPtrW(wnd, GWLP_USERDATA, (LONG_PTR)st);
        return TRUE;

    case WM_NCDESTROY:
        if (st) {
            if (st->renderer) st->vt->destroy(st->renderer);
            free(st);
        }
        SetWindowLongPtrW(wnd, GWLP_USERDATA, 0);
        return 0;

    case WM_CREATE:
        st->renderer = st->vt->create(wnd, window_dpi(wnd));
        return st->renderer ? 0 : -1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(wnd, &ps);
        if (st->renderer && st->view.doc)
            st->vt->draw(st->renderer, wnd, &st->view);
        EndPaint(wnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE:
        if (st->renderer)
            st->vt->resize(st->renderer, LOWORD(lp), HIWORD(lp));
        clamp_scroll(st);
        InvalidateRect(wnd, NULL, FALSE);
        return 0;

    case WM_MOUSEWHEEL: {
        if (!st->view.doc) break;
        int steps = (int)(short)HIWORD(wp) / WHEEL_DELTA;
        if (GetKeyState(VK_CONTROL) < 0) {
            if (steps && st->renderer) {
                st->vt->set_zoom(st->renderer, steps);
                clamp_scroll(st);
                InvalidateRect(wnd, NULL, FALSE);
            }
            return 0;
        }
        if ((wp & MK_SHIFT) != 0)
            scroll_delta(st, 0, -steps * WHEEL_CELLS);
        else
            scroll_delta(st, -steps * WHEEL_LINES, 0);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        if (!st->view.doc || !st->renderer) break;
        SetFocus(wnd);

        float cw, lh, pad_l, pad_t, pad_r;
        st->vt->get_geometry(st->renderer, st->view.doc,
                             &cw, &lh, &pad_l, &pad_t, &pad_r);
        int x = (int)(short)LOWORD(lp);
        int y = (int)(short)HIWORD(lp);

        int row = st->view.v_scroll
                + (int)(((float)y - pad_t) / lh);
        if (row < 0) row = 0;
        if (row >= st->view.doc->line_count)
            row = st->view.doc->line_count - 1;

        st->view.caret_row = row;
        st->view.caret_col = st->vt->pixel_to_col(st->renderer, &st->view,
                                                  row, (float)x);
        win_log(WIN_LOG_DEBUG, "click: y=%d x=%d -> row=%d col=%d",
                y, x, row, st->view.caret_col);
        InvalidateRect(wnd, NULL, FALSE);
        SendMessageW(GetParent(wnd), BRED4WM_CARET, 0, 0);
        return 0;
    }

    case WM_KEYDOWN:
        if (wp == '8' && GetKeyState(VK_CONTROL) < 0
                      && GetKeyState(VK_SHIFT) < 0) {
            st->view.show_invisibles = !st->view.show_invisibles;
            InvalidateRect(wnd, NULL, FALSE);
            win_log(WIN_LOG_INFO, "invisibles: %d",
                    st->view.show_invisibles);
            return 0;
        }
        break;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

BOOL win_edit_register(HINSTANCE inst)
{
    WNDCLASSEXW wc = { 0 };
    wc.cbSize      = sizeof(wc);
    wc.style        = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc  = edit_proc;
    wc.hInstance    = inst;
    wc.hCursor      = LoadCursorW(NULL, IDC_IBEAM);
    wc.hbrBackground = NULL;
    wc.lpszClassName = EDIT_WND_CLASS;
    return RegisterClassExW(&wc) != 0;
}

HWND win_edit_create(HWND parent, HINSTANCE inst)
{
    return CreateWindowExW(0, EDIT_WND_CLASS, NULL,
                           WS_CHILD | WS_VISIBLE,
                           0, 0, 0, 0, parent, NULL, inst, NULL);
}

void win_edit_set_doc(HWND edit, BrdDoc *doc)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st) return;
    BrdView *v = &st->view;
    v->doc       = doc;
    v->h_scroll  = 0;
    v->v_scroll  = 0;
    v->caret_row = 0;
    v->caret_col = 0;
    clamp_scroll(st);
    InvalidateRect(edit, NULL, FALSE);
    SendMessageW(GetParent(edit), BRED4WM_CARET, 0, 0);
}

void win_edit_get_caret(HWND edit, int *out_line, int *out_col)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    int row = 0, col = 0;
    if (st && st->view.doc) {
        row = st->view.caret_row;
        col = st->view.caret_col;
        BrdLine *line = brd_doc_line(st->view.doc, row);
        /* char column needs the whole map; skip windowed-only long
         * lines (byte column is close enough there) */
        if (line && line->raw_len <= BRD_GRID_LINE_LIMIT) {
            BrdDeriv *d = brd_grid_ensure_map_whole(st->view.doc, row);
            if (d) col = (int)brd_grid_char_col(d, (uint32_t)col);
        }
    }
    *out_line = row + 1;
    *out_col  = col + 1;
}

void win_edit_get_char_at_caret(HWND edit, WCHAR *out, int out_cap)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (out_cap > 0) out[0] = 0;
    if (!st || !st->view.doc || out_cap < 3) return;
    int row = st->view.caret_row, col = st->view.caret_col;
    if (row < 0 || row >= st->view.doc->line_count || col < 0) return;

    BrdLineBytes lb = brd_doc_line_bytes(st->view.doc, row);
    if ((uint32_t)col >= lb.len) return;
    uint32_t cp = brd_wtf8_cp_at(lb.ptr + col, lb.len - col);
    if (cp >= 0xD800u && cp <= 0xDFFFu) cp = 0xFFFDu;   /* byte escape */

    if (cp <= 0xFFFFu) {
        out[0] = (WCHAR)cp;
        out[1] = 0;
    } else {
        cp -= 0x10000u;
        out[0] = (WCHAR)(0xD800u + (cp >> 10));
        out[1] = (WCHAR)(0xDC00u + (cp & 0x3FFu));
        out[2] = 0;
    }
}

void win_edit_set_dpi(HWND edit, UINT dpi)
{
    EditState *st = (EditState *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!st || !st->renderer) return;
    st->vt->set_dpi(st->renderer, dpi);
    clamp_scroll(st);
    InvalidateRect(edit, NULL, FALSE);
}