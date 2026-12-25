#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_session_win32.c — WinSession ownership and the dirty rule
 * without any window: installs close the outgoing doc/file pair, the
 * 24.10 rule survives save/undo, a recovery install starts dirty, the
 * recovery record round-trips, and destroy leaves the pool empty.
 */

#include <windows.h>
#include "utest.h"
#include "core/flo_pool.h"
#include "core/brd_doc.h"
#include "core/lex/brd_lex.h"
#include "core/diag/brd_diag_internal.h"
#include "platform/win32/win_session.h"
#include "platform/win32/win_log.h"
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

struct SessionFixture {
    WCHAR      dir[MAX_PATH];
    FloPool   *pool;
    WinSession s;
};

UTEST_F_SETUP(SessionFixture)
{
    WCHAR tmp[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    ASSERT_TRUE(n > 0 && n < MAX_PATH);

    static unsigned seq;
    int k = swprintf(utest_fixture->dir, MAX_PATH, L"%lsbred4_ses_%lu_%u",
                     tmp, (unsigned long)GetCurrentProcessId(), ++seq);
    ASSERT_TRUE(k > 0 && k < MAX_PATH);
    if (!CreateDirectoryW(utest_fixture->dir, NULL))
        ASSERT_EQ((DWORD)ERROR_ALREADY_EXISTS, GetLastError());

    utest_fixture->pool = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(utest_fixture->pool != NULL);
    win_session_init(&utest_fixture->s);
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

UTEST_F_TEARDOWN(SessionFixture)
{
    (void)utest_result;
    win_session_destroy(&utest_fixture->s);
    brd_schema_release_all();
    if (utest_fixture->pool) {
        size_t live = 0, bytes = 0;
        flo_live_state(utest_fixture->pool, &live, &bytes);
        ASSERT_EQ(0, live);
        ASSERT_EQ(0, bytes);
        flo_self_test(utest_fixture->pool, false);
        flo_pool_destroy(utest_fixture->pool);
    }
    remove_tree(utest_fixture->dir);
}

static bool path_in(const WCHAR *dir, const WCHAR *name, WCHAR out[MAX_PATH])
{
    int k = swprintf(out, MAX_PATH, L"%ls\\%ls", dir, name);
    return k > 0 && k < MAX_PATH;
}

static bool write_all(const WCHAR *path, const char *text)
{
    DWORD len = (DWORD)strlen(text);
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = WriteFile(h, text, len, &written, NULL) != FALSE
           && written == len;
    CloseHandle(h);
    return ok;
}

static bool append_all(const WCHAR *path, const char *text)
{
    DWORD len = (DWORD)strlen(text);
    HANDLE h = CreateFileW(path, FILE_APPEND_DATA, 0, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = WriteFile(h, text, len, &written, NULL) != FALSE
           && written == len;
    CloseHandle(h);
    return ok;
}

static BrdDoc *make_doc(FloPool *pool, const char *text, BrdFile **out_file)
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
    if (!doc) {
        brd_file_close(file);
        return NULL;
    }
    if (out_file) *out_file = file;
    return doc;
}

static BrdDoc *make_doc_bytes(FloPool *pool, const char *bytes, size_t len,
                              BrdFile **out_file)
{
    uint8_t *buf = (uint8_t *)malloc(len + 2);
    if (!buf) return NULL;
    memcpy(buf, bytes, len);
    buf[len] = 0;
    buf[len + 1] = 0;
    BrdFile *file = brd_file_from_mem_enc(buf, len, BRD_ENC_UTF8);
    if (!file) return NULL;
    BrdDoc *doc = brd_doc_from_file(file, pool);
    if (!doc) {
        brd_file_close(file);
        return NULL;
    }
    if (out_file) *out_file = file;
    return doc;
}

static void edit_one(BrdDoc *doc)
{
    BrdEditInfo ei;
    memset(&ei, 0, sizeof(ei));
    int row = 0, col = 0;
    brd_doc_insert_cp(doc, 0, 0, 'A', &ei, &row, &col);
}

static bool undo_all(BrdDoc *doc)
{
    for (int guard = 0; doc->hist.pos > 0; guard++) {
        if (guard > 1000) return false;
        BrdEditInfo ei;
        int row = 0, col = 0;
        bool more = false;
        memset(&ei, 0, sizeof(ei));
        if (!brd_doc_undo(doc, &ei, &row, &col, &more, NULL, NULL))
            return false;
    }
    return true;
}

static bool undo_one(BrdDoc *doc)
{
    BrdEditInfo ei;
    int row = 0, col = 0;
    bool more = false;
    memset(&ei, 0, sizeof(ei));
    return brd_doc_undo(doc, &ei, &row, &col, &more, NULL, NULL);
}

static bool redo_one(BrdDoc *doc)
{
    BrdEditInfo ei;
    int row = 0, col = 0;
    bool more = false;
    memset(&ei, 0, sizeof(ei));
    return brd_doc_redo(doc, &ei, &row, &col, &more, NULL, NULL);
}

UTEST_F(SessionFixture, NewIsClean)
{
    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    win_session_install_new(&utest_fixture->s, doc);

    ASSERT_TRUE(utest_fixture->s.doc == doc);
    ASSERT_TRUE(utest_fixture->s.file == NULL);
    ASSERT_TRUE(doc->file == NULL);
    ASSERT_FALSE(win_session_dirty(&utest_fixture->s));
    ASSERT_FALSE(utest_fixture->s.meta.saved_once);
    ASSERT_EQ(0, wcscmp(utest_fixture->s.meta.path, L""));
    ASSERT_EQ(0, wcscmp(utest_fixture->s.meta.canon, L""));
    ASSERT_EQ(BRD_ENC_AUTO, utest_fixture->s.meta.mru_encoding);
    ASSERT_EQ(BRD_ENC_UTF8, utest_fixture->s.meta.encoding);
    ASSERT_EQ(BRD_EOL_NONE, utest_fixture->s.meta.eol_policy);
    ASSERT_FALSE(utest_fixture->s.meta.bom);
    ASSERT_EQ(BRD_EOL_CRLF, doc->paste_eol);
}

/* The print menu items gray out through this shim. */
UTEST_F(SessionFixture, HasTextShim)
{
    ASSERT_FALSE(win_session_has_text(NULL));
    ASSERT_FALSE(win_session_has_text(&utest_fixture->s));

    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    win_session_install_new(&utest_fixture->s, doc);
    ASSERT_FALSE(win_session_has_text(&utest_fixture->s));

    edit_one(doc);
    ASSERT_TRUE(win_session_has_text(&utest_fixture->s));
}

struct ReplaceProbe {
    WinSession *s;
    BrdDoc     *expect_doc;
    int         calls;
    bool        doc_still_installed;
    uint32_t    first_line_len;
};

static void replace_probe(void *ud)
{
    struct ReplaceProbe *p = (struct ReplaceProbe *)ud;
    p->calls++;
    p->doc_still_installed = p->s->doc == p->expect_doc;
    if (p->s->doc)
        p->first_line_len = brd_doc_line_len(p->s->doc, 0);
}

UTEST_F(SessionFixture, ReplaceHookRunsBeforeClose)
{
    BrdDoc *first = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(first != NULL);
    win_session_install_new(&utest_fixture->s, first);

    struct ReplaceProbe probe = { &utest_fixture->s, first, 0, false, 0 };
    win_session_set_replace_hook(&utest_fixture->s, replace_probe, &probe);

    BrdDoc *second = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(second != NULL);
    win_session_install_new(&utest_fixture->s, second);

    ASSERT_EQ(1, probe.calls);
    ASSERT_TRUE(probe.doc_still_installed);
    ASSERT_TRUE(utest_fixture->s.doc == second);
    win_session_set_replace_hook(&utest_fixture->s, NULL, NULL);
}

UTEST_F(SessionFixture, EditUndoBeforeFirstSaveStaysDirty)
{
    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    win_session_install_new(&utest_fixture->s, doc);

    edit_one(doc);
    ASSERT_TRUE(doc->hist.pos > 0);
    ASSERT_TRUE(win_session_note_doc_changed(&utest_fixture->s));
    ASSERT_TRUE(win_session_dirty(&utest_fixture->s));

    /* the core rule counts content versions: undo bumps it as well */
    ASSERT_TRUE(undo_all(doc));
    ASSERT_EQ(0, doc->hist.pos);
    ASSERT_FALSE(win_session_note_doc_changed(&utest_fixture->s));
    ASSERT_TRUE(win_session_dirty(&utest_fixture->s));
}

UTEST_F(SessionFixture, SaveCommitsAndSticks)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"saved.txt", path));
    ASSERT_TRUE(write_all(path, "abc"));

    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    win_session_install_new(&utest_fixture->s, doc);
    edit_one(doc);
    ASSERT_TRUE(win_session_note_doc_changed(&utest_fixture->s));
    ASSERT_TRUE(win_session_dirty(&utest_fixture->s));

    win_session_save_committed(&utest_fixture->s, path, BRD_ENC_CP1251,
                               true, BRD_EOL_LF);
    ASSERT_FALSE(win_session_dirty(&utest_fixture->s));
    ASSERT_TRUE(utest_fixture->s.meta.saved_once);
    ASSERT_FALSE(utest_fixture->s.meta.has_notified);
    ASSERT_EQ(0, wcscmp(utest_fixture->s.meta.path, path));
    ASSERT_TRUE(utest_fixture->s.meta.canon[0] != 0);
    ASSERT_EQ(BRD_ENC_CP1251, utest_fixture->s.meta.encoding);
    ASSERT_EQ(BRD_ENC_CP1251, utest_fixture->s.meta.mru_encoding);
    ASSERT_TRUE(utest_fixture->s.meta.bom);
    ASSERT_EQ(BRD_EOL_LF, utest_fixture->s.meta.eol_policy);
    ASSERT_EQ(BRD_EOL_LF, doc->paste_eol);
    ASSERT_TRUE(utest_fixture->s.meta.disk.exists);
    ASSERT_EQ((size_t)3, utest_fixture->s.meta.disk.size);
    ASSERT_TRUE(win_session_disk_matches(
        &utest_fixture->s, &utest_fixture->s.meta.disk));

    edit_one(doc);
    ASSERT_TRUE(win_session_note_doc_changed(&utest_fixture->s));
    ASSERT_TRUE(win_session_dirty(&utest_fixture->s));

    ASSERT_TRUE(undo_one(doc));
    ASSERT_TRUE(win_session_note_doc_changed(&utest_fixture->s));
    ASSERT_FALSE(win_session_dirty(&utest_fixture->s));
    ASSERT_TRUE(redo_one(doc));
    ASSERT_TRUE(win_session_note_doc_changed(&utest_fixture->s));
    ASSERT_TRUE(win_session_dirty(&utest_fixture->s));

    ASSERT_TRUE(undo_all(doc));
    ASSERT_EQ(0, doc->hist.pos);
    ASSERT_FALSE(win_session_note_doc_changed(&utest_fixture->s));
    ASSERT_TRUE(win_session_dirty(&utest_fixture->s));
}

