#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_recovery_win32.c — recovery container end to end.
 *
 * Write -> claim (different case/slashes) -> peek -> load -> unclaim;
 * repeated writes keep one tracked file; foreign paths do not match;
 * canonical paths compare case-insensitively; cleanup drops invalid
 * .brd and stale .tmp, and reclaims a stale .claim.
 */

#include <windows.h>
#include "utest.h"
#include "test_timing.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/brd_save.h"
#include "platform/win32/win_recovery.h"
#include "platform/win32/win_recovery_sched.h"
#include "platform/win32/win_recovery_spawn.h"
#include "platform/win32/win_log.h"
#include "core/brd_snapshot.h"
#include "test_vmem.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifdef _DEBUG
#include <crtdbg.h>
static void quiet_crt(void)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX
                 | SEM_NOOPENFILEERRORBOX);
    for (int kind = _CRT_WARN; kind <= _CRT_ASSERT; kind++) {
        _CrtSetReportMode(kind, _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG);
        _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR);
    }
}
#endif

struct RecFixture {
    WCHAR    dir[MAX_PATH];
    FloPool *pool;
};

static bool write_bytes(const WCHAR *path, const void *data, DWORD len)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = !len || (WriteFile(h, data, len, &written, NULL) != FALSE
                       && written == len);
    CloseHandle(h);
    return ok;
}

static bool write_file_text(const WCHAR *path, const char *text)
{
    return write_bytes(path, text, (DWORD)strlen(text));
}

static bool set_file_time_age(const WCHAR *path, uint64_t seconds)
{
    HANDLE h = CreateFileW(path, FILE_WRITE_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER u;
    u.LowPart  = now.dwLowDateTime;
    u.HighPart = now.dwHighDateTime;
    u.QuadPart -= seconds * 10000000ull;
    FILETIME old;
    old.dwLowDateTime  = u.LowPart;
    old.dwHighDateTime = u.HighPart;
    bool ok = SetFileTime(h, NULL, NULL, &old) != FALSE;
    CloseHandle(h);
    return ok;
}

static bool set_file_time_old(const WCHAR *path)
{
    return set_file_time_age(path, 2ull * 86400ull);
}

static void remove_tree(const WCHAR *dir)
{
    WCHAR pattern[MAX_PATH];
    if (swprintf(pattern, MAX_PATH, L"%ls\\*", dir) > 0) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pattern, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0
                    || wcscmp(fd.cFileName, L"..") == 0)
                    continue;
                WCHAR path[MAX_PATH];
                if (swprintf(path, MAX_PATH, L"%ls\\%ls", dir,
                             fd.cFileName) > 0)
                    DeleteFileW(path);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    RemoveDirectoryW(dir);
}

UTEST_F_SETUP(RecFixture)
{
    WCHAR tmp[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    ASSERT_TRUE(n > 0 && n < MAX_PATH);

    static unsigned seq;
    int k = swprintf(utest_fixture->dir, MAX_PATH, L"%lsbred4_rec_%lu_%u",
                     tmp, (unsigned long)GetCurrentProcessId(), ++seq);
    ASSERT_TRUE(k > 0 && k < MAX_PATH);
    if (!CreateDirectoryW(utest_fixture->dir, NULL))
        ASSERT_EQ((DWORD)ERROR_ALREADY_EXISTS, GetLastError());
    ASSERT_TRUE(SetEnvironmentVariableW(BRED4_RECOVERY_DIR_ENV,
                                        utest_fixture->dir));

    utest_fixture->pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
}

UTEST_F_TEARDOWN(RecFixture)
{
    (void)utest_result;
    if (utest_fixture->pool) {
        size_t live = 0, bytes = 0;
        flo_live_state(utest_fixture->pool, &live, &bytes);
        ASSERT_EQ(0, live);
        ASSERT_EQ(0, bytes);
        flo_self_test(utest_fixture->pool, false);
        flo_pool_destroy(utest_fixture->pool);
    }
    SetEnvironmentVariableW(BRED4_RECOVERY_DIR_ENV, NULL);
    remove_tree(utest_fixture->dir);
}

static BrdDoc *make_doc(FloPool *pool, const char *text)
{
    size_t len = strlen(text);
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) return NULL;
    memcpy(buf, text, len);
    buf[len] = 0;
    buf[len + 1] = 0;
    BrdFile *file = brd_file_from_mem_enc(buf, len, BRD_ENC_UTF8);
    if (!file) return NULL;
    BrdDoc *doc = brd_doc_from_file(file, pool);
    if (!doc) brd_file_close(file);
    return doc;
}

static void close_doc(BrdDoc *doc)
{
    if (!doc) return;
    brd_file_close(doc->file);
    doc->file = NULL;
    brd_doc_close(doc);
}

static bool doc_text_eq(BrdDoc *doc, const char *expected)
{
    BrdSaveOpts o = { BRD_ENC_UTF8, BRD_EOL_NONE, false };
    size_t len = 0;
    uint8_t *bytes = brd_doc_serialize(doc, &o, &len, NULL);
    size_t elen = strlen(expected);
    bool eq = bytes && len == elen
           && (elen == 0 || memcmp(bytes, expected, elen) == 0);
    free(bytes);
    return eq;
}

static bool fill_info(RecoveryInfo *info, const WCHAR *path)
{
    memset(info, 0, sizeof(*info));
    if (path && !win_path_canonical(path, info->path)) return false;
    info->save_encoding = BRD_ENC_UTF8;
    info->save_bom      = false;
    info->eol_policy    = BRD_EOL_CRLF;
    snprintf(info->lang, sizeof(info->lang), "%s", "md");
    if (path) info->disk = win_file_stat(path);
    brd_view_persist_init(&info->view);
    info->view.flags = BRD_VIEW_HAS_CARET | BRD_VIEW_HAS_CELL
                     | BRD_VIEW_HAS_SCROLL;
    info->view.caret_row  = 1;
    info->view.caret_col  = 3;
    info->view.caret_cell = 3;
    info->view.caret_affinity = 1;
    info->view.h_scroll   = 5;
    info->view.v_scroll   = 2;
    info->placement.length = (UINT)sizeof(WINDOWPLACEMENT);
    info->placement.showCmd = SW_SHOWNORMAL;
    info->placement.rcNormalPosition.left   = 100;
    info->placement.rcNormalPosition.top    = 120;
    info->placement.rcNormalPosition.right  = 800;
    info->placement.rcNormalPosition.bottom = 620;
    return true;
}

static unsigned count_spec(const WCHAR *dir, const WCHAR *spec)
{
    WCHAR pattern[MAX_PATH];
    if (swprintf(pattern, MAX_PATH, L"%ls\\%ls", dir, spec) <= 0) return 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    unsigned count = 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) count++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return count;
}

static unsigned count_brd(const WCHAR *dir)
{
    return count_spec(dir, L"*.brd");
}

