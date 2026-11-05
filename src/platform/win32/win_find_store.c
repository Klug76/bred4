#include "win_find_store.h"
#include "win_state_file.h"
#include "win_log.h"
#include <stdlib.h>

static WinState g_state = { L"find.ini", L"Local\\Bred4Find", NULL };
static bool g_cleanup_done;

bool win_find_store_load(BrdFindPrefs *out)
{
    if (!out) return false;
    brd_find_prefs_init(out);

    WCHAR file[MAX_PATH], tmp[MAX_PATH];
    if (!win_state_paths(&g_state, file, tmp)) return false;
    win_state_cleanup_tmp(&g_state, &g_cleanup_done);

    char *text = NULL;
    size_t len = 0;
    if (!win_state_read(file, &text, &len)) return false;

    bool ok = brd_find_prefs_parse(out, text, len);
    free(text);
    if (!ok) {
        win_log(WIN_LOG_WARN, "find: history file rejected");
        brd_find_prefs_init(out);
    }
    return ok;
}

bool win_find_store_save(const BrdFindPrefs *in)
{
    if (!in) return false;

    WCHAR file[MAX_PATH], tmp[MAX_PATH];
    if (!win_state_paths(&g_state, file, tmp)) return false;

    bool held = false;
    if (!win_state_lock(&g_state, &held)) {
        win_log(WIN_LOG_WARN, "find: lock not acquired, save skipped");
        return false;
    }

    BrdFindPrefs disk;
    brd_find_prefs_init(&disk);
    char *text = NULL;
    size_t len = 0;
    if (win_state_read(file, &text, &len)) {
        BrdFindPrefs parsed;
        if (brd_find_prefs_parse(&parsed, text, len)) disk = parsed;
        free(text);
    }

    BrdFindPrefs merged = *in;
    brd_find_prefs_merge(&merged, &disk);

    size_t out_len = 0;
    char *out = brd_find_prefs_serialize(&merged, &out_len);
    bool ok = out && win_state_commit(&g_state, tmp, file, out, out_len);
    free(out);
    win_state_unlock(&g_state, held);
    return ok;
}