UTEST_F(SessionFixture, InstallFileFillsMeta)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"doc.txt", path));
    ASSERT_TRUE(write_all(path, "abc"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "abc", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);

    WCHAR slash_path[MAX_PATH];
    wcscpy(slash_path, path);
    for (WCHAR *p = slash_path; *p; p++)
        if (*p == L'\\') *p = L'/';

    win_session_install_file(&utest_fixture->s, file, doc, slash_path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_TRUE(utest_fixture->s.doc == doc);
    ASSERT_TRUE(utest_fixture->s.file == file);
    ASSERT_TRUE(doc->file == file);
    ASSERT_EQ(0, wcscmp(utest_fixture->s.meta.path, path));
    ASSERT_TRUE(utest_fixture->s.meta.canon[0] != 0);
    ASSERT_FALSE(win_session_dirty(&utest_fixture->s));
    ASSERT_FALSE(utest_fixture->s.meta.saved_once);
    ASSERT_EQ(BRD_ENC_UTF8, utest_fixture->s.meta.encoding);
    ASSERT_FALSE(utest_fixture->s.meta.bom);
    ASSERT_EQ(BRD_EOL_NONE, utest_fixture->s.meta.eol_policy);
    ASSERT_EQ(BRD_ENC_AUTO, utest_fixture->s.meta.mru_encoding);
    ASSERT_TRUE(utest_fixture->s.meta.disk.exists);
    ASSERT_EQ((size_t)3, utest_fixture->s.meta.disk.size);

    WinFileStat cur = win_file_stat(path);
    ASSERT_TRUE(win_session_disk_matches(&utest_fixture->s, &cur));

    edit_one(doc);
    ASSERT_TRUE(win_session_note_doc_changed(&utest_fixture->s));
    ASSERT_TRUE(win_session_dirty(&utest_fixture->s));
    ASSERT_TRUE(undo_one(doc));
    ASSERT_TRUE(win_session_note_doc_changed(&utest_fixture->s));
    ASSERT_FALSE(win_session_dirty(&utest_fixture->s));

    ASSERT_TRUE(append_all(path, "d"));
    cur = win_file_stat(path);
    ASSERT_FALSE(win_session_disk_matches(&utest_fixture->s, &cur));
}

UTEST_F(SessionFixture, InstallFileSniffsLanguage)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"notes.txt", path));
    ASSERT_TRUE(write_all(path, "<?php echo 1;"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "<?php echo 1;", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_PHP, (int)brd_lex_lang(doc));
    ASSERT_EQ(BRD_LANG_PHP, (int)utest_fixture->s.auto_lang);
}