/* Two independent recovery candidates (the newest is written last). */
static bool write_rec_pair(const WCHAR *dir, FloPool *pool)
{
    WCHAR a[MAX_PATH], b[MAX_PATH];
    if (swprintf(a, MAX_PATH, L"%ls\\a.txt", dir) <= 0) return false;
    if (swprintf(b, MAX_PATH, L"%ls\\b.txt", dir) <= 0) return false;
    if (!write_file_text(a, "a") || !write_file_text(b, "b")) return false;

    BrdDoc *doc = make_doc(pool, "buffer");
    if (!doc) return false;
    RecoveryInfo info;
    WCHAR tracked[MAX_PATH] = L"";
    bool ok = fill_info(&info, a) && win_recovery_write(doc, &info, tracked);
    tracked[0] = 0;
    ok = ok && fill_info(&info, b) && win_recovery_write(doc, &info, tracked);
    /* the pair stands for two crashed owners: no live lock */
    win_recovery_lock_release();
    close_doc(doc);
    return ok;
}

static int g_spawn_calls;
static int g_spawn_fail_at;      /* 1-based call number that fails; 0 never */

/* Mirrors win_recovery_spawn's contract: the claim is handed over on
 * success and put back on failure. Fails exactly once, so a loop that
 * retries the same claim would succeed on the next call and show up in
 * the call count instead of hanging the test. */
static bool fake_spawn(const WCHAR *claim)
{
    g_spawn_calls++;
    if (g_spawn_fail_at && g_spawn_calls == g_spawn_fail_at) {
        WCHAR back[MAX_PATH];
        win_recovery_unclaim(claim, back);
        return false;
    }
    win_recovery_delete(claim);
    return true;
}

UTEST_F(RecFixture, WriteClaimPeekLoadUnclaim)
{
    WCHAR target[MAX_PATH];
    ASSERT_TRUE(swprintf(target, MAX_PATH, L"%ls\\target.txt",
                         utest_fixture->dir) > 0);
    ASSERT_TRUE(write_file_text(target, "disk\r\ncopy"));

    BrdDoc *doc = make_doc(utest_fixture->pool, "recovered\r\ntext");
    ASSERT_TRUE(doc != NULL);
    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, target));

    WCHAR tracked[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));
    ASSERT_TRUE(tracked[0] != 0);
    ASSERT_EQ(1u, count_brd(utest_fixture->dir));

    RecoveryInfo peek;
    ASSERT_TRUE(win_recovery_peek(tracked, &peek));
    ASSERT_EQ(0, wcscmp(peek.path, info.path));
    ASSERT_EQ((int)BRD_ENC_UTF8, (int)peek.save_encoding);
    ASSERT_FALSE(peek.save_bom);
    ASSERT_EQ((int)BRD_EOL_CRLF, (int)peek.eol_policy);
    ASSERT_STREQ("md", peek.lang);
    ASSERT_TRUE(peek.disk.exists);
    ASSERT_EQ(info.disk.size, peek.disk.size);
    ASSERT_EQ(info.view.caret_row, peek.view.caret_row);
    ASSERT_EQ(info.view.caret_col, peek.view.caret_col);
    ASSERT_EQ(info.view.caret_cell, peek.view.caret_cell);
    ASSERT_EQ(info.view.caret_affinity, peek.view.caret_affinity);
    ASSERT_EQ(info.view.h_scroll, peek.view.h_scroll);
    ASSERT_EQ(info.view.v_scroll, peek.view.v_scroll);
    ASSERT_EQ(info.placement.rcNormalPosition.left,
              peek.placement.rcNormalPosition.left);
    ASSERT_EQ(info.placement.rcNormalPosition.bottom,
              peek.placement.rcNormalPosition.bottom);

    /* the same path with forward slashes and a different case */
    WCHAR variant[MAX_PATH];
    wcscpy(variant, info.path);
    for (WCHAR *p = variant; *p; p++)
        if (*p == L'\\') *p = L'/';
    CharUpperW(variant);

    WCHAR claim[MAX_PATH];
    win_recovery_lock_release();   /* the writer process is gone */
    ASSERT_TRUE(win_recovery_claim_next(variant, claim));

    RecoveryInfo loaded_info;
    BrdFile *loaded_file = NULL;
    BrdDoc *loaded = win_recovery_load(claim, utest_fixture->pool,
                                       &loaded_info, &loaded_file);
    ASSERT_TRUE(loaded != NULL);
    ASSERT_TRUE(loaded_file != NULL);
    ASSERT_TRUE(loaded_file == loaded->file);
    ASSERT_TRUE(doc_text_eq(loaded, "recovered\r\ntext"));
    ASSERT_EQ(2, loaded->line_count);
    ASSERT_EQ(0, wcscmp(loaded_info.path, info.path));
    ASSERT_STREQ("md", loaded_info.lang);
    ASSERT_EQ(info.view.caret_col, loaded_info.view.caret_col);
    ASSERT_EQ(info.view.v_scroll, loaded_info.view.v_scroll);

    WCHAR unclaimed[MAX_PATH];
    ASSERT_TRUE(win_recovery_unclaim(claim, unclaimed));
    ASSERT_EQ(0, wcscmp(unclaimed, tracked));
    ASSERT_TRUE(GetFileAttributesW(unclaimed) != INVALID_FILE_ATTRIBUTES);
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(claim));

    close_doc(loaded);
    win_recovery_delete(unclaimed);
    close_doc(doc);
}

UTEST_F(RecFixture, ForeignPathDoesNotMatch)
{
    WCHAR a[MAX_PATH], b[MAX_PATH];
    ASSERT_TRUE(swprintf(a, MAX_PATH, L"%ls\\a.txt", utest_fixture->dir) > 0);
    ASSERT_TRUE(swprintf(b, MAX_PATH, L"%ls\\b.txt", utest_fixture->dir) > 0);
    ASSERT_TRUE(write_file_text(a, "a"));
    ASSERT_TRUE(write_file_text(b, "b"));

    BrdDoc *doc = make_doc(utest_fixture->pool, "buffer");
    ASSERT_TRUE(doc != NULL);
    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, a));
    WCHAR tracked[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));

    WCHAR claim[MAX_PATH];
    win_recovery_lock_release();   /* the writer process is gone */
    ASSERT_FALSE(win_recovery_claim_next(b, claim));
    ASSERT_TRUE(GetFileAttributesW(tracked) != INVALID_FILE_ATTRIBUTES);

    ASSERT_TRUE(win_recovery_claim_next(a, claim));
    WCHAR back[MAX_PATH];
    ASSERT_TRUE(win_recovery_unclaim(claim, back));
    win_recovery_delete(back);
    close_doc(doc);
}

