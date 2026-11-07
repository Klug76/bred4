#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <wchar.h>
#include "win_mru.h"
#include "win_state_file.h"
#include "win_file_io.h"
#include "win_log.h"
#include "core/brd_file.h"

static WinState g_state = { L"mru.ini", L"Local\\Bred4Mru", NULL };
static bool   g_cleanup_done;

static bool save_internal(BrdMru *m)
{
    if (!m) return false;

    WCHAR file[MAX_PATH], tmp[MAX_PATH];
    if (!win_state_paths(&g_state, file, tmp)) return false;

    bool locked = false;
    if (!win_state_lock(&g_state, &locked)) {
        /* another instance holds the lock: an unlocked read-modify-write
         * would drop its entries, so leave the file alone and retry on
         * the next save */
        win_log(WIN_LOG_WARN, "mru: lock not acquired, save skipped: %ls",
                file);
        return false;
    }

    BrdMru disk;
    brd_mru_init(&disk);
    char *text = NULL;
    size_t len = 0;
    if (win_state_read(file, &text, &len)) {
        if (!brd_mru_parse(&disk, text, len)) brd_mru_clear(&disk);
    }
    free(text);
    if (disk.count) brd_mru_merge(m, &disk);
    brd_mru_free(&disk);

    size_t out_len = 0;
    char *out = brd_mru_serialize(m, &out_len);
    if (!out) {
        win_state_unlock(&g_state, locked);
        return false;
    }

    bool ok = win_state_commit(&g_state, tmp, file, out, out_len);
    free(out);

    win_state_unlock(&g_state, locked);
    return ok;
}

bool win_mru_load(BrdMru *m)
{
    if (!m) return false;
    brd_mru_free(m);
    brd_mru_init(m);

    WCHAR file[MAX_PATH], tmp[MAX_PATH];
    if (!win_state_paths(&g_state, file, tmp)) return false;

    win_state_cleanup_tmp(&g_state, &g_cleanup_done);

    char *text = NULL;
    size_t len = 0;
    if (!win_state_read(file, &text, &len)) return false;

    bool ok = brd_mru_parse(m, text, len);
    free(text);
    if (!ok) win_log(WIN_LOG_WARN, "mru: file rejected");
    return ok;
}

bool win_mru_save(BrdMru *m)
{
    return save_internal(m);
}

bool win_mru_clear(BrdMru *m)
{
    if (!m) return false;

    WCHAR file[MAX_PATH], tmp[MAX_PATH];
    if (!win_state_paths(&g_state, file, tmp)) return false;

    bool held = false;
    if (!win_state_lock(&g_state, &held)) {
        win_log(WIN_LOG_WARN, "mru: lock not acquired, clear skipped");
        return false;
    }

    brd_mru_clear(m);
    size_t out_len = 0;
    char *out = brd_mru_serialize(m, &out_len);
    bool ok = out && win_state_commit(&g_state, tmp, file, out, out_len);
    free(out);
    win_state_unlock(&g_state, held);
    return ok;
}

bool win_mru_forget(BrdMru *m, const char *path)
{
    if (!m || !path) return false;

    WCHAR file[MAX_PATH], tmp[MAX_PATH];
    if (!win_state_paths(&g_state, file, tmp)) return false;

    bool held = false;
    if (!win_state_lock(&g_state, &held)) {
        win_log(WIN_LOG_WARN, "mru: lock not acquired, forget skipped");
        return false;
    }

    BrdMru disk;
    brd_mru_init(&disk);
    char *text = NULL;
    size_t len = 0;
    if (win_state_read(file, &text, &len)) {
        if (!brd_mru_parse(&disk, text, len)) brd_mru_clear(&disk);
    }
    free(text);
    if (disk.count) brd_mru_merge(m, &disk);
    brd_mru_free(&disk);

    bool removed = brd_mru_remove(m, path);
    bool ok = false;
    if (removed) {
        size_t out_len = 0;
        char *out = brd_mru_serialize(m, &out_len);
        ok = out && win_state_commit(&g_state, tmp, file, out, out_len);
        free(out);
    }
    win_state_unlock(&g_state, held);
    return ok;
}

static uint64_t now_ft(void)
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart  = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return u.QuadPart;
}

static bool wide_to_utf8(const WCHAR *w, char out[WIN_MRU_PATH_UTF8_MAX])
{
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, out,
                               WIN_MRU_PATH_UTF8_MAX, NULL, NULL) > 0;
}