UTEST_F(SessionFixture, InstallFileSniffsWinscp)
{
    static const char k_text[] =
        "# comment\noption batch abort\nopen sftp://host\n";
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"upload.txt", path));
    ASSERT_TRUE(write_all(path, k_text));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, k_text, &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_WINSCP, (int)brd_lex_lang(doc));
    ASSERT_EQ(BRD_LANG_WINSCP, (int)utest_fixture->s.auto_lang);
}

UTEST_F(SessionFixture, InstallFileCmakeExactName)
{
    static const char k_text[] = "cmake_minimum_required(VERSION 3.20)\n";
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"CMakeLists.txt", path));
    ASSERT_TRUE(write_all(path, k_text));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, k_text, &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_CMAKE, (int)brd_lex_lang(doc));
    ASSERT_EQ(BRD_LANG_CMAKE, (int)utest_fixture->s.auto_lang);
}

UTEST_F(SessionFixture, InstallFileRegExtension)
{
    static const char k_text[] =
        "Windows Registry Editor Version 5.00\n[HKEY_CURRENT_USER]\n";
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"tweak.reg", path));
    ASSERT_TRUE(write_all(path, k_text));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, k_text, &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_REG, (int)brd_lex_lang(doc));
    ASSERT_EQ(BRD_LANG_REG, (int)utest_fixture->s.auto_lang);
}

UTEST_F(SessionFixture, DiagnosticsToggle)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"doc.json", path));
    ASSERT_TRUE(write_all(path, "{\"a\": 1,}\n"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "{\"a\": 1,}\n", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_JSON, (int)brd_lex_lang(doc));
    ASSERT_TRUE(doc->diag != NULL);
    ASSERT_TRUE(brd_diag_pending(doc));

    ASSERT_TRUE(win_session_configure_diagnostics(&utest_fixture->s, false,
                                                   BRD_DIAG_MAX_SPANS_DEFAULT));
    ASSERT_TRUE(doc->diag == NULL);
    ASSERT_FALSE(win_session_configure_diagnostics(&utest_fixture->s, false,
                                                    BRD_DIAG_MAX_SPANS_DEFAULT));

    ASSERT_TRUE(win_session_configure_diagnostics(&utest_fixture->s, true, 2));
    ASSERT_TRUE(doc->diag != NULL);
    ASSERT_FALSE(win_session_configure_diagnostics(&utest_fixture->s, true, 2));
}

UTEST_F(SessionFixture, DiagnosticsHtml)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"doc.html", path));
    ASSERT_TRUE(write_all(path, "<div></div>\n"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "<div></div>\n", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_HTML, (int)brd_lex_lang(doc));
    ASSERT_TRUE(doc->diag != NULL);
    ASSERT_EQ(BRD_DIAG_HTML, (int)utest_fixture->s.diag_lang);

    ASSERT_TRUE(win_session_configure_diagnostics(&utest_fixture->s, false,
                                                   BRD_DIAG_MAX_SPANS_DEFAULT));
    ASSERT_TRUE(doc->diag == NULL);
}

UTEST_F(SessionFixture, DiagnosticsXml)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"doc.xml", path));
    ASSERT_TRUE(write_all(path, "<a/>\n"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "<a/>\n", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_XML, (int)brd_lex_lang(doc));
    ASSERT_TRUE(doc->diag != NULL);
    ASSERT_EQ(BRD_DIAG_XML, (int)utest_fixture->s.diag_lang);
}

UTEST_F(SessionFixture, DiagnosticsCss)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"doc.css", path));
    ASSERT_TRUE(write_all(path, "a { color: red }\n"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "a { color: red }\n", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_CSS, (int)brd_lex_lang(doc));
    ASSERT_TRUE(doc->diag != NULL);
    ASSERT_EQ(BRD_DIAG_CSS, (int)utest_fixture->s.diag_lang);
}