UTEST_F(RecFixture, ClaimScanDoesNotOpenRecordedPath)
{
    BrdDoc *doc = make_doc(utest_fixture->pool, "buffer");
    ASSERT_TRUE(doc != NULL);

    RecoveryInfo info;
    memset(&info, 0, sizeof info);
    wcscpy(info.path, L"\\\\192.0.2.1\\share\\doc.txt");
    info.save_encoding = BRD_ENC_UTF8;
    info.eol_policy    = BRD_EOL_CRLF;
    info.placement.length  = (UINT)sizeof(WINDOWPLACEMENT);
    info.placement.showCmd = SW_SHOWNORMAL;

    WCHAR tracked[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));
    ASSERT_TRUE(tracked[0] != 0);

    WCHAR only[MAX_PATH];
    ASSERT_TRUE(swprintf(only, MAX_PATH, L"%ls\\local.txt",
                         utest_fixture->dir) > 0);

    double t0 = test_now_ms();
    WCHAR claim[MAX_PATH];
    ASSERT_FALSE(win_recovery_claim_next(only, claim));
    double ms = test_now_ms() - t0;
    TIMING_ASSERT(ms < 2000.0);

    win_recovery_delete(tracked);
    close_doc(doc);
}

UTEST_F(RecFixture, RewriteKeepsOneTrackedFile)
{
    WCHAR target[MAX_PATH];
    ASSERT_TRUE(swprintf(target, MAX_PATH, L"%ls\\target.txt",
                         utest_fixture->dir) > 0);
    ASSERT_TRUE(write_file_text(target, "disk"));

    BrdDoc *doc = make_doc(utest_fixture->pool, "one");
    ASSERT_TRUE(doc != NULL);
    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, target));

    WCHAR tracked[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));

    BrdEditInfo ei;
    int nr = 0, nc = 0;
    static const uint8_t two[] = "two";
    brd_doc_insert_bytes(doc, 0, 3, two, 3, &ei, &nr, &nc);
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));
    ASSERT_EQ(1u, count_brd(utest_fixture->dir));

    RecoveryInfo loaded_info;
    BrdFile *loaded_file = NULL;
    BrdDoc *loaded = win_recovery_load(tracked, utest_fixture->pool,
                                       &loaded_info, &loaded_file);
    ASSERT_TRUE(loaded != NULL);
    ASSERT_TRUE(doc_text_eq(loaded, "onetwo"));
    close_doc(loaded);

    win_recovery_delete(tracked);
    close_doc(doc);
}

UTEST_F(RecFixture, CleanupQuarantinesInvalidAndDropsStaleTmp)
{
    WCHAR bad[MAX_PATH], bad_q[MAX_PATH], old_tmp[MAX_PATH];
    ASSERT_TRUE(swprintf(bad, MAX_PATH, L"%ls\\bad.brd",
                         utest_fixture->dir) > 0);
    ASSERT_TRUE(swprintf(bad_q, MAX_PATH, L"%ls.bad", bad) > 0);
    ASSERT_TRUE(swprintf(old_tmp, MAX_PATH, L"%ls\\old.tmp",
                         utest_fixture->dir) > 0);
    static const char junk[64] = { 0 };
    ASSERT_TRUE(write_bytes(bad, junk, (DWORD)sizeof junk));
    ASSERT_TRUE(write_file_text(old_tmp, "tmp"));
    ASSERT_TRUE(set_file_time_old(old_tmp));

    WCHAR claim[MAX_PATH];
    ASSERT_FALSE(win_recovery_claim_next(NULL, claim));
    win_recovery_cleanup();
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(bad));
    ASSERT_TRUE(GetFileAttributesW(bad_q) != INVALID_FILE_ATTRIBUTES);
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(old_tmp));

    win_recovery_delete(bad_q);
}

/* A snapshot from another REC_VERSION is not ours to judge: cleanup keeps
 * it untouched and the claim scan skips it. */
UTEST_F(RecFixture, CleanupKeepsForeignVersion)
{
    WCHAR future[MAX_PATH];
    ASSERT_TRUE(swprintf(future, MAX_PATH, L"%ls\\future.brd",
                         utest_fixture->dir) > 0);
    uint8_t hdr[64];
    memset(hdr, 0, sizeof hdr);
    hdr[0] = 0x52; hdr[1] = 0x44; hdr[2] = 0x52; hdr[3] = 0x34; /* magic */
    hdr[4] = 99;                                                /* version */
    ASSERT_TRUE(write_bytes(future, hdr, (DWORD)sizeof hdr));

    WCHAR claim[MAX_PATH];
    ASSERT_FALSE(win_recovery_claim_next(NULL, claim));
    win_recovery_cleanup();
    ASSERT_TRUE(GetFileAttributesW(future) != INVALID_FILE_ATTRIBUTES);

    win_recovery_delete(future);
}

/* The owner is this very process: its stale claim must survive cleanup.
 * A claim naming a dead pid is reclaimed. */
UTEST_F(RecFixture, CleanupKeepsLiveClaimReclaimsDead)
{
    WCHAR target[MAX_PATH];
    ASSERT_TRUE(swprintf(target, MAX_PATH, L"%ls\\target.txt",
                         utest_fixture->dir) > 0);
    ASSERT_TRUE(write_file_text(target, "disk"));

    BrdDoc *doc = make_doc(utest_fixture->pool, "buffer");
    ASSERT_TRUE(doc != NULL);
    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, target));
    WCHAR tracked[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));

    WCHAR live[MAX_PATH];
    ASSERT_TRUE(swprintf(live, MAX_PATH, L"%ls.%lu.claim", tracked,
                         (unsigned long)GetCurrentProcessId()) > 0);
    ASSERT_TRUE(MoveFileExW(tracked, live, 0));
    ASSERT_TRUE(set_file_time_old(live));

    win_recovery_cleanup();
    ASSERT_TRUE(GetFileAttributesW(live) != INVALID_FILE_ATTRIBUTES);
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(tracked));

    WCHAR dead[MAX_PATH];
    ASSERT_TRUE(swprintf(dead, MAX_PATH, L"%ls.%lu.claim", tracked,
                         4294967294ul) > 0);
    ASSERT_TRUE(MoveFileExW(live, dead, 0));
    ASSERT_TRUE(set_file_time_old(dead));

    win_recovery_cleanup();
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(dead));
    ASSERT_TRUE(GetFileAttributesW(tracked) != INVALID_FILE_ATTRIBUTES);

    win_recovery_cleanup();   /* valid .brd is never aged out */
    ASSERT_TRUE(GetFileAttributesW(tracked) != INVALID_FILE_ATTRIBUTES);

    win_recovery_delete(tracked);
    close_doc(doc);
}

UTEST_F(RecFixture, CleanupKeepsYoungDeadClaim)
{
    WCHAR target[MAX_PATH];
    ASSERT_TRUE(swprintf(target, MAX_PATH, L"%ls\\target.txt",
                         utest_fixture->dir) > 0);
    ASSERT_TRUE(write_file_text(target, "disk"));

    BrdDoc *doc = make_doc(utest_fixture->pool, "buffer");
    ASSERT_TRUE(doc != NULL);
    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, target));
    WCHAR tracked[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));

    WCHAR dead[MAX_PATH];
    ASSERT_TRUE(swprintf(dead, MAX_PATH, L"%ls.%lu.claim", tracked,
                         4294967294ul) > 0);
    ASSERT_TRUE(MoveFileExW(tracked, dead, 0));

    /* The parent->child handoff keeps the parent's pid for a moment;
     * a young dead claim must survive the grace. */
    win_recovery_cleanup();
    ASSERT_TRUE(GetFileAttributesW(dead) != INVALID_FILE_ATTRIBUTES);
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(tracked));

    win_recovery_delete(dead);
    close_doc(doc);
}

