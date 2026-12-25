#include "win_drop_policy.h"
#include <wchar.h>

bool win_drop_path_eq(const WCHAR *a, const WCHAR *b)
{
    if (!a || !b) return false;
    return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL;
}

int win_drop_dedupe(WinDropItem *items, int count)
{
    if (!items || count <= 0) return 0;
    int n = 0;
    for (int i = 0; i < count; i++) {
        if (!items[i].path || !items[i].path[0]) continue;
        bool dup = false;
        for (int j = 0; j < n; j++)
            if (win_drop_path_eq(items[j].path, items[i].path)) {
                dup = true;
                break;
            }
        if (!dup) items[n++] = items[i];
    }
    return n;
}

int win_drop_file_count(const WinDropItem *items, int count)
{
    if (!items || count <= 0) return 0;
    int n = 0;
    for (int i = 0; i < count; i++)
        if (!items[i].is_dir) n++;
    return n;
}

WinDropDecision win_drop_decide(const WinDropItem *items, int count)
{
    WinDropDecision d;
    d.files = win_drop_file_count(items, count);
    if (d.files <= 0)
        d.mode = WIN_DROP_MODE_NONE;
    else if (d.files <= WIN_DROP_DIRECT_MAX)
        d.mode = WIN_DROP_MODE_DIRECT;
    else
        d.mode = WIN_DROP_MODE_DIALOG;
    return d;
}

void win_drop_default_checked(const WinDropItem *items, int count,
                              bool *checked)
{
    if (!checked) return;
    int on = 0;
    for (int i = 0; i < count; i++) {
        checked[i] = false;
        if (!items || items[i].is_dir) continue;
        if (on < WIN_DROP_CHECK_MAX) {
            checked[i] = true;
            on++;
        }
    }
}

int win_drop_first_checked(const WinDropItem *items, int count,
                           const bool *checked)
{
    if (!items || !checked || count <= 0) return -1;
    for (int i = 0; i < count; i++)
        if (checked[i] && !items[i].is_dir) return i;
    return -1;
}

void win_drop_skip_notice(unsigned skipped, WCHAR *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (skipped == 0) return;
    if (skipped == 1)
        swprintf(out, cap, L"1 path is too long to open.");
    else
        swprintf(out, cap, L"%u paths are too long to open.", skipped);
}