UTEST_F(SessionFixture, DiagnosticsCsv)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"doc.csv", path));
    ASSERT_TRUE(write_all(path, "a,b\n1,2\n"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "a,b\n1,2\n", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_CSV, (int)brd_lex_lang(doc));
    ASSERT_TRUE(doc->diag != NULL);
    ASSERT_EQ(BRD_DIAG_CSV, (int)utest_fixture->s.diag_lang);
    ASSERT_EQ(BRD_DIAG_CSV_COMMA, (int)utest_fixture->s.diag_mode);
}

UTEST_F(SessionFixture, DiagnosticsBat)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"doc.bat", path));
    ASSERT_TRUE(write_all(path, "@echo off\n:start\n"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "@echo off\n:start\n", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_BAT, (int)brd_lex_lang(doc));
    ASSERT_TRUE(doc->diag != NULL);
    ASSERT_EQ(BRD_DIAG_BAT, (int)utest_fixture->s.diag_lang);
}

UTEST_F(SessionFixture, DiagnosticsReg)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"doc.reg", path));
    ASSERT_TRUE(write_all(path,
        "Windows Registry Editor Version 5.00\n"
        "[HKEY_CURRENT_USER\\X]\n"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool,
        "Windows Registry Editor Version 5.00\n"
        "[HKEY_CURRENT_USER\\X]\n", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_REG, (int)brd_lex_lang(doc));
    ASSERT_TRUE(doc->diag != NULL);
    ASSERT_EQ(BRD_DIAG_REG, (int)utest_fixture->s.diag_lang);
}

UTEST_F(SessionFixture, DiagnosticsSchemaBuiltin)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"package.json", path));
    ASSERT_TRUE(write_all(path, "{\n  \"name\": \"x\"\n}\n"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool,
                           "{\n  \"name\": \"x\"\n}\n", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_DIAG_JSON, (int)utest_fixture->s.diag_lang);
    ASSERT_STREQ("builtin:package.json", utest_fixture->s.diag_schema_key);
    ASSERT_TRUE(doc->diag != NULL && doc->diag->schema != NULL);
}

UTEST_F(SessionFixture, DiagnosticsSchemaLocal)
{
    WCHAR sch_path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"cfg.schema.json", sch_path));
    ASSERT_TRUE(write_all(sch_path,
                          "{\"type\":\"object\",\"properties\":"
                          "{\"v\":{\"type\":\"number\"}}}"));
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"cfg.json", path));
    ASSERT_TRUE(write_all(path,
                          "{\n  \"$schema\": \"./cfg.schema.json\",\n"
                          "  \"v\": \"bad\"\n}\n"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool,
                           "{\n  \"$schema\": \"./cfg.schema.json\",\n"
                           "  \"v\": \"bad\"\n}\n", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_DIAG_JSON, (int)utest_fixture->s.diag_lang);
    ASSERT_TRUE(strncmp(utest_fixture->s.diag_schema_key, "local:", 6) == 0);
    ASSERT_TRUE(doc->diag != NULL && doc->diag->schema != NULL);
}

UTEST_F(SessionFixture, DiagnosticsSchemaTooLargeIgnored)
{
    WCHAR sch_path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"big.schema.json", sch_path));
    const size_t n = 1024u * 1024u + 16u;
    char *text = (char *)malloc(n + 1);
    ASSERT_TRUE(text != NULL);
    static const char head[] = "{\"type\":\"object\"}";
    const size_t h = sizeof head - 1u;
    memcpy(text, head, h);
    memset(text + h, ' ', n - h);
    text[n] = 0;
    ASSERT_TRUE(write_all(sch_path, text));
    free(text);

    static const char doc_text[] =
        "{\n  \"$schema\": \"./big.schema.json\",\n  \"v\": 1\n}\n";
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"big.json", path));
    ASSERT_TRUE(write_all(path, doc_text));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, doc_text, &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_DIAG_JSON, (int)utest_fixture->s.diag_lang);
    ASSERT_EQ(0, utest_fixture->s.diag_schema_key[0]);
}

UTEST_F(SessionFixture, DiagnosticsSchemaRemoteIgnored)
{
    /* UNC in both slash forms must be refused before any read: the
     * address is non-routable, so a read attempt would stall the test. */
    static const char *values[] = {
        "\\\\\\\\10.255.255.1\\\\share\\\\x.json",
        "//10.255.255.1/share/x.json",
    };
    for (size_t i = 0; i < sizeof values / sizeof values[0]; i++) {
        char doc_text[256];
        snprintf(doc_text, sizeof doc_text,
                 "{\n  \"$schema\": \"%s\",\n  \"v\": 1\n}\n", values[i]);
        WCHAR path[MAX_PATH];
        ASSERT_TRUE(path_in(utest_fixture->dir, L"remote.json", path));
        ASSERT_TRUE(write_all(path, doc_text));

        BrdFile *file = NULL;
        BrdDoc *doc = make_doc(utest_fixture->pool, doc_text, &file);
        ASSERT_TRUE(doc != NULL && file != NULL);
        win_session_install_file(&utest_fixture->s, file, doc, path,
                                 BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL,
                                 NULL);
        ASSERT_EQ(BRD_DIAG_JSON, (int)utest_fixture->s.diag_lang);
        ASSERT_EQ(0, utest_fixture->s.diag_schema_key[0]);
    }
}

UTEST_F(SessionFixture, DiagnosticsLanguageSwitchWhileDisabled)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"switch.json", path));
    ASSERT_TRUE(write_all(path, "{\"a\": 1}\n"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "{\"a\": 1}\n", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_DIAG_JSON, (int)utest_fixture->s.diag_lang);

    ASSERT_TRUE(win_session_configure_diagnostics(&utest_fixture->s, false,
                                                   BRD_DIAG_MAX_SPANS_DEFAULT));
    ASSERT_TRUE(doc->diag == NULL);
    ASSERT_TRUE(win_session_set_language(&utest_fixture->s, BRD_LANG_HTML));
    ASSERT_TRUE(doc->diag == NULL);
    ASSERT_EQ(BRD_DIAG_HTML, (int)utest_fixture->s.diag_lang);

    ASSERT_TRUE(win_session_configure_diagnostics(&utest_fixture->s, true,
                                                   BRD_DIAG_MAX_SPANS_DEFAULT));
    ASSERT_TRUE(doc->diag != NULL);
    ASSERT_EQ(BRD_DIAG_HTML, (int)utest_fixture->s.diag_lang);
}