UTEST_F(RecFixture, CleanupReclaimsDeadClaimAfterGrace)
{
    WCHAR target[MAX_PATH];
    ASSERT_TRUE(swprintf(target, MAX_PATH, L"%ls\\target.txt",
                         utest_fixture->dir) > 0);
    ASSERT_TRUE(write_file_text(target, "disk"));

    BrdDoc *doc = make_doc(utest_fixture->pool, "buffer");
    ASSERT_TRUE(doc != NULL);
    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, target));
    WCHAR tracked[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));

    WCHAR dead[MAX_PATH];
    ASSERT_TRUE(swprintf(dead, MAX_PATH, L"%ls.%lu.claim", tracked,
                         4294967294ul) > 0);
    ASSERT_TRUE(MoveFileExW(tracked, dead, 0));
    ASSERT_TRUE(set_file_time_age(dead, 600));

    win_recovery_cleanup();
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(dead));
    ASSERT_TRUE(GetFileAttributesW(tracked) != INVALID_FILE_ATTRIBUTES);

    win_recovery_delete(tracked);
    close_doc(doc);
}

UTEST_F(RecFixture, QuarantineKeepsEveryCopy)
{
    WCHAR snap[MAX_PATH];
    ASSERT_TRUE(swprintf(snap, MAX_PATH, L"%ls\\snap.brd",
                         utest_fixture->dir) > 0);

    ASSERT_TRUE(write_file_text(snap, "one"));
    WCHAR q1[MAX_PATH];
    ASSERT_TRUE(win_recovery_quarantine(snap, L"oversize", q1));
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(snap));
    ASSERT_TRUE(GetFileAttributesW(q1) != INVALID_FILE_ATTRIBUTES);
    ASSERT_TRUE(wcsstr(q1, L".brd.oversize") != NULL);

    ASSERT_TRUE(write_file_text(snap, "two"));
    WCHAR q2[MAX_PATH];
    ASSERT_TRUE(win_recovery_quarantine(snap, L"oversize", q2));
    ASSERT_NE(0, wcscmp(q1, q2));
    ASSERT_TRUE(GetFileAttributesW(q1) != INVALID_FILE_ATTRIBUTES);
    ASSERT_TRUE(GetFileAttributesW(q2) != INVALID_FILE_ATTRIBUTES);
}

/* 200k lines need ~7.2 MB of line index; the fixture pool is 4 MB, so a
 * snapshot that was fine to write is refused with the budget reason. */
UTEST_F(RecFixture, LoadReportsPoolBudget)
{
    FloPool *big = flo_pool_create(64, test_vmem_ops());
    ASSERT_TRUE(big != NULL);

    static char text[200001];
    memset(text, '\n', 200000);
    text[200000] = 0;

    BrdDoc *doc = make_doc(big, text);
    ASSERT_TRUE(doc != NULL);

    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, NULL));
    WCHAR tracked[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));

    WinRecoveryLoadStatus status = WIN_RECOVERY_LOAD_OK;
    BrdDoc *loaded = win_recovery_load_ex(tracked, utest_fixture->pool,
                                          NULL, NULL, &status);
    ASSERT_TRUE(loaded == NULL);
    ASSERT_EQ(WIN_RECOVERY_LOAD_NO_POOL, status);

    close_doc(doc);
    flo_pool_destroy(big);
    win_recovery_delete(tracked);
}

UTEST_F(RecFixture, FanOutSkipsClaimed)
{
    WCHAR a[MAX_PATH], b[MAX_PATH];
    ASSERT_TRUE(swprintf(a, MAX_PATH, L"%ls\\a.txt", utest_fixture->dir) > 0);
    ASSERT_TRUE(swprintf(b, MAX_PATH, L"%ls\\b.txt", utest_fixture->dir) > 0);
    ASSERT_TRUE(write_file_text(a, "a"));
    ASSERT_TRUE(write_file_text(b, "b"));

    BrdDoc *doc = make_doc(utest_fixture->pool, "buffer");
    ASSERT_TRUE(doc != NULL);

    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, a));
    WCHAR tracked_a[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked_a));
    ASSERT_TRUE(fill_info(&info, b));
    WCHAR tracked_b[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked_b));
    ASSERT_EQ(2u, count_brd(utest_fixture->dir));

    WCHAR claim1[MAX_PATH], claim2[MAX_PATH];
    win_recovery_lock_release();
    ASSERT_TRUE(win_recovery_claim_next(NULL, claim1));
    ASSERT_EQ(1u, count_brd(utest_fixture->dir));   /* the claim is hidden */
    ASSERT_TRUE(win_recovery_claim_next(NULL, claim2));
    ASSERT_EQ(0u, count_brd(utest_fixture->dir));
    ASSERT_NE(0, wcscmp(claim1, claim2));

    WCHAR back1[MAX_PATH], back2[MAX_PATH];
    ASSERT_TRUE(win_recovery_unclaim(claim1, back1));
    ASSERT_TRUE(win_recovery_unclaim(claim2, back2));
    win_recovery_delete(back1);
    win_recovery_delete(back2);
    close_doc(doc);
}

UTEST_F(RecFixture, SpawnAllStopsOnFailure)
{
    ASSERT_TRUE(write_rec_pair(utest_fixture->dir, utest_fixture->pool));
    ASSERT_EQ(2u, count_brd(utest_fixture->dir));

    g_spawn_calls = 0;
    g_spawn_fail_at = 1;
    ASSERT_EQ(0, win_recovery_spawn_all(fake_spawn));
    ASSERT_EQ(1, g_spawn_calls);            /* a retry would claim it again */
    ASSERT_EQ(2u, count_brd(utest_fixture->dir));
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"*.claim"));
}

UTEST_F(RecFixture, SpawnAllKeepsRestAfterFailure)
{
    ASSERT_TRUE(write_rec_pair(utest_fixture->dir, utest_fixture->pool));
    ASSERT_EQ(2u, count_brd(utest_fixture->dir));

    g_spawn_calls = 0;
    g_spawn_fail_at = 2;
    ASSERT_EQ(1, win_recovery_spawn_all(fake_spawn));
    ASSERT_EQ(2, g_spawn_calls);
    ASSERT_EQ(1u, count_brd(utest_fixture->dir));  /* failed one went back */
    ASSERT_EQ(0u, count_spec(utest_fixture->dir, L"*.claim"));
}

