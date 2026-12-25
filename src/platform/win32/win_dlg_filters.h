#pragma once
#include <windows.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * win_dlg_filters.h — the Open/Save file-type list, built once from the
 * core language registry. Both the legacy common dialogs and the native
 * IFileDialog backend use it, so the dropdowns and the default extension
 * stay in one place.
 */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const WCHAR *label;
    const WCHAR *spec;         /* full "*.ext" list for the legacy dialog */
    const WCHAR *compact_spec; /* short list: the shell prints it */
    const WCHAR *def_ext;      /* no dot, e.g. L"txt"; empty = append none */
} WinDlgFilter;

enum { WIN_DLG_FILTER_MAX = 16 };

/* Stable array; `count` may be NULL. */
const WinDlgFilter *win_dlg_filters(size_t *count);

/* All supported files for Open, Text files for Save. */
size_t win_dlg_filter_default_index(bool saving);

/* OPENFILENAME filter: label/spec pairs followed by a second NUL. */
const WCHAR *win_dlg_filter_legacy_spec(void);

/* Test seam: appends one label+spec pair (each NUL-terminated) when both fit
 * under `cap`; false leaves the buffer untouched. */
bool win_dlg_filters_append_pair_debug(WCHAR *buf, size_t cap, size_t *len,
                                       const WCHAR *label, const WCHAR *spec);

/* Rewrites the name's extension when it was produced by the previous
 * filter's default extension. Returns true and fills `out` when the name
 * changes; false leaves the name alone. */
bool win_dlg_filter_sync_name(const WCHAR *name, const WCHAR *prev_ext,
                              const WCHAR *next_ext, WCHAR *out,
                              size_t cap);

/* Splits an initial Save As path into the folder and the file name for the
 * system dialog. `folder` keeps the drive root ("C:\") but drops a trailing
 * separator elsewhere; `name` is the last component and may be empty. A
 * drive-relative "C:foo.txt" yields folder "C:" and name "foo.txt".
 * Returns false for an empty path or when an output does not fit. */
bool win_dlg_sys_initial_names(const WCHAR *path, WCHAR *folder,
                               size_t folder_cap, WCHAR *name,
                               size_t name_cap);

#ifdef __cplusplus
}
#endif