UTEST_F(SessionFixture, InstallFileCsvDialects)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"data.csv", path));
    ASSERT_TRUE(write_all(path, "a;b;c"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "a;b;c", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_SCSV, (int)brd_lex_lang(doc));

    WCHAR path2[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"data2.csv", path2));
    ASSERT_TRUE(write_all(path2, "a\tb\tc"));
    file = NULL;
    doc = make_doc(utest_fixture->pool, "a\tb\tc", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path2,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_TSV, (int)brd_lex_lang(doc));

    WCHAR path3[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"data3.csv", path3));
    ASSERT_TRUE(write_all(path3, "a,b,c"));
    file = NULL;
    doc = make_doc(utest_fixture->pool, "a,b,c", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path3,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_CSV, (int)brd_lex_lang(doc));
}

UTEST_F(SessionFixture, BinaryUnityAssetStaysPlain)
{
    static const char k_bin[] = {
        '%', 'Y', 'A', 'M', 'L', ' ', '1', '.', '1', '\n',
        'k', ':', ' ', 'v', '\n', 0, 0, 1, 2, 3,
    };
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"scene.asset", path));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc_bytes(utest_fixture->pool, k_bin,
                                 sizeof(k_bin), &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    ASSERT_TRUE(file->is_binary);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_NONE, (int)brd_lex_lang(doc));
    ASSERT_EQ(BRD_LANG_NONE, (int)utest_fixture->s.auto_lang);
    win_session_set_language_auto(&utest_fixture->s);
    ASSERT_EQ(BRD_LANG_NONE, (int)brd_lex_lang(doc));
    ASSERT_EQ(BRD_LANG_NONE, (int)utest_fixture->s.auto_lang);
}

UTEST_F(SessionFixture, BinaryAssetManualLangWins)
{
    static const char k_bin[] = {
        '%', 'Y', 'A', 'M', 'L', ' ', '1', '.', '1', '\n', 0, 0, 1,
    };
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"scene.asset", path));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc_bytes(utest_fixture->pool, k_bin,
                                 sizeof(k_bin), &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, "yaml",
                             NULL);
    ASSERT_EQ(BRD_LANG_YAML, (int)brd_lex_lang(doc));
    ASSERT_EQ(BRD_LANG_NONE, (int)utest_fixture->s.auto_lang);
}

UTEST_F(SessionFixture, TextUnityAssetIsYaml)
{
    static const char k_text[] =
        "%YAML 1.1\n--- !u!1 &1\nGameObject:\n  m_Name: Cube\n";
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"scene.unity", path));
    ASSERT_TRUE(write_all(path, k_text));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, k_text, &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_YAML, (int)brd_lex_lang(doc));
    ASSERT_EQ(BRD_LANG_YAML, (int)utest_fixture->s.auto_lang);
}

UTEST_F(SessionFixture, PerFileLangBeatsSniff)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"notes.txt", path));
    ASSERT_TRUE(write_all(path, "<?php echo 1;"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "<?php echo 1;", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, "json", NULL);
    ASSERT_STREQ("json", utest_fixture->s.meta.lang);
    ASSERT_EQ(BRD_LANG_JSON, (int)brd_lex_lang(doc));
    ASSERT_EQ(BRD_LANG_NONE, (int)utest_fixture->s.auto_lang);

    BrdFile *file2 = NULL;
    BrdDoc *doc2 = make_doc(utest_fixture->pool, "<?php echo 1;", &file2);
    ASSERT_TRUE(doc2 != NULL && file2 != NULL);
    win_session_install_file(&utest_fixture->s, file2, doc2, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, "none", NULL);
    ASSERT_STREQ("none", utest_fixture->s.meta.lang);
    ASSERT_EQ(BRD_LANG_NONE, (int)brd_lex_lang(doc2));
}

UTEST_F(SessionFixture, SetLanguagePersistsInRecovery)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"doc.txt", path));
    ASSERT_TRUE(write_all(path, "abc"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "abc", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_TRUE(win_session_set_language(&utest_fixture->s, BRD_LANG_CSS));
    ASSERT_STREQ("css", utest_fixture->s.meta.lang);
    ASSERT_EQ(BRD_LANG_CSS, (int)brd_lex_lang(doc));
    ASSERT_EQ(BRD_LANG_NONE, (int)utest_fixture->s.auto_lang);

    RecoveryInfo info;
    memset(&info, 0, sizeof info);
    win_session_fill_recovery_info(&utest_fixture->s, &info);
    ASSERT_STREQ("css", info.lang);
}

UTEST_F(SessionFixture, SaveAsRedetectsAutoLanguage)
{
    WCHAR path[MAX_PATH], next[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"source.txt", path));
    ASSERT_TRUE(write_all(path, "<?php echo 1;"));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"target.cmake", next));
    ASSERT_TRUE(write_all(next, ""));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "<?php echo 1;", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(BRD_LANG_PHP, (int)brd_lex_lang(doc));
    ASSERT_EQ(BRD_LANG_PHP, (int)utest_fixture->s.auto_lang);

    win_session_save_committed(&utest_fixture->s, next, BRD_ENC_UTF8,
                               false, BRD_EOL_NONE);
    ASSERT_EQ(BRD_LANG_CMAKE, (int)utest_fixture->s.auto_lang);
    ASSERT_EQ(BRD_LANG_CMAKE, (int)brd_lex_lang(doc));
}