UTEST_F(RecFixture, FreshClaimSurvivesCleanup)
{
    WCHAR target[MAX_PATH];
    ASSERT_TRUE(swprintf(target, MAX_PATH, L"%ls\\target.txt",
                         utest_fixture->dir) > 0);
    ASSERT_TRUE(write_file_text(target, "disk"));

    BrdDoc *doc = make_doc(utest_fixture->pool, "buffer");
    ASSERT_TRUE(doc != NULL);
    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, target));
    WCHAR tracked[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));

    /* an old recovery still produces a fresh claim: rename keeps mtime,
     * so claim_next has to touch it */
    ASSERT_TRUE(set_file_time_old(tracked));
    WCHAR claim[MAX_PATH];
    win_recovery_lock_release();   /* the writer process is gone */
    ASSERT_TRUE(win_recovery_claim_next(NULL, claim));
    win_recovery_cleanup();
    ASSERT_TRUE(GetFileAttributesW(claim) != INVALID_FILE_ATTRIBUTES);

    WCHAR back[MAX_PATH];
    ASSERT_TRUE(win_recovery_unclaim(claim, back));
    ASSERT_TRUE(GetFileAttributesW(back) != INVALID_FILE_ATTRIBUTES);
    win_recovery_delete(back);
    close_doc(doc);
}

UTEST_F(RecFixture, PathCanonical)
{
    WCHAR empty_canon[MAX_PATH];
    ASSERT_TRUE(win_path_canonical(L"", empty_canon));
    ASSERT_EQ(0, empty_canon[0]);

    WCHAR a[MAX_PATH], b[MAX_PATH];
    ASSERT_TRUE(swprintf(a, MAX_PATH, L"%ls\\a.txt", utest_fixture->dir) > 0);
    ASSERT_TRUE(swprintf(b, MAX_PATH, L"%ls\\b.txt", utest_fixture->dir) > 0);
    ASSERT_TRUE(write_file_text(a, "a"));
    ASSERT_TRUE(write_file_text(b, "b"));

    WCHAR ca[MAX_PATH], cx[MAX_PATH];
    ASSERT_TRUE(win_path_canonical(a, ca));

    WCHAR upper[MAX_PATH], slashes[MAX_PATH];
    wcscpy(upper, a);
    CharUpperW(upper);
    wcscpy(slashes, a);
    for (WCHAR *p = slashes; *p; p++)
        if (*p == L'\\') *p = L'/';

    ASSERT_TRUE(win_path_canonical(upper, cx));
    ASSERT_EQ(0, wcscmp(ca, cx));
    ASSERT_TRUE(win_path_canonical(slashes, cx));
    ASSERT_EQ(0, wcscmp(ca, cx));
    ASSERT_TRUE(win_path_canonical(b, cx));
    ASSERT_NE(0, wcscmp(ca, cx));

    /* relative paths resolve against the current directory */
    WCHAR cwd[MAX_PATH];
    DWORD n = GetCurrentDirectoryW(MAX_PATH, cwd);
    ASSERT_TRUE(n > 0 && n < MAX_PATH);
    WCHAR name[64];
    ASSERT_TRUE(swprintf(name, 64, L"bred4_rec_rel_%lu.txt",
                         (unsigned long)GetCurrentProcessId()) > 0);
    WCHAR abs[MAX_PATH], rel_dot[96], rel_up[128];
    ASSERT_TRUE(swprintf(abs, MAX_PATH, L"%ls\\%ls", cwd, name) > 0);
    ASSERT_TRUE(swprintf(rel_dot, 96, L".\\%ls", name) > 0);
    ASSERT_TRUE(swprintf(rel_up, 128, L"nonexistent\\..\\%ls", name) > 0);
    ASSERT_TRUE(write_file_text(abs, "x"));

    WCHAR cabs[MAX_PATH], crel[MAX_PATH];
    ASSERT_TRUE(win_path_canonical(abs, cabs));
    ASSERT_TRUE(win_path_canonical(name, crel));
    ASSERT_EQ(0, wcscmp(cabs, crel));
    ASSERT_TRUE(win_path_canonical(rel_dot, crel));
    ASSERT_EQ(0, wcscmp(cabs, crel));
    ASSERT_TRUE(win_path_canonical(rel_up, crel));
    ASSERT_EQ(0, wcscmp(cabs, crel));
    DeleteFileW(abs);
}

UTEST_F(RecFixture, ChildFileEnv)
{
    WCHAR out[MAX_PATH];
    ASSERT_EQ(0, win_recovery_child_file(out));

    WCHAR claim[MAX_PATH];
    ASSERT_TRUE(swprintf(claim, MAX_PATH, L"%ls\\x.brd.1.claim",
                         utest_fixture->dir) > 0);
    ASSERT_TRUE(SetEnvironmentVariableW(BRED4_RECOVERY_ENV, claim));
    ASSERT_EQ(1, win_recovery_child_file(out));
    ASSERT_EQ(0, wcscmp(out, claim));
    WCHAR check[8];
    ASSERT_EQ(0u, GetEnvironmentVariableW(BRED4_RECOVERY_ENV, check, 8));

    /* a path outside the recovery directory is rejected and cleared */
    ASSERT_TRUE(SetEnvironmentVariableW(BRED4_RECOVERY_ENV,
                                        L"C:\\rec\\x.claim"));
    ASSERT_EQ(-1, win_recovery_child_file(out));
    ASSERT_EQ(0u, GetEnvironmentVariableW(BRED4_RECOVERY_ENV, check, 8));

    ASSERT_EQ(0u, win_recovery_child_parent());
    ASSERT_TRUE(SetEnvironmentVariableW(BRED4_RECOVERY_PARENT_ENV, L"1234"));
    ASSERT_EQ(1234u, win_recovery_child_parent());
    ASSERT_EQ(0u, GetEnvironmentVariableW(BRED4_RECOVERY_PARENT_ENV,
                                          check, 8));
    ASSERT_TRUE(SetEnvironmentVariableW(BRED4_RECOVERY_PARENT_ENV, L"abc"));
    ASSERT_EQ(0u, win_recovery_child_parent());
    ASSERT_EQ(0u, GetEnvironmentVariableW(BRED4_RECOVERY_PARENT_ENV,
                                          check, 8));
}

typedef struct {
    int claims;
    int installs;
    int failures;
    int claim_limit;
    WinRecoveryLoadStatus status[8];
} RestoreLoopFake;

static bool restore_claim(void *ud, WCHAR out[MAX_PATH])
{
    RestoreLoopFake *f = (RestoreLoopFake *)ud;
    if (f->claims >= f->claim_limit || f->claims >= 8) return false;
    f->claims++;
    swprintf(out, MAX_PATH, L"claim-%d", f->claims);
    return true;
}

static bool restore_install(void *ud, const WCHAR *claim,
                            WinRecoveryLoadStatus *out_status)
{
    RestoreLoopFake *f = (RestoreLoopFake *)ud;
    (void)claim;
    int index = f->installs++;
    WinRecoveryLoadStatus status = index < 8 ? f->status[index]
                                              : WIN_RECOVERY_LOAD_INVALID;
    if (out_status) *out_status = status;
    return status == WIN_RECOVERY_LOAD_OK;
}