bool win_mru_path_to_wide(const char *utf8, WCHAR out[MAX_PATH])
{
    out[0] = 0;
    if (!utf8 || !utf8[0]) return false;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1,
                               out, MAX_PATH) > 0;
}

void win_mru_brief_path(const WCHAR *path, WCHAR out[MAX_PATH])
{
    out[0] = 0;
    if (!path || !path[0]) return;

    size_t n = wcslen(path);
    if (n <= WIN_MRU_BRIEF_CHARS) {
        wcscpy(out, path);
        return;
    }

    size_t root = 0;
    if (n >= 3 && path[1] == L':' && path[2] == L'\\') {
        root = 3;
    } else if (n >= 2 && path[0] == L'\\' && path[1] == L'\\') {
        unsigned seps = 0;
        for (size_t i = 2; i < n; i++) {
            if (path[i] != L'\\') continue;
            if (++seps == 2) {
                root = i + 1;
                break;
            }
        }
    }

    const WCHAR *leaf = NULL;
    for (size_t i = n; i > root; i--) {
        if (path[i - 1] == L'\\') {
            leaf = path + i;
            break;
        }
    }
    if (!leaf && root < n) leaf = path + root;

    if (root > 0 && root + 4 < WIN_MRU_BRIEF_CHARS && leaf && leaf[0]) {
        size_t leaf_len = wcslen(leaf);
        size_t tail = WIN_MRU_BRIEF_CHARS - root - 4;
        wmemcpy(out, path, root);
        out[root]     = L'.';
        out[root + 1] = L'.';
        out[root + 2] = L'.';
        out[root + 3] = L'\\';
        if (leaf_len <= tail) {
            wmemcpy(out + root + 4, leaf, leaf_len + 1);
        } else {
            wmemcpy(out + root + 4, leaf + leaf_len - tail, tail);
            out[root + 4 + tail] = 0;
        }
        return;
    }

    size_t keep = WIN_MRU_BRIEF_CHARS - 3;
    if (keep >= n) keep = n - 1;
    swprintf(out, MAX_PATH, L"...%ls", path + (n - keep));
}

static int32_t enc_normalize(int encoding)
{
    if (encoding == BRD_ENC_AUTO) return BRD_ENC_AUTO;
    if (!brd_enc_is_valid(encoding)) return BRD_ENC_AUTO;
    return encoding;
}

bool win_mru_touch(BrdMru *m, const WCHAR *path, int encoding,
                   const char *lang, const BrdViewPersist *view)
{
    if (!m || !path || !path[0]) return false;

    WCHAR lex[MAX_PATH];
    if (!win_path_lexical(path, lex) || !lex[0]) return false;

    char utf8[WIN_MRU_PATH_UTF8_MAX];
    bool convertible = wide_to_utf8(lex, utf8);

    if (!win_path_media_store_allowed(lex)) {
        if (convertible) win_mru_forget(m, utf8);
        return false;
    }
    if (!convertible) return false;

    BrdMruEntry e;
    memset(&e, 0, sizeof e);
    brd_view_persist_init(&e.view);
    e.view.flags = BRD_VIEW_HAS_CARET;
    e.path     = utf8;
    e.encoding = enc_normalize(encoding);
    e.used_ft  = now_ft();
    if (lang) snprintf(e.lang, sizeof e.lang, "%s", lang);
    if (view) e.view = *view;
    return brd_mru_touch(m, utf8, &e);
}

bool win_mru_capture_entry(BrdMru *m, const WCHAR *path, int encoding,
                           const char *lang, const BrdViewPersist *view)
{
    if (!m || !path || !path[0]) return false;

    WCHAR lex[MAX_PATH];
    if (!win_path_lexical(path, lex) || !lex[0]) return false;

    char utf8[WIN_MRU_PATH_UTF8_MAX];
    if (!wide_to_utf8(lex, utf8)) return false;

    BrdMruEntry e;
    memset(&e, 0, sizeof e);
    brd_view_persist_init(&e.view);
    e.view.flags = BRD_VIEW_HAS_CARET;
    e.path     = utf8;
    e.encoding = enc_normalize(encoding);
    e.used_ft  = now_ft();
    if (lang) snprintf(e.lang, sizeof e.lang, "%s", lang);
    if (view) e.view = *view;
    return brd_mru_update_view(m, utf8, &e);
}

bool win_mru_error_is_gone(DWORD err)
{
    switch (err) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_DRIVE:
    case ERROR_BAD_NETPATH:
    case ERROR_BAD_NET_NAME:
        return true;
    default:
        return false;
    }
}