UTEST_F(SessionFixture, SaveAsKeepsManualLanguage)
{
    WCHAR path[MAX_PATH], next[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"source2.txt", path));
    ASSERT_TRUE(write_all(path, "<?php echo 1;"));
    ASSERT_TRUE(path_in(utest_fixture->dir, L"target2.cmake", next));
    ASSERT_TRUE(write_all(next, ""));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "<?php echo 1;", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_TRUE(win_session_set_language(&utest_fixture->s, BRD_LANG_CSS));
    ASSERT_EQ(BRD_LANG_NONE, (int)utest_fixture->s.auto_lang);

    win_session_save_committed(&utest_fixture->s, next, BRD_ENC_UTF8,
                               false, BRD_EOL_NONE);
    ASSERT_EQ(BRD_LANG_NONE, (int)utest_fixture->s.auto_lang);
    ASSERT_EQ(BRD_LANG_CSS, (int)brd_lex_lang(doc));
}

/* Reload passes s->meta.path itself into install_file: the meta reset
 * must not wipe the source before it is copied (the path used to come
 * out empty and "Reload As" grayed itself out). */
UTEST_F(SessionFixture, InstallFileAcceptsSelfPath)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"self.txt", path));
    ASSERT_TRUE(write_all(path, "abc"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "abc", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);

    BrdFile *file2 = NULL;
    BrdDoc *doc2 = make_doc(utest_fixture->pool, "abc", &file2);
    ASSERT_TRUE(doc2 != NULL && file2 != NULL);
    win_session_install_file(&utest_fixture->s, file2, doc2,
                             utest_fixture->s.meta.path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_EQ(0, wcscmp(utest_fixture->s.meta.path, path));
    ASSERT_TRUE(utest_fixture->s.meta.canon[0] != 0);
}

UTEST_F(SessionFixture, InstallRecoveryRoundTrip)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"rec.txt", path));
    ASSERT_TRUE(write_all(path, "xy"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "xy", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);

    RecoveryInfo info;
    memset(&info, 0, sizeof(info));
    ASSERT_TRUE(win_path_canonical(path, info.path));
    info.save_encoding = BRD_ENC_CP866;
    info.save_bom = true;
    info.eol_policy = BRD_EOL_LF;
    info.disk = win_file_stat(path);
    info.time_ft = 0x123456789abcdefull;

    win_session_install_recovery(&utest_fixture->s, file, doc, &info);
    ASSERT_TRUE(win_session_dirty(&utest_fixture->s));
    ASSERT_TRUE(utest_fixture->s.meta.saved_once);
    ASSERT_TRUE(utest_fixture->s.meta.recovered);
    ASSERT_TRUE(utest_fixture->s.meta.recovered_time_ft == info.time_ft);
    ASSERT_EQ(0, doc->hist.pos);
    ASSERT_EQ(0, wcscmp(utest_fixture->s.meta.path, info.path));
    ASSERT_EQ(0, wcscmp(utest_fixture->s.meta.canon, info.path));
    ASSERT_EQ(BRD_ENC_CP866, utest_fixture->s.meta.encoding);
    ASSERT_EQ(BRD_ENC_CP866, utest_fixture->s.meta.mru_encoding);
    ASSERT_TRUE(utest_fixture->s.meta.bom);
    ASSERT_EQ(BRD_EOL_LF, utest_fixture->s.meta.eol_policy);
    ASSERT_EQ(BRD_EOL_LF, doc->paste_eol);

    RecoveryInfo out;
    memset(&out, 0, sizeof(out));
    win_session_fill_recovery_info(&utest_fixture->s, &out);
    ASSERT_EQ(0, wcscmp(out.path, info.path));
    ASSERT_EQ(BRD_ENC_CP866, out.save_encoding);
    ASSERT_TRUE(out.save_bom);
    ASSERT_EQ(BRD_EOL_LF, out.eol_policy);
    ASSERT_TRUE(win_file_stat_equal(&out.disk, &info.disk));
}

UTEST_F(SessionFixture, SaveClearsRecoveredFlag)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"recsave.txt", path));
    ASSERT_TRUE(write_all(path, "xy"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "xy", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);

    RecoveryInfo info;
    memset(&info, 0, sizeof(info));
    ASSERT_TRUE(win_path_canonical(path, info.path));
    info.save_encoding = BRD_ENC_UTF8;
    info.eol_policy = BRD_EOL_CRLF;
    info.disk = win_file_stat(path);
    info.time_ft = 7;
    win_session_install_recovery(&utest_fixture->s, file, doc, &info);
    ASSERT_TRUE(utest_fixture->s.meta.recovered);

    win_session_save_committed(&utest_fixture->s, path, BRD_ENC_UTF8, false,
                               BRD_EOL_CRLF);
    ASSERT_FALSE(utest_fixture->s.meta.recovered);
    ASSERT_TRUE(utest_fixture->s.meta.recovered_time_ft == 0);
    ASSERT_FALSE(win_session_dirty(&utest_fixture->s));
}

UTEST_F(SessionFixture, RecoveryRejectsRelativePath)
{
    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "x", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);

    RecoveryInfo info;
    memset(&info, 0, sizeof(info));
    wcscpy(info.path, L"rel.txt");
    info.save_encoding = BRD_ENC_UTF8;
    win_session_install_recovery(&utest_fixture->s, file, doc, &info);

    ASSERT_EQ(0, wcscmp(utest_fixture->s.meta.path, L""));
    ASSERT_EQ(0, wcscmp(utest_fixture->s.meta.canon, L""));
}

UTEST_F(SessionFixture, NoNameRecoveryRoundTrip)
{
    BrdDoc *doc = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);

    RecoveryInfo info;
    memset(&info, 0, sizeof(info));
    info.save_encoding = BRD_ENC_UTF8;
    info.eol_policy = BRD_EOL_CRLF;

    win_session_install_recovery(&utest_fixture->s, NULL, doc, &info);
    ASSERT_TRUE(win_session_dirty(&utest_fixture->s));
    ASSERT_TRUE(utest_fixture->s.file == NULL);
    ASSERT_EQ(0, wcscmp(utest_fixture->s.meta.path, L""));

    RecoveryInfo out;
    memset(&out, 'x', sizeof(out));
    win_session_fill_recovery_info(&utest_fixture->s, &out);
    ASSERT_EQ(0, wcscmp(out.path, L""));
    ASSERT_EQ(BRD_ENC_UTF8, out.save_encoding);
    ASSERT_FALSE(out.save_bom);
}