static void restore_fail(void *ud, const WCHAR *claim,
                         WinRecoveryLoadStatus status)
{
    RestoreLoopFake *f = (RestoreLoopFake *)ud;
    (void)claim;
    (void)status;
    f->failures++;
}

UTEST(RecoveryStateDir, NestedOverrideCreatesParents)
{
    WCHAR tmp[MAX_PATH], base[MAX_PATH], nested[MAX_PATH], missing[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    ASSERT_TRUE(n > 0 && n < MAX_PATH);
    int k = swprintf(base, MAX_PATH, L"%lsbred4_rec_nested_%lu",
                     tmp, (unsigned long)GetCurrentProcessId());
    ASSERT_TRUE(k > 0 && k < MAX_PATH);
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(base));

    k = swprintf(nested, MAX_PATH, L"%ls\\missing\\state", base);
    ASSERT_TRUE(k > 0 && k < MAX_PATH);
    ASSERT_TRUE(swprintf(missing, MAX_PATH, L"%ls\\missing", base) > 0);
    ASSERT_TRUE(SetEnvironmentVariableW(BRED4_RECOVERY_DIR_ENV, nested));

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = make_doc(pool, "recovered");
    ASSERT_TRUE(doc != NULL);
    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, NULL));
    WCHAR tracked[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));
    ASSERT_TRUE(tracked[0] != 0);
    ASSERT_TRUE(wcsncmp(tracked, nested, wcslen(nested)) == 0);
    DWORD attrs = GetFileAttributesW(tracked);
    ASSERT_TRUE(attrs != INVALID_FILE_ATTRIBUTES);
    ASSERT_TRUE((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0);

    ASSERT_TRUE(win_recovery_delete(tracked));
    ASSERT_TRUE(RemoveDirectoryW(nested));
    ASSERT_TRUE(RemoveDirectoryW(missing));
    ASSERT_TRUE(RemoveDirectoryW(base));
    ASSERT_TRUE(SetEnvironmentVariableW(BRED4_RECOVERY_DIR_ENV, NULL));
    close_doc(doc);
    flo_pool_destroy(pool);
}

UTEST(RestoreLoop, StopsOnNoPool)
{
    RestoreLoopFake f = { 0 };
    f.claim_limit = 8;
    f.status[0] = WIN_RECOVERY_LOAD_NO_POOL;
    WinRecoveryRestoreOps ops = { restore_claim, restore_install,
                                  restore_fail, &f };
    ASSERT_EQ(0, win_recovery_restore_loop(&ops));
    ASSERT_EQ(1, f.claims);
    ASSERT_EQ(1, f.installs);
    ASSERT_EQ(1, f.failures);
}

UTEST(RestoreLoop, ContinuesAfterInvalid)
{
    RestoreLoopFake f = { 0 };
    f.claim_limit = 8;
    f.status[0] = WIN_RECOVERY_LOAD_INVALID;
    f.status[1] = WIN_RECOVERY_LOAD_OK;
    WinRecoveryRestoreOps ops = { restore_claim, restore_install,
                                  restore_fail, &f };
    ASSERT_EQ(1, win_recovery_restore_loop(&ops));
    ASSERT_EQ(2, f.claims);
    ASSERT_EQ(2, f.installs);
    ASSERT_EQ(1, f.failures);
}

UTEST(RestoreLoop, StopsWhenNoClaims)
{
    RestoreLoopFake f = { 0 };
    WinRecoveryRestoreOps ops = { restore_claim, restore_install,
                                  restore_fail, &f };
    ASSERT_EQ(0, win_recovery_restore_loop(&ops));
    ASSERT_EQ(0, f.claims);
    ASSERT_EQ(0, f.installs);
    ASSERT_EQ(0, f.failures);
}

UTEST(RestoreLoop, StopsOnNoMemory)
{
    RestoreLoopFake f = { 0 };
    f.claim_limit = 8;
    f.status[0] = WIN_RECOVERY_LOAD_NO_MEMORY;
    WinRecoveryRestoreOps ops = { restore_claim, restore_install,
                                  restore_fail, &f };
    ASSERT_EQ(0, win_recovery_restore_loop(&ops));
    ASSERT_EQ(1, f.claims);
    ASSERT_EQ(1, f.installs);
    ASSERT_EQ(1, f.failures);
}

UTEST(RestoreLoop, StopsOnIo)
{
    RestoreLoopFake f = { 0 };
    f.claim_limit = 8;
    f.status[0] = WIN_RECOVERY_LOAD_IO;
    WinRecoveryRestoreOps ops = { restore_claim, restore_install,
                                  restore_fail, &f };
    ASSERT_EQ(0, win_recovery_restore_loop(&ops));
    ASSERT_EQ(1, f.claims);
    ASSERT_EQ(1, f.installs);
    ASSERT_EQ(1, f.failures);
}

UTEST(RecoveryStatus, Retryable)
{
    ASSERT_FALSE(win_recovery_status_retryable(WIN_RECOVERY_LOAD_OK));
    ASSERT_FALSE(win_recovery_status_retryable(WIN_RECOVERY_LOAD_INVALID));
    ASSERT_TRUE(win_recovery_status_retryable(WIN_RECOVERY_LOAD_NO_POOL));
    ASSERT_TRUE(win_recovery_status_retryable(WIN_RECOVERY_LOAD_NO_MEMORY));
    ASSERT_TRUE(win_recovery_status_retryable(WIN_RECOVERY_LOAD_IO));
}

UTEST(RecoverySched, DebounceAndHardDeadline)
{
    WinRecoverySched s = { 0 };
    win_recovery_sched_note_edit(&s, 0);
    ASSERT_TRUE(win_recovery_sched_next_ms(&s, 0) == 3000);
    ASSERT_FALSE(win_recovery_sched_should_write(&s, 2999));
    ASSERT_TRUE(win_recovery_sched_should_write(&s, 3000));

    win_recovery_sched_note_edit(&s, 2000);
    ASSERT_FALSE(win_recovery_sched_should_write(&s, 4999));
    ASSERT_TRUE(win_recovery_sched_should_write(&s, 5000));

    win_recovery_sched_reset(&s);
    for (uint64_t t = 0; t <= 14000; t += 2000)
        win_recovery_sched_note_edit(&s, t);
    ASSERT_FALSE(win_recovery_sched_should_write(&s, 14999));
    ASSERT_TRUE(win_recovery_sched_should_write(&s, 15000));
}

UTEST(RecoverySched, NextNeverUnderflows)
{
    WinRecoverySched s = { 0 };
    ASSERT_TRUE(win_recovery_sched_next_ms(&s, 100) == 0);
    win_recovery_sched_note_edit(&s, 100);
    ASSERT_TRUE(win_recovery_sched_next_ms(&s, 100) == 3100);
    ASSERT_TRUE(win_recovery_sched_next_ms(&s, 3000) == 3100);
    ASSERT_TRUE(win_recovery_sched_next_ms(&s, 20000) == 20000);
}

UTEST(RecoverySched, FailureRetriesAfterDebounce)
{
    WinRecoverySched s = { 0 };
    win_recovery_sched_note_edit(&s, 0);
    ASSERT_TRUE(win_recovery_sched_should_write(&s, 3000));
    win_recovery_sched_failed(&s, 3000);
    ASSERT_FALSE(win_recovery_sched_should_write(&s, 3000));
    ASSERT_TRUE(win_recovery_sched_should_write(&s, 6000));
    win_recovery_sched_written(&s);
    ASSERT_TRUE(win_recovery_sched_next_ms(&s, 6000) == 0);
    ASSERT_FALSE(win_recovery_sched_should_write(&s, 60000));
}

UTEST(RecoverySched, PauseLatchAndShrink)
{
    WinRecoverySched s = { 0 };
    win_recovery_sched_note_edit(&s, 0);
    uint64_t cap = WIN_REC_PERIODIC_MAX;
    ASSERT_EQ(WIN_REC_PAUSE,
              win_recovery_sched_tick(&s, true, cap, 1, 3000));
    ASSERT_TRUE(s.paused);
    ASSERT_FALSE(s.active);

    win_recovery_sched_note_edit(&s, 4000);
    ASSERT_EQ(WIN_REC_PAUSE,
              win_recovery_sched_tick(&s, true, cap, 1, 7000));
    ASSERT_TRUE(s.paused);

    win_recovery_sched_note_edit(&s, 7500);
    ASSERT_EQ(WIN_REC_WRITE,
              win_recovery_sched_tick(&s, true, 0, 1, 10500));
    ASSERT_FALSE(s.paused);
}

UTEST(RecoverySched, TickAndFlushDecisions)
{
    WinRecoverySched s = { 0 };
    ASSERT_EQ(WIN_REC_DROP, win_recovery_sched_tick(&s, false, 0, 0, 0));

    win_recovery_sched_note_edit(&s, 0);
    ASSERT_EQ(WIN_REC_NONE, win_recovery_sched_tick(&s, true, 0, 1, 100));
    ASSERT_EQ(WIN_REC_WRITE, win_recovery_sched_tick(&s, true, 0, 1, 3000));

    win_recovery_sched_written(&s);
    win_recovery_sched_note_edit(&s, 4000);
    ASSERT_EQ(WIN_REC_WRITE, win_recovery_sched_flush(&s, true, 0, 1));
    win_recovery_sched_written(&s);
    ASSERT_EQ(WIN_REC_NONE, win_recovery_sched_flush(&s, true, 0, 1));
    ASSERT_EQ(WIN_REC_DROP, win_recovery_sched_flush(&s, false, 0, 1));
}

UTEST(RecoverySched, SnapshotBound)
{
    ASSERT_TRUE(win_recovery_sched_snapshot_bound(0, 1) == 40);
    uint64_t cap = WIN_REC_PERIODIC_MAX;
    ASSERT_TRUE(win_recovery_sched_fits(cap - 40, 1, cap));
    ASSERT_FALSE(win_recovery_sched_fits(cap - 39, 1, cap));
    ASSERT_FALSE(win_recovery_sched_fits(0, UINT64_MAX, cap));
}

UTEST_F(RecFixture, SnapshotWithinBound)
{
    BrdDoc *doc = make_doc(utest_fixture->pool, "abc\ndef\n");
    ASSERT_TRUE(doc != NULL);
    size_t len = 0;
    uint8_t *snap = brd_doc_snapshot(doc, &len);
    ASSERT_TRUE(snap != NULL);
    uint64_t bound = win_recovery_sched_snapshot_bound(
        brd_doc_text_bytes(doc), (uint64_t)doc->line_count);
    ASSERT_TRUE((uint64_t)len <= bound);
    free(snap);
    close_doc(doc);
}

UTEST_F(RecFixture, WriteLocksUntilReleased)
{
    BrdDoc *doc = make_doc(utest_fixture->pool, "buffer");
    ASSERT_TRUE(doc != NULL);
    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, NULL));
    WCHAR tracked[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));

    WCHAR claim[MAX_PATH];
    ASSERT_FALSE(win_recovery_claim_next(NULL, claim));
    win_recovery_lock_release();
    ASSERT_TRUE(win_recovery_claim_next(NULL, claim));

    WCHAR back[MAX_PATH];
    ASSERT_TRUE(win_recovery_unclaim(claim, back));
    win_recovery_delete(back);
    close_doc(doc);
}

UTEST_F(RecFixture, RewriteKeepsLock)
{
    BrdDoc *doc = make_doc(utest_fixture->pool, "buffer");
    ASSERT_TRUE(doc != NULL);
    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, NULL));
    WCHAR tracked[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));

    WCHAR claim[MAX_PATH];
    ASSERT_FALSE(win_recovery_claim_next(NULL, claim));
    win_recovery_lock_release();
    ASSERT_TRUE(win_recovery_claim_next(NULL, claim));

    WCHAR back[MAX_PATH];
    ASSERT_TRUE(win_recovery_unclaim(claim, back));
    win_recovery_delete(back);
    close_doc(doc);
}

UTEST_F(RecFixture, NewNameMovesLock)
{
    BrdDoc *doc = make_doc(utest_fixture->pool, "buffer");
    ASSERT_TRUE(doc != NULL);
    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, NULL));
    WCHAR a[MAX_PATH] = L"";
    WCHAR b[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, a));
    ASSERT_TRUE(win_recovery_write(doc, &info, b));
    ASSERT_NE(0, wcscmp(a, b));

    WCHAR claim[MAX_PATH];
    ASSERT_TRUE(win_recovery_claim_next(NULL, claim));
    ASSERT_NE(0, wcscmp(claim, b));
    WCHAR probe[MAX_PATH];
    ASSERT_FALSE(win_recovery_claim_next(NULL, probe));

    WCHAR back[MAX_PATH];
    ASSERT_TRUE(win_recovery_unclaim(claim, back));
    ASSERT_EQ(0, wcscmp(back, a));
    win_recovery_delete(back);

    win_recovery_lock_release();
    ASSERT_TRUE(win_recovery_claim_next(NULL, claim));
    ASSERT_TRUE(win_recovery_unclaim(claim, back));
    win_recovery_delete(back);
    close_doc(doc);
}

UTEST_F(RecFixture, DeleteReleasesLock)
{
    BrdDoc *doc = make_doc(utest_fixture->pool, "buffer");
    ASSERT_TRUE(doc != NULL);
    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, NULL));
    WCHAR tracked[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));

    WCHAR backup[MAX_PATH];
    ASSERT_TRUE(swprintf(backup, MAX_PATH, L"%ls.copy", tracked) > 0);
    ASSERT_TRUE(CopyFileW(tracked, backup, FALSE));
    ASSERT_TRUE(win_recovery_delete(tracked));
    ASSERT_TRUE(CopyFileW(backup, tracked, FALSE));

    WCHAR claim[MAX_PATH];
    ASSERT_TRUE(win_recovery_claim_next(NULL, claim));
    WCHAR back[MAX_PATH];
    ASSERT_TRUE(win_recovery_unclaim(claim, back));
    win_recovery_delete(back);
    DeleteFileW(backup);
    close_doc(doc);
}