UTEST_F(SessionFixture, InstallReplacesAndDestroyFrees)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"old.txt", path));
    ASSERT_TRUE(write_all(path, "old"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "old", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);

    BrdDoc *nd = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(nd != NULL);
    win_session_install_new(&utest_fixture->s, nd);
    ASSERT_TRUE(utest_fixture->s.doc == nd);
    ASSERT_TRUE(utest_fixture->s.file == NULL);
    ASSERT_EQ(0, wcscmp(utest_fixture->s.meta.path, L""));

    win_session_destroy(&utest_fixture->s);
    ASSERT_TRUE(utest_fixture->s.doc == NULL);
    ASSERT_TRUE(utest_fixture->s.file == NULL);

    size_t live = 0, bytes = 0;
    flo_live_state(utest_fixture->pool, &live, &bytes);
    ASSERT_EQ(0, live);
    ASSERT_EQ(0, bytes);

    win_session_init(&utest_fixture->s);
    ASSERT_EQ(BRD_ENC_AUTO, win_session_mru_encoding(&utest_fixture->s));
}

/* A replacement document lives in its own pool; the install closes the
 * outgoing pair, so the old pool can be destroyed afterwards. This is the
 * ordering app_load relies on instead of loading both docs into one pool. */
UTEST_F(SessionFixture, InstallFromSeparatePoolFreesOld)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"swap.txt", path));
    ASSERT_TRUE(write_all(path, "old"));

    BrdFile *f1 = NULL;
    BrdDoc *d1 = make_doc(utest_fixture->pool, "old", &f1);
    ASSERT_TRUE(d1 != NULL && f1 != NULL);
    win_session_install_file(&utest_fixture->s, f1, d1, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);

    FloPool *p2 = flo_pool_create(4, test_vmem_ops());
    ASSERT_TRUE(p2 != NULL);
    BrdFile *f2 = NULL;
    BrdDoc *d2 = make_doc(p2, "new", &f2);
    ASSERT_TRUE(d2 != NULL && f2 != NULL);
    win_session_install_file(&utest_fixture->s, f2, d2, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);

    size_t live = 1, bytes = 1;
    flo_live_state(utest_fixture->pool, &live, &bytes);
    ASSERT_EQ(0u, live);
    ASSERT_EQ(0u, bytes);
    flo_live_state(p2, &live, &bytes);
    ASSERT_TRUE(live > 0);

    win_session_destroy(&utest_fixture->s);
    flo_live_state(p2, &live, &bytes);
    ASSERT_EQ(0u, live);
    ASSERT_EQ(0u, bytes);
    flo_pool_destroy(p2);
}

/* The disk baseline must describe the bytes that were actually read, not
 * a fresh stat taken after a concurrent writer replaced the file. */
UTEST_F(SessionFixture, InstallKeepsReadStatBaseline)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"baseline.txt", path));
    ASSERT_TRUE(write_all(path, "old"));

    uint8_t *buf = NULL;
    size_t len = 0;
    WinFileStat load = { false, 0, { 0, 0 } };
    ASSERT_TRUE(win_file_read_bytes(path, &buf, &len, &load, NULL));
    ASSERT_TRUE(load.exists);
    ASSERT_EQ(3u, load.size);

    ASSERT_TRUE(write_all(path, "newer"));
    BrdFile *file = brd_file_from_mem_enc(buf, len, BRD_ENC_UTF8);
    ASSERT_TRUE(file != NULL);
    BrdDoc *doc = brd_doc_from_file(file, utest_fixture->pool);
    ASSERT_TRUE(doc != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, &load);

    WinFileStat now = win_file_stat(path);
    ASSERT_TRUE(win_session_disk_matches(&utest_fixture->s, &load));
    ASSERT_FALSE(win_session_disk_matches(&utest_fixture->s, &now));
    ASSERT_EQ(3u, utest_fixture->s.meta.disk.size);
}

UTEST_F(SessionFixture, ActivateActionMatrix)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"act.txt", path));
    ASSERT_TRUE(write_all(path, "abc"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "abc", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);

    WinFileStat cur = win_file_stat(path);
    ASSERT_EQ(WIN_ACT_NONE, win_session_activate_action(
        &utest_fixture->s, &cur, WIN_RELOAD_ASK, false));

    ASSERT_TRUE(append_all(path, "d"));
    cur = win_file_stat(path);
    ASSERT_EQ(WIN_ACT_ASK_CLEAN, win_session_activate_action(
        &utest_fixture->s, &cur, WIN_RELOAD_ASK, false));
    ASSERT_EQ(WIN_ACT_TOAST, win_session_activate_action(
        &utest_fixture->s, &cur, WIN_RELOAD_TOAST, false));
    ASSERT_EQ(WIN_ACT_AUTO_RELOAD, win_session_activate_action(
        &utest_fixture->s, &cur, WIN_RELOAD_AUTO, false));

    edit_one(doc);
    ASSERT_TRUE(win_session_note_doc_changed(&utest_fixture->s));
    ASSERT_TRUE(win_session_dirty(&utest_fixture->s));
    ASSERT_EQ(WIN_ACT_ASK_DIRTY, win_session_activate_action(
        &utest_fixture->s, &cur, WIN_RELOAD_ASK, false));
    ASSERT_EQ(WIN_ACT_ASK_DIRTY, win_session_activate_action(
        &utest_fixture->s, &cur, WIN_RELOAD_AUTO, false));
    ASSERT_EQ(WIN_ACT_TOAST, win_session_activate_action(
        &utest_fixture->s, &cur, WIN_RELOAD_TOAST, false));

    ASSERT_FALSE(win_session_disk_pending(&utest_fixture->s));
    win_session_note_disk_notice(&utest_fixture->s, &cur);
    ASSERT_TRUE(win_session_disk_pending(&utest_fixture->s));
    ASSERT_EQ(WIN_ACT_NONE, win_session_activate_action(
        &utest_fixture->s, &cur, WIN_RELOAD_ASK, false));

    ASSERT_TRUE(append_all(path, "e"));
    WinFileStat cur2 = win_file_stat(path);
    ASSERT_EQ(WIN_ACT_ASK_DIRTY, win_session_activate_action(
        &utest_fixture->s, &cur2, WIN_RELOAD_ASK, false));
    win_session_note_disk_notice(&utest_fixture->s, &cur2);

    WinFileStat base = utest_fixture->s.meta.disk;
    ASSERT_EQ(WIN_ACT_NONE, win_session_activate_action(
        &utest_fixture->s, &base, WIN_RELOAD_ASK, false));
    ASSERT_FALSE(win_session_disk_pending(&utest_fixture->s));

    ASSERT_EQ(WIN_ACT_NONE, win_session_activate_action(
        &utest_fixture->s, &cur2, WIN_RELOAD_ASK, true));

    WinSession empty;
    win_session_init(&empty);
    ASSERT_EQ(WIN_ACT_NONE, win_session_activate_action(
        &empty, &cur, WIN_RELOAD_ASK, false));
    win_session_destroy(&empty);
}

UTEST_F(SessionFixture, DiskPendingLifecycle)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"pending.txt", path));
    ASSERT_TRUE(write_all(path, "abc"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "abc", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);

    ASSERT_FALSE(win_session_disk_pending(&utest_fixture->s));
    ASSERT_TRUE(append_all(path, "d"));
    WinFileStat changed = win_file_stat(path);
    win_session_note_disk_notice(&utest_fixture->s, &changed);
    ASSERT_TRUE(win_session_disk_pending(&utest_fixture->s));
    ASSERT_FALSE(win_session_dirty(&utest_fixture->s));
    ASSERT_TRUE(win_session_save_enabled(&utest_fixture->s));

    win_session_save_committed(&utest_fixture->s, path, BRD_ENC_UTF8,
                               false, BRD_EOL_NONE);
    ASSERT_FALSE(win_session_disk_pending(&utest_fixture->s));
    ASSERT_FALSE(win_session_save_enabled(&utest_fixture->s));

    ASSERT_TRUE(append_all(path, "e"));
    changed = win_file_stat(path);
    win_session_note_disk_notice(&utest_fixture->s, &changed);
    ASSERT_TRUE(win_session_disk_pending(&utest_fixture->s));

    BrdDoc *nd = brd_doc_new(utest_fixture->pool);
    ASSERT_TRUE(nd != NULL);
    win_session_install_new(&utest_fixture->s, nd);
    ASSERT_FALSE(win_session_disk_pending(&utest_fixture->s));
}

UTEST_F(SessionFixture, SaveConflictClassifies)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"conflict.txt", path));
    ASSERT_TRUE(write_all(path, "abc"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "abc", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);

    WinFileStat base = utest_fixture->s.meta.disk;
    ASSERT_EQ(WIN_SAVE_OK, win_session_save_conflict(
        &utest_fixture->s, &base));

    ASSERT_TRUE(append_all(path, "d"));
    WinFileStat changed = win_file_stat(path);
    ASSERT_EQ(WIN_SAVE_CHANGED, win_session_save_conflict(
        &utest_fixture->s, &changed));

    ASSERT_TRUE(DeleteFileW(path));
    WinFileStat gone = win_file_stat(path);
    ASSERT_FALSE(gone.exists);
    ASSERT_EQ(WIN_SAVE_REMOVED, win_session_save_conflict(
        &utest_fixture->s, &gone));
}

UTEST_F(SessionFixture, SaveConflictSeesReplacedFile)
{
    WCHAR path[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"disk.txt", path));
    ASSERT_TRUE(write_all(path, "12345678"));

    BrdFile *file = NULL;
    BrdDoc *doc = make_doc(utest_fixture->pool, "12345678", &file);
    ASSERT_TRUE(doc != NULL && file != NULL);
    win_session_install_file(&utest_fixture->s, file, doc, path,
                             BRD_ENC_UTF8, false, BRD_ENC_AUTO, NULL, NULL);
    ASSERT_FALSE(win_session_dirty(&utest_fixture->s));

    const WinFileStat base = utest_fixture->s.meta.disk;
    ASSERT_TRUE(base.identity && base.strict_ok);

    /* an atomic save by another editor: same size, same mtime, new file */
    WCHAR tmp[MAX_PATH];
    ASSERT_TRUE(path_in(utest_fixture->dir, L"swap.tmp", tmp));
    ASSERT_TRUE(write_all(tmp, "87654321"));
    HANDLE h = CreateFileW(tmp, FILE_WRITE_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE
                           | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    ASSERT_TRUE(h != INVALID_HANDLE_VALUE);
    ASSERT_TRUE(SetFileTime(h, NULL, NULL, &base.mtime) != FALSE);
    CloseHandle(h);
    ASSERT_TRUE(MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING) != FALSE);

    WinFileStat cur = win_file_stat(path);
    ASSERT_EQ(base.size, cur.size);
    ASSERT_TRUE(base.mtime.dwLowDateTime == cur.mtime.dwLowDateTime
                && base.mtime.dwHighDateTime == cur.mtime.dwHighDateTime);
    ASSERT_TRUE(win_session_save_conflict(&utest_fixture->s, &cur)
                == WIN_SAVE_CHANGED);
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
#ifdef _DEBUG
    quiet_crt();
#endif
    win_log_init();
    setvbuf(stdout, NULL, _IONBF, 0);
    int rc = utest_main(argc, argv);
    win_log_shutdown();
    return rc;
}