UTEST_F(RecFixture, CleanupSkipsLocked)
{
    BrdDoc *doc = make_doc(utest_fixture->pool, "buffer");
    ASSERT_TRUE(doc != NULL);
    RecoveryInfo info;
    ASSERT_TRUE(fill_info(&info, NULL));
    WCHAR tracked[MAX_PATH] = L"";
    ASSERT_TRUE(win_recovery_write(doc, &info, tracked));

    static const char junk[64] = { 0 };
    ASSERT_TRUE(write_bytes(tracked, junk, (DWORD)sizeof junk));

    WCHAR bad[MAX_PATH];
    ASSERT_TRUE(swprintf(bad, MAX_PATH, L"%ls.bad", tracked) > 0);
    win_recovery_cleanup();
    ASSERT_TRUE(GetFileAttributesW(tracked) != INVALID_FILE_ATTRIBUTES);
    ASSERT_EQ(INVALID_FILE_ATTRIBUTES, GetFileAttributesW(bad));

    win_recovery_lock_release();
    win_recovery_delete(tracked);
    close_doc(doc);
}

/* A real second process owns the container: the claim scan must see the
 * named mutex across processes and skip it until that process is gone. */
UTEST_F(RecFixture, LiveContainerSkippedAcrossProcesses)
{
    WCHAR sig[128], stop[128];
    unsigned id = (unsigned)GetCurrentProcessId();
    ASSERT_TRUE(swprintf(sig, ARRAYSIZE(sig), L"Local\\Bred4RecTest-%u-sig",
                         id) > 0);
    ASSERT_TRUE(swprintf(stop, ARRAYSIZE(stop), L"Local\\Bred4RecTest-%u-stop",
                         id) > 0);
    HANDLE hs = CreateEventW(NULL, FALSE, FALSE, sig);
    HANDLE hw = CreateEventW(NULL, FALSE, FALSE, stop);
    ASSERT_TRUE(hs != NULL);
    ASSERT_TRUE(hw != NULL);

    WCHAR exe[MAX_PATH];
    ASSERT_TRUE(GetModuleFileNameW(NULL, exe, MAX_PATH) > 0);
    WCHAR cmd[MAX_PATH + 256];
    ASSERT_TRUE(swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" --hold %ls %ls",
                         exe, sig, stop) > 0);

    STARTUPINFOW si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    ASSERT_TRUE(CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL,
                               &si, &pi) != 0);
    CloseHandle(pi.hThread);

    ASSERT_TRUE(WaitForSingleObject(hs, 15000) == WAIT_OBJECT_0);

    WCHAR claim[MAX_PATH];
    ASSERT_FALSE(win_recovery_claim_next(NULL, claim));
    ASSERT_EQ(1u, count_brd(utest_fixture->dir));

    SetEvent(hw);
    ASSERT_TRUE(WaitForSingleObject(pi.hProcess, 15000) == WAIT_OBJECT_0);
    CloseHandle(pi.hProcess);

    ASSERT_TRUE(win_recovery_claim_next(NULL, claim));
    WCHAR back[MAX_PATH];
    ASSERT_TRUE(win_recovery_unclaim(claim, back));
    win_recovery_delete(back);

    CloseHandle(hs);
    CloseHandle(hw);
}

/* --hold <signal-event> <stop-event>: write one container, hold its
 * liveness mutex until the parent asks it to stop, then exit and leave
 * the file behind (a crashed owner). */
static int recovery_hold_child(const char *sig_arg, const char *stop_arg)
{
    WCHAR sig[128], stop[128];
    if (!sig_arg || !stop_arg) return 2;
    if (mbstowcs(sig, sig_arg, ARRAYSIZE(sig)) == (size_t)-1) return 2;
    if (mbstowcs(stop, stop_arg, ARRAYSIZE(stop)) == (size_t)-1) return 2;

    FloPool *pool = flo_pool_create(4, test_vmem_ops());
    if (!pool) return 3;
    BrdDoc *doc = make_doc(pool, "live child buffer");
    if (!doc) {
        flo_pool_destroy(pool);
        return 3;
    }

    RecoveryInfo info;
    fill_info(&info, NULL);
    WCHAR tracked[MAX_PATH] = L"";
    bool wrote = win_recovery_write(doc, &info, tracked);

    HANDLE hs = OpenEventW(EVENT_MODIFY_STATE, FALSE, sig);
    HANDLE hw = OpenEventW(SYNCHRONIZE, FALSE, stop);
    if (wrote && hs) SetEvent(hs);
    if (hw) WaitForSingleObject(hw, 10000);
    if (hs) CloseHandle(hs);
    if (hw) CloseHandle(hw);

    win_recovery_lock_release();
    close_doc(doc);
    flo_pool_destroy(pool);
    return wrote ? 0 : 1;
}

UTEST_F(RecFixture, ClaimPathValidator)
{
    WCHAR claim[MAX_PATH];
    ASSERT_TRUE(swprintf(claim, MAX_PATH, L"%ls\\rec-1-2-0.brd.123.claim",
                         utest_fixture->dir) > 0);
    ASSERT_TRUE(win_recovery_claim_path_valid(claim));

    WCHAR bad[MAX_PATH];
    ASSERT_TRUE(swprintf(bad, MAX_PATH, L"%ls\\sub\\rec-1-2-0.brd.123.claim",
                         utest_fixture->dir) > 0);
    ASSERT_FALSE(win_recovery_claim_path_valid(bad));

    ASSERT_TRUE(swprintf(bad, MAX_PATH, L"%ls\\rec-1-2-0.brd.123.txt",
                         utest_fixture->dir) > 0);
    ASSERT_FALSE(win_recovery_claim_path_valid(bad));

    ASSERT_TRUE(swprintf(bad, MAX_PATH, L"%ls\\rec-1-2-0.brd.claim.123.claim",
                         utest_fixture->dir) > 0);
    ASSERT_FALSE(win_recovery_claim_path_valid(bad));

    ASSERT_TRUE(swprintf(bad, MAX_PATH, L"%ls\\..\\rec-1-2-0.brd.123.claim",
                         utest_fixture->dir) > 0);
    ASSERT_FALSE(win_recovery_claim_path_valid(bad));

    ASSERT_FALSE(win_recovery_claim_path_valid(L"rec-1-2-0.brd.123.claim"));
    ASSERT_FALSE(win_recovery_claim_path_valid(NULL));
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
#ifdef _DEBUG
    quiet_crt();
#endif
    win_log_init();
    setvbuf(stdout, NULL, _IONBF, 0);
    int rc;
    if (argc >= 4 && strcmp(argv[1], "--hold") == 0)
        rc = recovery_hold_child(argv[2], argv[3]);
    else
        rc = utest_main(argc, argv);
    win_log_shutdown();
    return rc;
}
