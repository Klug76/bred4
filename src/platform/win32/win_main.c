#include "win_main_internal.h"
#include "win_main_split.h"
#include "win_cli.h"
#include "win_panes.h"
#include "win_drop.h"
#include "win_dlg_settings.h"
#include "win_dlg_goto.h"
#include "win_prefs.h"
#include "win_find_store.h"
#include "win_lex_notice.h"
#include "win_chrome.h"
#include "win_dark.h"
#include "win_elevate.h"
#include "win_update.h"
#include "platform/win32/d2d_com/win_d2d_wrap.h"
#include "res_ids.h"

/* Application-wide state; declared in win_main_internal.h. */
HWND       g_toolbar, g_status, g_main;
HWND       g_marker;
HWND       g_panes[2];
HWND       g_active_pane;
bool       g_split_on;
UINT       g_dpi = 96;
HINSTANCE  g_inst;
FloPool   *g_pool;
WinSession g_session;
HACCEL     g_accel;
int        g_dlg_depth;
WinUiState g_ui;
static unsigned g_theme_stamp;   /* system-color fingerprint of g_ui.theme */

void win_modal_enter(void)
{
    g_dlg_depth++;
}

void win_modal_leave(void)
{
    if (g_dlg_depth > 0) g_dlg_depth--;
}

BrdMru     g_mru;
bool       g_mru_loaded;
HMENU      g_recent_menu;
HMENU      g_file_menu;
HMENU      g_search_menu;
HMENU      g_view_menu;
HMENU      g_edit_menu;
size_t     g_mru_cmd_entry[BRD_MRU_CAP];
size_t     g_mru_cmd_count;
/* Recovery state: the tracked file is the one this window rewrites at
 * session end; the pending view/placement belong to a just-restored
 * document and are applied once the final geometry exists. */
WCHAR      g_recovery_file[MAX_PATH];
BrdViewPersist g_pending_view;
bool       g_has_pending_view;
WINDOWPLACEMENT g_pending_placement;
bool       g_has_pending_placement;

/* A document load builds its BrdDoc in a private pool, so the outgoing
 * document keeps its storage until the new one is known to be valid. */
FloPool *win_pool_create(void)
{
    FloPool *p = flo_pool_create(512, win_vmem_ops());
    if (!p) win_log(WIN_LOG_ERROR, "pool: create failed");
    return p;
}

/* Call only after win_session_install_* closed the old document: a live
 * block in the old pool would make flo_pool_destroy report a leak. */
void win_pool_replace(FloPool *new_pool)
{
    FloPool *old = g_pool;
    g_pool = new_pool;
    if (old && old != new_pool) flo_pool_destroy(old);
}

/* Per-type/global settings apply only when the file has no manual choice;
 * the install pass already attached the automatic language. */
static void highlight_policy_apply(void)
{
    BrdDoc *doc = g_session.doc;
    if (!doc || g_session.meta.lang[0]) return;

    char utf8[MAX_PATH * 3] = "";
    if (g_session.meta.path[0])
        WideCharToMultiByte(CP_UTF8, 0, g_session.meta.path, -1, utf8,
                            (int)sizeof(utf8), NULL, NULL);
    int lang = 0;
    int policy = win_prefs_highlight_for_path_ex(
        win_prefs_get(), utf8[0] ? utf8 : "untitled.txt",
        brd_lang_name(g_session.auto_lang), &lang);
    /* brd_lex_attach resets the tier-A store and watermark; re-attaching the
     * language the install pass already picked would discard the prime. */
    if (policy == 1) {
        if (brd_lex_lang(doc) != (BrdLang)lang)
            brd_lex_attach(doc, (BrdLang)lang);
    } else if (policy == 2) {
        if (brd_lex_lang(doc) != BRD_LANG_NONE)
            brd_lex_attach(doc, BRD_LANG_NONE);
    }
}

/* Per-type diagnostics policy for the current document. The scan follows
 * the file's detected language; the preferences only switch it off. */
static bool diag_policy_apply(void)
{
    if (!g_session.doc) return false;
    char utf8[MAX_PATH * 3] = "";
    if (g_session.meta.path[0])
        WideCharToMultiByte(CP_UTF8, 0, g_session.meta.path, -1, utf8,
                            (int)sizeof(utf8), NULL, NULL);
    const char *path = utf8[0] ? utf8 : "untitled.txt";
    BrdLang syntax_lang = g_session.meta.lang[0]
        ? brd_lang_from_name(g_session.meta.lang)
        : g_session.auto_lang;
    const char *syntax = brd_lang_name(syntax_lang);
    const WinSettings *prefs = win_prefs_get();
    bool enabled = win_prefs_diag_for_path_ex(prefs, path, syntax);
    bool tips = enabled
        && win_prefs_diag_tip_for_path_ex(prefs, path, syntax);
    for (int i = 0; i < 2; i++)
        if (g_panes[i]) win_edit_set_diag_tooltips(g_panes[i], tips);
    return win_session_configure_diagnostics(&g_session, enabled,
                                             BRD_DIAG_MAX_SPANS_DEFAULT);
}

/* Per-type indentation for the current document; a manual language
 * overrides the detected one, like the diagnostics policy. */
static void indent_policy_apply(void)
{
    if (!g_session.doc) return;
    char utf8[MAX_PATH * 3] = "";
    if (g_session.meta.path[0])
        WideCharToMultiByte(CP_UTF8, 0, g_session.meta.path, -1, utf8,
                            (int)sizeof(utf8), NULL, NULL);
    const char *path = utf8[0] ? utf8 : "untitled.txt";
    BrdLang syntax_lang = g_session.meta.lang[0]
        ? brd_lang_from_name(g_session.meta.lang)
        : g_session.auto_lang;
    BrdIndentPrefs indent;
    win_prefs_indent_for_path_ex(win_prefs_get(), path,
                                 brd_lang_name(syntax_lang), &indent);
    for (int i = 0; i < 2; i++) {
        if (!g_panes[i]) continue;
        win_edit_set_tab_size(g_panes[i], indent.tab_size);
        win_edit_set_indent_mode(g_panes[i], indent.mode);
        win_edit_set_vspace(g_panes[i], indent.vspace);
    }
}

/* A pane must never hold a document the session no longer owns: detach both
 * before win_session_install_* frees the outgoing pair, then attach the new
 * document once. */
void panes_detach_doc(void)
{
    for (int i = 0; i < 2; i++)
        if (g_panes[i]) win_edit_set_doc(g_panes[i], NULL);
}

void panes_set_doc(BrdDoc *doc)
{
    /* The policy may override the install-pass language; settle it before
     * the prime so the first paint sees the final tier-A scan. */
    highlight_policy_apply();
    diag_policy_apply();
    for (int i = 0; i < 2; i++)
        if (g_panes[i]) win_edit_set_doc(g_panes[i], doc);
    indent_policy_apply();
    win_ui_apply_all(&g_ui, g_panes, g_split_on);
}

void win_main_apply_language_policy(void)
{
    highlight_policy_apply();
    diag_policy_apply();
    indent_policy_apply();
    syntax_menu_update_state();
    for (int i = 0; i < 2; i++) {
        if (!g_panes[i]) continue;
        win_edit_lex_refresh(g_panes[i]);
        /* The language switch re-ran diag_sync: the pass may be replaced
           or detached even when the per-type policy stayed the same. */
        win_edit_diag_refresh(g_panes[i]);
    }
    win_statusbar_set_doc(g_status, &g_session);
}

static void panes_set_dpi(UINT dpi)
{
    for (int i = 0; i < 2; i++)
        if (g_panes[i]) win_edit_set_dpi(g_panes[i], dpi);
}

static int pane_index(HWND pane)
{
    for (int i = 0; i < 2; i++)
        if (g_panes[i] == pane) return i;
    return -1;
}

double qpc_ms(LARGE_INTEGER from, LARGE_INTEGER to)
{
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    return (double)(to.QuadPart - from.QuadPart) * 1000.0
         / (double)freq.QuadPart;
}

/* -1 = auto-detect (the ext hint feeds the detector); otherwise an
 * explicit BrdEncoding for a no-BOM file (Reload As). */
/* Explicit button labels instead of Yes/No; Esc, close and a failed
 * dialog all return cancel_id (a safe no-op for every caller). */
int dlg_buttons(PCWSTR icon, const WCHAR *instruction,
                       const WCHAR *content,
                       const TASKDIALOG_BUTTON *btns, UINT n,
                       int default_id, int cancel_id)
{
    TASKDIALOGCONFIG cfg = { 0 };
    cfg.cbSize = sizeof cfg;
    cfg.hwndParent = g_main;
    cfg.hInstance = g_inst;
    cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION
                | TDF_POSITION_RELATIVE_TO_WINDOW;
    cfg.pszWindowTitle = L"Bred4";
    cfg.pszMainIcon = icon;
    cfg.pszMainInstruction = instruction;
    cfg.pszContent = content;
    cfg.pButtons = btns;
    cfg.cButtons = n;
    cfg.nDefaultButton = default_id;

    int rc = cancel_id;
    win_modal_enter();
    HRESULT hr = win_dark_task_dialog(&cfg, &rc, NULL, NULL);
    win_modal_leave();
    if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR, "task dialog failed: 0x%08X", (unsigned)hr);
        return cancel_id;
    }
    return rc;
}

const WCHAR *file_name_only(const WCHAR *path)
{
    const WCHAR *slash = wcsrchr(path, L'\\');
    const WCHAR *slash2 = wcsrchr(path, L'/');
    if (!slash) slash = slash2;
    else if (slash2 && slash2 > slash) slash = slash2;
    return slash ? slash + 1 : path;
}

static void dir_name_only(const WCHAR *path, WCHAR out[MAX_PATH])
{
    out[0] = 0;
    if (!path || !path[0]) return;
    wcsncpy(out, path, MAX_PATH - 1);
    out[MAX_PATH - 1] = 0;
    WCHAR *slash = wcsrchr(out, L'\\');
    WCHAR *slash2 = wcsrchr(out, L'/');
    if (!slash) slash = slash2;
    else if (slash2 && slash2 > slash) slash = slash2;
    if (slash) *slash = 0;
    size_t n = wcslen(out);
    if (n == 2 && out[1] == L':') {
        out[2] = L'\\';
        out[3] = 0;
    }
}

static void update_title(void)
{
    if (!g_main) return;
    WCHAR buf[MAX_PATH + 64];
    WCHAR path[MAX_PATH] = L"NoName";
    if (g_session.meta.path[0]) {
        WCHAR full[MAX_PATH];
        const WCHAR *src = win_path_lexical(g_session.meta.path, full)
                           && full[0] ? full : g_session.meta.path;
        win_path_brief(src, TITLE_PATH_CHARS, path);
    }
    swprintf(buf, MAX_PATH + 64, L"%ls%ls%ls - Bred4 " APP_VERSION,
             win_session_dirty(&g_session) ? L"*" : L"", path,
             g_session.meta.recovered ? L" (recovered)" : L"");
    SetWindowTextW(g_main, buf);
}

static void copy_full_path(void)
{
    if (!g_session.meta.path[0]) return;
    WCHAR full[MAX_PATH];
    const WCHAR *path = win_path_lexical(g_session.meta.path, full)
                        && full[0] ? full : g_session.meta.path;
    if (win_edit_clipboard_set_text(g_main, path))
        win_log(WIN_LOG_INFO, "clipboard: full path copied: %ls", path);
    else
        win_toast_show(L"Could not copy the path.");
}

static BrdColor theme_color(BrdThemeColor c)
{
    BrdColor out = { c.r, c.g, c.b, c.a };
    return out;
}

static void print_changed_persist(void *ud, const BrdPrintStyle *style,
                                  const WinPrintMargins *margins)
{
    (void)ud;
    if (!style) return;
    WinSettings v = *win_prefs_get();
    v.print_syntax_colors = style->syntax_colors;
    v.print_page_numbers = style->page_numbers;
    if (margins) {
        v.print_margin_x_mm = margins->x_mm;
        v.print_margin_y_mm = margins->y_mm;
    }
    win_prefs_set(&v);
}

/* The light palette both print paths use (paper is white: the dark
 * theme's ink is invisible on it — p1.pdf lesson). cli (may be NULL)
 * carries the CLI print overrides; syntax/nums are tri-state. */
static void print_build_colors(BrdPrintColors *pc, BrdPrintStyle *st,
                               const WinCliOptions *cli)
{
    BrdTheme theme;
    win_theme_init(&theme, WIN_THEME_LIGHT);
    static BrdColor sync_palette[BRD_THEME_SYNTAX_MAX];
    for (int i = 0; i < BRD_LEX_SYNTAX_COUNT; i++)
        sync_palette[i] = theme_color(theme.syntax[i]);
    pc->ink    = theme_color(theme.text);
    pc->dim    = theme_color(theme.dim);
    pc->footer = theme_color(theme.dim);
    pc->syntax = sync_palette;
    pc->syntax_count = BRD_LEX_SYNTAX_COUNT;
    const WinSettings *prefs = win_prefs_get();
    st->syntax_colors = cli && cli->syntax_colors >= 0
                            ? cli->syntax_colors != 0
                            : prefs->print_syntax_colors;
    st->page_numbers = cli && cli->nums >= 0 ? cli->nums != 0
                                            : prefs->print_page_numbers;
}

/* Everything both print entry points need: the light palette, the
 * style, the font size in DIP and the margins (CLI overrides prefs). */
static void print_build_params(WinPrintParams *params,
                               const WinCliOptions *cli)
{
    print_build_colors(&params->colors, &params->style, cli);
    const WinSettings *prefs = win_prefs_get();
    params->margins.x_mm = cli && cli->margin_x_mm >= 0
                               ? cli->margin_x_mm
                               : prefs->print_margin_x_mm;
    params->margins.y_mm = cli && cli->margin_y_mm >= 0
                               ? cli->margin_y_mm
                               : prefs->print_margin_y_mm;
    params->font_px = (float)g_ui.font_pt * 96.0f / 72.0f;
}

/* The session installs/destroys documents on the UI thread; an active
 * print session must let go of the outgoing BrdDoc before it is closed. */
static void print_on_doc_replace(void *ud)
{
    (void)ud;
    win_print_session_abort();
}

/* Editor-menu print: the system flyout, prefs style, toggles persist. */
static void print_flow(void)
{
    if (!win_session_has_text(&g_session)) return;

    WinPrintParams params;
    print_build_params(&params, NULL);
    if (!win_print_show(g_main, g_session.doc, g_session.meta.path, &params,
                        print_changed_persist, NULL))
        win_log(WIN_LOG_WARN, "print: the print UI did not start");
}

static void cli_log_issue(const WinCliIssue *issue)
{
    switch (issue->kind) {
    case WIN_CLI_ISSUE_UNKNOWN_FLAG:
        win_log(WIN_LOG_WARN, "cli: unknown flag %ls", issue->arg);
        break;
    case WIN_CLI_ISSUE_EXTRA_ARG:
        win_log(WIN_LOG_WARN, "cli: unexpected argument %ls", issue->arg);
        break;
    case WIN_CLI_ISSUE_MISSING_VALUE:
        win_log(WIN_LOG_WARN, "cli: %ls without a value", issue->arg);
        break;
    case WIN_CLI_ISSUE_BAD_PAGES:
        win_log(WIN_LOG_WARN, "cli: bad --pages value %ls", issue->arg);
        break;
    case WIN_CLI_ISSUE_BAD_MARGIN:
        win_log(WIN_LOG_WARN, "cli: bad margin value %ls", issue->arg);
        break;
    case WIN_CLI_ISSUE_BAD_ENCODING:
        win_log(WIN_LOG_WARN, "cli: bad --encoding value %ls", issue->arg);
        break;
    case WIN_CLI_ISSUE_VALUE_TOO_LONG:
        win_log(WIN_LOG_WARN, "cli: argument too long");
        break;
    case WIN_CLI_ISSUE_PRINT_WITHOUT_PRINTER:
        win_log(WIN_LOG_WARN, "cli: --print without --printer");
        break;
    case WIN_CLI_ISSUE_OUT_WITHOUT_PRINTER:
        win_log(WIN_LOG_WARN, "cli: --out without --printer");
        break;
    case WIN_CLI_ISSUE_PAGES_WITHOUT_PRINTER:
        win_log(WIN_LOG_WARN, "cli: --pages without --printer");
        break;
    case WIN_CLI_ISSUE_OPTION_WITHOUT_PRINT:
        win_log(WIN_LOG_WARN, "cli: %ls without --print", issue->arg);
        break;
    case WIN_CLI_ISSUE_ELEVATED_MIXED:
        win_log(WIN_LOG_ERROR, "cli: invalid elevated save arguments");
        break;
    case WIN_CLI_ISSUE_BAD_ELEVATED:
        win_log(WIN_LOG_ERROR, "cli: elevated save expects a named pipe path");
        break;
    }
}

static bool cli_parse_raw(WinCliParse *out)
{
    memset(out, 0, sizeof *out);
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        out->fatal = true;
        return false;
    }
    win_cli_parse(argc, argv, out);
    LocalFree(argv);
    return true;
}

static void cli_parse_command_line(WinCliParse *out)
{
    memset(out, 0, sizeof *out);
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        out->fatal = true;
        win_log(WIN_LOG_ERROR, "cli: command line parse failed (err %lu)",
                GetLastError());
        return;
    }
    win_cli_parse(argc, argv, out);
    for (int i = 0; i < out->issue_count; i++)
        cli_log_issue(&out->issues[i]);
    if (out->fatal)
        win_log(WIN_LOG_ERROR, "cli: invalid print command, exit 1");
    LocalFree(argv);
}

/* Headless direct print: no window, no message loop, no recovery/MRU. */
static int cli_print_direct(const WinCliOptions *cli)
{
    win_log(WIN_LOG_INFO,
            "cli: headless print, path %ls, printer %ls, encoding %d",
            cli->print_path, cli->printer, cli->encoding);
    win_ui_init(&g_ui, win_prefs_get(), false, false);
    if (!doc_load_enc(cli->print_path, cli->encoding)) {
        win_log(WIN_LOG_ERROR, "cli: print load failed");
        return 1;
    }
    if (!win_session_has_text(&g_session)) {
        win_log(WIN_LOG_ERROR, "cli: nothing to print");
        return 1;
    }

    WinPrintParams params;
    print_build_params(&params, cli);
    const BrdPrintPageRange range = { cli->pages_first, cli->pages_last };
    const bool ok = win_print_direct(
        g_session.doc, g_session.meta.path, &params, cli->printer,
        cli->out[0] ? cli->out : NULL,
        cli->has_pages ? &range : NULL);
    win_log(WIN_LOG_INFO, "cli: headless exit %d", ok ? 0 : 1);
    return ok ? 0 : 1;
}

/* Hidden child carrying the canonical document path: another instance
 * finds it with FindWindowExW + GetWindowTextW (documented cross-process
 * caption read, no SendMessage and no UIPI dependency). */
static void update_doc_marker(void)
{
    if (!g_marker) return;
    if (!SetWindowTextW(g_marker, g_session.meta.canon))
        win_log(WIN_LOG_WARN, "marker: title update failed (err %lu)",
                GetLastError());
}

static WinLexNotice g_lex_notice;

/* One toast per document when tier A/B is disabled by the size cap or the
 * scanner hits an internal limit. The reason lives in the document, so a
 * re-attach after shrinking clears it. */
static void lex_off_notify(void)
{
    WinLexNoticeKind kind = win_lex_notice_check(&g_lex_notice,
                                                 g_session.doc);
    if (kind == WIN_LEX_NOTICE_NONE) return;
    if (kind == WIN_LEX_NOTICE_TOO_LARGE)
        win_log(WIN_LOG_INFO, "lex: off, document above %u bytes",
                BRD_LEX_DOC_MAX);
    else
        win_log(WIN_LOG_WARN, "lex: scan hit its limit, tier B fallback");
    win_toast_show(win_lex_notice_text(kind));
}

void doc_ui_refresh(void)
{
    update_title();
    win_statusbar_set_doc(g_status, &g_session);
    update_doc_marker();
    win_toolbar_update_state();
    lex_off_notify();
    syntax_menu_update_state();
}

static bool main_bring_to_front(HWND h)
{
    if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
    return SetForegroundWindow(h) != 0;
}

/* CLI startup: a second launch of a file that is already open brings the
 * existing window up instead of creating another one. Marker titles are
 * canonical, so comparing them against the lexical CLI path first avoids
 * opening any file at all; the canonical pass is the 8.3/symlink fallback. */
static bool activate_matching(const WCHAR *target)
{
    for (HWND h = FindWindowExW(NULL, NULL, MAIN_WND_CLASS, NULL); h;
         h = FindWindowExW(NULL, h, MAIN_WND_CLASS, NULL)) {
        if (h == g_main) continue;
        HWND marker = FindWindowExW(h, NULL, DOC_MARKER_CLASS, NULL);
        if (!marker) continue;
        WCHAR title[MAX_PATH];
        int n = GetWindowTextW(marker, title, MAX_PATH);
        if (n <= 0) continue;
        if (CompareStringOrdinal(title, -1, target, -1, TRUE) != CSTR_EQUAL)
            continue;

        if (!main_bring_to_front(h)) {
            FLASHWINFO fi;
            memset(&fi, 0, sizeof(fi));
            fi.cbSize  = (UINT)sizeof(fi);
            fi.hwnd    = h;
            fi.dwFlags = FLASHW_ALL | FLASHW_TIMERNOFG;
            FlashWindowEx(&fi);
        }
        win_log(WIN_LOG_INFO, "activate: existing window for %ls", target);
        return true;
    }
    return false;
}

static bool activate_existing(const WCHAR *path)
{
    WCHAR lex[MAX_PATH];
    if (!win_path_lexical(path, lex) || !lex[0]) return false;
    if (activate_matching(lex)) return true;

    WCHAR canon[MAX_PATH];
    if (!win_path_canonical(path, canon) || !canon[0]) return false;
    if (CompareStringOrdinal(canon, -1, lex, -1, TRUE) == CSTR_EQUAL)
        return false;
    return activate_matching(canon);
}

/* The fan-out parent is a bred4 process: find its main window so a child
 * can insert itself directly below it instead of covering it. */
static HWND find_main_window_for_pid(DWORD pid)
{
    if (!pid) return NULL;
    for (HWND h = FindWindowExW(NULL, NULL, MAIN_WND_CLASS, NULL); h;
         h = FindWindowExW(NULL, h, MAIN_WND_CLASS, NULL)) {
        if (h == g_main) continue;
        DWORD wpid = 0;
        GetWindowThreadProcessId(h, &wpid);
        if (wpid == pid) return h;
    }
    return NULL;
}

static bool doc_load_enc_err(const WCHAR *path, int enc, const char *lang,
                             DWORD *out_err)
{
    if (out_err) *out_err = 0;

    char lang_copy[16] = "";
    if (lang) {
        strncpy(lang_copy, lang, sizeof(lang_copy) - 1);
        lang_copy[sizeof(lang_copy) - 1] = 0;
    }

    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);

    bool enc_auto = enc == BRD_ENC_AUTO;

    uint8_t *buf = NULL;
    size_t len = 0;
    WinFileStat load_stat = { false, 0, { 0, 0 } };
    DWORD read_err = 0;
    if (!win_file_read_bytes(path, &buf, &len, &load_stat,
                             out_err ? out_err : &read_err)) {
        DWORD err = out_err ? *out_err : read_err;
        const char *tag = win_file_error_tag(err);
        win_log(WIN_LOG_ERROR, "open failed: %ls (err %lu/%s)", path,
                (unsigned long)err, tag ? tag : "other");
        WCHAR msg[WIN_TOAST_TEXT_MAX];
        win_file_error_message(L"Cannot open file", path, err, msg,
                               sizeof msg / sizeof msg[0]);
        win_toast_show(msg);
        return false;
    }
    win_file_cleanup_temps(path);

    /* The new document gets its own pool: the old document must stay
     * intact if the file turns out to be unloadable. The old pool is
     * destroyed only after win_session_install_file closed it. */
    FloPool *load_pool = win_pool_create();
    if (!load_pool) {
        win_log(WIN_LOG_ERROR, "open: load pool create failed: %ls", path);
        win_toast_show(L"Cannot open file: out of memory.");
        free(buf);
        return false;
    }

    LARGE_INTEGER tscan;
    QueryPerformanceCounter(&tscan);
    WinLoadedDoc ld;
    WinDocLoadStatus status = win_doc_build_from_mem(
        buf, len, enc, win_file_type_hint(path), load_pool, &ld);
    if (status != WIN_DOC_LOAD_OK) {
        if (status == WIN_DOC_LOAD_DECODE) {
            win_log(WIN_LOG_ERROR, "open: decode failed: %ls", path);
            win_toast_show_path(
                L"Cannot decode file (unknown or unsupported encoding): ", path);
        } else {
            size_t need = brd_doc_line_array_bytes(ld.file->line_count);
            if (need > flo_avail(load_pool)) {
                win_log(WIN_LOG_ERROR,
                        "open: line index does not fit the pool: %d lines, "
                        "need %Iu B, avail %Iu B: %ls",
                        ld.file->line_count, need, flo_avail(load_pool), path);
                win_toast_show_path(
                    L"Cannot open file (not enough memory for the line "
                    L"index): ", path);
            } else {
                win_log(WIN_LOG_ERROR, "open: document create failed: %ls",
                        path);
                WCHAR oom[WIN_TOAST_TEXT_MAX];
                win_file_error_message(L"Cannot open file", path,
                                       ERROR_NOT_ENOUGH_MEMORY, oom,
                                       sizeof oom / sizeof oom[0]);
                win_toast_show(oom);
            }
            win_doc_loaded_close(&ld);
        }
        flo_pool_destroy(load_pool);
        return false;
    }

    BrdFile *file = ld.file;
    BrdDoc *doc = ld.doc;

    QueryPerformanceCounter(&t1);
    win_log(WIN_LOG_INFO,
            "loaded %ls: %Iu bytes, %d lines, max_cells=%u, %.1f ms",
            path, len, doc->line_count, doc->max_cells, qpc_ms(t0, t1));
    if (win_log_prof())
        win_log(WIN_LOG_INFO, "prof: read %.1f ms / doc+maxscan %.1f ms",
                qpc_ms(t0, tscan), qpc_ms(tscan, t1));

    panes_detach_doc();
    recovery_forget();
    win_session_install_file(&g_session, file, doc, path, file->encoding,
                             file->bom_len != 0,
                             enc_auto ? BRD_ENC_AUTO : enc,
                             lang_copy[0] ? lang_copy : NULL, &load_stat);
    win_elevate_seen_reset();
    win_pool_replace(load_pool);
    flo_squeeze(g_pool);   /* compact the adopted document's own pool */
    panes_set_doc(g_session.doc);
    doc_ui_refresh();
    if (file->odd_tail)
        win_toast_show(L"Odd file size: the last byte is shown as '\u00D7'.");
    if (file->is_binary && file->encoding != BRD_ENC_UTF16_LE
        && file->encoding != BRD_ENC_UTF16_BE)
        win_toast_show(L"Binary file shown as text.");
    return true;
}

bool doc_load_enc(const WCHAR *path, int enc)
{
    return doc_load_enc_err(path, enc, NULL, NULL);
}

bool doc_load_enc_lang(const WCHAR *path, int enc, const char *lang)
{
    return doc_load_enc_err(path, enc, lang, NULL);
}

/* Open/DnD: a recovery for the chosen path wins over the disk copy when
 * its base stat still matches; a changed file asks first. Debug assets,
 * Reload As and mtime reloads never come here. */
bool doc_open_with_recovery(const WCHAR *path, int enc, const char *lang,
                                   bool *out_from_recovery, DWORD *out_err)
{
    if (out_from_recovery) *out_from_recovery = false;
    if (out_err) *out_err = 0;

    WCHAR claim[MAX_PATH];
    if (!win_recovery_claim_next(path, claim))
        return doc_load_enc_err(path, enc, lang, out_err);

    RecoveryInfo info;
    if (!win_recovery_peek(claim, &info)) {
        recovery_quarantine_claim(claim, WIN_RECOVERY_LOAD_INVALID);
        return doc_load_enc_err(path, enc, lang, out_err);
    }

    WinFileStat cur = win_file_stat(path);
    if (!win_file_stat_equal(&cur, &info.disk)) {
        static const TASKDIALOG_BUTTON btns[] = {
            { DLG_BTN_RESTORE, L"Restore Buffer" },
            { DLG_BTN_OPEN_DISK, L"Open from Disk" },
            { IDCANCEL, L"Cancel" },
        };
        int rc = dlg_buttons(TD_WARNING_ICON,
            L"The file has changed on disk since the unsaved changes "
            L"were captured.",
            L"Choose which copy to keep.",
            btns, (UINT)ARRAYSIZE(btns), IDCANCEL, IDCANCEL);
        if (rc == IDCANCEL) {
            WCHAR back[MAX_PATH];
            win_recovery_unclaim(claim, back);
            return false;
        }
        if (rc != DLG_BTN_RESTORE) {
            if (doc_load_enc_err(path, enc, lang, out_err)) {
                if (!win_recovery_delete(claim))
                    win_log(WIN_LOG_WARN,
                            "recovery: delete failed after disk open: %ls",
                            claim);
                return true;
            }
            WCHAR back[MAX_PATH];
            win_recovery_unclaim(claim, back);
            return false;
        }
    }

    WinRecoveryLoadStatus status = WIN_RECOVERY_LOAD_INVALID;
    if (recovery_install(claim, false, &status)) {
        recovery_unclaim_tracked();
        apply_pending_view();
        if (out_from_recovery) *out_from_recovery = true;
        return true;
    }
    recovery_quarantine_claim(claim, status);
    return doc_load_enc_err(path, enc, lang, out_err);
}

/* ── main window ────────────────────────────────────────────────────── */

/* Reveal the hidden pane with the active pane's view state handed over;
 * the caller owns focus — it may move only after layout_children(). */
static void split_reveal_pane(void)
{
    if (!g_panes[1]) return;
    /* size the sibling before the hand-over: the copy's clamp must see
     * the final stack geometry, and a later WM_SIZE cannot undo a
     * shrink done against stale (pre-layout) metrics */
    win_main_layout();
    /* wrap before the hand-over when it is on: the copy then resolves the
     * caret's goal through the wrap layout instead of walking the grid
     * landmarks to the caret byte */
    bool wrap = g_ui.wrap;
    if (wrap)
        win_edit_set_wrap(g_panes[1], true);
    win_edit_copy_view(g_panes[1],
                       g_panes[1] == g_active_pane ? g_panes[0]
                                                   : g_active_pane);
    if (!wrap)
        win_edit_set_wrap(g_panes[1], false);
    ShowWindow(g_panes[1], SW_SHOWNOACTIVATE);
}

/* dirty per the 24.10 rule: until the first save dirty ⇔ the history
 * has applied ops (undo back to zero clears it); after the first save
 * any edit dirties and only save/load/new clean up (sticky, safe side) */
static void doc_dirty_recheck(void)
{
    if (win_session_note_doc_changed(&g_session))
        update_title();
    lex_off_notify();
}

static void open_flow(void)
{
    WCHAR path[MAX_PATH] = L"";
    int enc = BRD_ENC_AUTO;
    WCHAR dir[MAX_PATH];
    dir_name_only(g_session.meta.path, dir);
    win_modal_enter();
    bool chosen = win_dlg_open_file(g_main, path, &enc,
                                    dir[0] ? dir : NULL,
                                    win_prefs_get()->system_file_dialogs);
    win_modal_leave();
    if (!chosen)
        return;
    mru_capture_view();
    if (doc_open_with_recovery(path, enc, NULL, NULL, NULL))
        mru_touch_current();
}

/* Menu, toolbar and context-menu commands share one execution path. */
static void active_pane_command(WinEditCmd cmd)
{
    if (g_active_pane) win_edit_exec_command(g_active_pane, cmd, false);
}

static void about_flow(void)
{
    TASKDIALOGCONFIG cfg = { 0 };
    cfg.cbSize = sizeof cfg;
    cfg.hwndParent = g_main;
    cfg.hInstance = g_inst;
    cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION
                | TDF_POSITION_RELATIVE_TO_WINDOW;
    cfg.pszWindowTitle = L"About Bred4";
    cfg.pszMainIcon = MAKEINTRESOURCEW(IDI_APP);
    cfg.pszMainInstruction = L"Bred4";
    cfg.pszContent = L"Version " APP_VERSION;
    cfg.dwCommonButtons = TDCBF_OK_BUTTON;
    win_modal_enter();
    win_dark_task_dialog(&cfg, NULL, NULL, NULL);
    win_modal_leave();
}

/* Current type key: the file's extension, or ".txt (default)" for a
 * NoName/extensionless document. */
static void current_type_label(WCHAR *out, size_t cap)
{
    if (!out || cap == 0) return;
    const WCHAR *path = g_session.meta.path;
    const WCHAR *name = file_name_only(path);
    const WCHAR *dot = path[0] ? wcsrchr(name, L'.') : NULL;
    if (!dot || !dot[1]) {
        wcsncpy(out, L".txt (default)", cap - 1);
        out[cap - 1] = 0;
        return;
    }
    wcsncpy(out, dot, cap - 1);
    out[cap - 1] = 0;
    CharLowerBuffW(out, (DWORD)wcslen(out));
}

static void current_type_key(char ext[WIN_PREFS_EXT_MAX],
                             char syntax[WIN_PREFS_EXT_MAX])
{
    char utf8[MAX_PATH * 3] = "";
    if (g_session.meta.path[0])
        WideCharToMultiByte(CP_UTF8, 0, g_session.meta.path, -1, utf8,
                            (int)sizeof(utf8), NULL, NULL);
    win_prefs_ext_for_path(utf8[0] ? utf8 : "untitled.txt", ext);
    BrdLang lang = g_session.meta.lang[0]
        ? brd_lang_from_name(g_session.meta.lang)
        : g_session.auto_lang;
    snprintf(syntax, WIN_PREFS_EXT_MAX, "%s", brd_lang_name(lang));
}

static bool type_hl_differs(const WinTypeSyntax *a, const WinTypeSyntax *b)
{
    uint8_t am = a ? a->mode : WIN_HL_AUTO;
    uint8_t bm = b ? b->mode : WIN_HL_AUTO;
    if (am != bm) return true;
    if (am != WIN_HL_ON) return false;
    int32_t al = a ? a->lang : -1;
    int32_t bl = b ? b->lang : -1;
    return al != bl;
}

static bool types_hl_differ(const WinSettings *a, const WinSettings *b)
{
    for (uint8_t i = 0; i < a->type_count; i++)
        if (type_hl_differs(&a->types[i],
                            win_prefs_type_for(b, a->types[i].ext,
                                               a->types[i].syntax)))
            return true;
    for (uint8_t i = 0; i < b->type_count; i++)
        if (type_hl_differs(win_prefs_type_for(a, b->types[i].ext,
                                               b->types[i].syntax),
                            &b->types[i]))
            return true;
    return false;
}

static bool types_diag_differ(const WinSettings *a, const WinSettings *b,
                              bool tips)
{
    for (uint8_t i = 0; i < a->type_count; i++) {
        const WinTypeSyntax *x = &a->types[i];
        const WinTypeSyntax *y = win_prefs_type_for(b, x->ext, x->syntax);
        uint8_t xv = tips ? x->diag_tip : x->diag;
        uint8_t yv = y ? (tips ? y->diag_tip : y->diag) : WIN_DIAG_DEFAULT;
        if ((xv == WIN_DIAG_OFF) != (yv == WIN_DIAG_OFF)) return true;
    }
    for (uint8_t i = 0; i < b->type_count; i++) {
        const WinTypeSyntax *y = &b->types[i];
        const WinTypeSyntax *x = win_prefs_type_for(a, y->ext, y->syntax);
        uint8_t xv = x ? (tips ? x->diag_tip : x->diag) : WIN_DIAG_DEFAULT;
        uint8_t yv = tips ? y->diag_tip : y->diag;
        if ((xv == WIN_DIAG_OFF) != (yv == WIN_DIAG_OFF)) return true;
    }
    return false;
}

/* One switch point for the effective theme: editor palette, chrome
 * colors, the dmlib chrome and the custom-painted popups. */
static void apply_theme_kind(int kind)
{
    unsigned stamp = kind == WIN_THEME_SYSTEM ? win_theme_system_stamp() : 0u;
    if (g_ui.theme == kind && g_theme_stamp == stamp) return;
    g_theme_stamp = stamp;
    bool dark = kind == WIN_THEME_DARK;
    g_ui.theme = kind;
    win_chrome_set(dark && win_dark_capable());
    win_ui_apply_all(&g_ui, g_panes, g_split_on);
    /* Rebuild the strip in place: the chrome subclass on the toolbar
     * handle stays valid, and no window is destroyed from a nested
     * message. */
    win_toolbar_set_dpi(g_dpi);
    win_toolbar_update_state();
    win_dark_apply_chrome(g_main, g_toolbar, g_status, g_panes,
                          win_chrome_is_dark());
    win_find_apply_theme();
    win_toast_apply_theme();
    win_log(WIN_LOG_INFO, "theme: editor=%d chrome=%d",
            (int)g_ui.theme, win_chrome_is_dark() ? 1 : 0);
}

static int theme_kind_now(const WinSettings *s)
{
    return win_ui_theme_kind((WinThemeMode)s->theme,
                             win_dark_system_is_dark(),
                             win_dark_high_contrast());
}

static void theme_follow_system(void)
{
    apply_theme_kind(theme_kind_now(win_prefs_get()));
}

static bool settings_apply(const WinSettings *old, const WinSettings *s)
{
    if (!old || !s) return false;
    if (win_prefs_equal(old, s)) return true;

    bool nums_changed = s->show_line_numbers != old->show_line_numbers;
    bool brackets_changed = s->highlight_brackets != old->highlight_brackets;
    int kind_now = theme_kind_now(s);
    bool theme_changed = kind_now != g_ui.theme;
    bool font_changed = s->font_pt != old->font_pt;
    bool hl_changed = s->syntax_highlight != old->syntax_highlight
                   || types_hl_differ(s, old);
    bool diag_changed = types_diag_differ(s, old, false);
    bool tip_changed = types_diag_differ(s, old, true);
    const WinSettings before = *win_prefs_get();
    if (!win_prefs_set(s)) {
        win_prefs_restore(&before);
        win_log(WIN_LOG_WARN, "settings: save failed");
        return false;
    }
    win_find_set_avoid_occlusion(s->find_avoid_occlusion);
    if (nums_changed || brackets_changed || font_changed) {
        g_ui.line_numbers = s->show_line_numbers;
        g_ui.brackets = s->highlight_brackets;
        g_ui.font_pt = s->font_pt;
        win_ui_apply_all(&g_ui, g_panes, g_split_on);
        if (nums_changed) view_menu_update_state();
    }
    if (theme_changed) apply_theme_kind(kind_now);
    if (hl_changed) {
        win_session_refresh_language(&g_session);
        highlight_policy_apply();
        syntax_menu_update_state();
    }
    if (diag_changed || tip_changed) {
        bool pass_changed = diag_policy_apply();
        if (pass_changed) {
            win_statusbar_set_doc(g_status, &g_session);
            if (!hl_changed) {
                for (int i = 0; i < 2; i++)
                    if (g_panes[i])
                        win_edit_diag_refresh(g_panes[i]);
            }
        }
    }
    indent_policy_apply();
    if (hl_changed) {
        for (int i = 0; i < 2; i++)
            if (g_panes[i])
                win_edit_lex_refresh(g_panes[i]);
    }
    return true;
}

typedef struct {
    WinSettings applied;
} SettingsApplyState;

static bool settings_apply_cb(void *ctx, const WinSettings *values)
{
    SettingsApplyState *st = (SettingsApplyState *)ctx;
    if (!st || !values) return false;
    bool ok = settings_apply(&st->applied, values);
    if (ok) st->applied = *values;
    return ok;
}

static void settings_flow(int initial_page)
{
    WinSettings s = *win_prefs_get();
    SettingsApplyState st = { .applied = s };
    char ext[WIN_PREFS_EXT_MAX], syntax[WIN_PREFS_EXT_MAX];
    current_type_key(ext, syntax);
    WCHAR ext_label[40], lang_label[64], label[96];
    current_type_label(ext_label, ARRAYSIZE(ext_label));
    const char *lang = brd_lang_display_name(brd_lang_from_name(syntax));
    if (!MultiByteToWideChar(CP_UTF8, 0, lang, -1, lang_label,
                             (int)(ARRAYSIZE(lang_label))))
        lang_label[0] = 0;
    swprintf(label, ARRAYSIZE(label), L"%ls @ %ls", ext_label, lang_label);
    WinDlgSettingsType type = { label, ext, syntax };

    win_modal_enter();
    win_dlg_settings(g_main, g_inst, &s, &type, &st.applied, initial_page,
                     settings_apply_cb, &st);
    win_modal_leave();
}

static void goto_line_flow(void)
{
    if (!win_session_has_text(&g_session) || !g_active_pane) return;
    int line = 1, col = 1;
    win_edit_get_caret(g_active_pane, &line, &col);
    int target = line;
    win_modal_enter();
    bool ok = win_dlg_goto_line(g_main, g_inst, g_session.doc->line_count,
                                line, &target);
    win_modal_leave();
    if (ok) win_edit_goto_line(g_active_pane, target);
}

/* Menu/toolbar language pick: 0 = auto, -1 = off, >0 = BrdLang. */
static void syntax_apply(int lang)
{
    if (!g_session.doc) return;
    if (lang == 0) win_session_set_language_auto(&g_session);
    else if (lang < 0) win_session_set_language(&g_session, BRD_LANG_NONE);
    else win_session_set_language(&g_session, (BrdLang)lang);
    win_main_apply_language_policy();
    lex_off_notify();
    mru_touch_current();
}

static HCURSOR split_cursor(void)
{
    static HCURSOR cur;
    if (!cur) cur = LoadCursorW(NULL, IDC_SIZENS);
    return cur;
}

static void split_ratio_save(void)
{
    WinSettings s = *win_prefs_get();
    if (s.split_permille == g_ui.split_permille) return;
    s.split_permille = g_ui.split_permille;
    if (!win_prefs_set(&s))
        win_log(WIN_LOG_WARN, "settings: split ratio save failed");
}

static void split_drag_finish(bool relayout)
{
    if (!win_main_split_dragging()) return;
    bool moved = win_main_split_drag_end(relayout);
    if (GetCapture() == g_main) ReleaseCapture();
    if (moved) split_ratio_save();
}

static LRESULT CALLBACK main_wnd_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_SIZE:
        /* the first WM_SIZE arrives inside CreateWindowExW, before g_main */
        if (!g_main || wnd != g_main) break;
        win_main_layout();
        return 0;

    case WM_MOVE:
        if (!g_main || wnd != g_main) break;
        win_main_toast_relayout();
        win_find_layout(g_main);
        return 0;

    case WM_LBUTTONDOWN: {
        int y = (int)(short)HIWORD(lp);
        if (win_main_split_drag_begin(y)) {
            SetCapture(wnd);
            return 0;
        }
        break;
    }

    case WM_MOUSEMOVE:
        if (win_main_split_dragging()) {
            win_main_split_drag_move((int)(short)HIWORD(lp));
            return 0;
        }
        break;

    case WM_LBUTTONUP:
        if (win_main_split_dragging()) {
            split_drag_finish(true);
            return 0;
        }
        break;

    case WM_CAPTURECHANGED:
        if (win_main_split_dragging()) {
            split_drag_finish(true);
            return 0;
        }
        break;

    case WM_SETCURSOR:
        if (win_main_split_dragging()) {
            SetCursor(split_cursor());
            return TRUE;
        }
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(wnd, &pt);
            if (win_main_split_hit(pt.y)) {
                SetCursor(split_cursor());
                return TRUE;
            }
        }
        break;

    case WM_INITMENUPOPUP:
        if ((HMENU)wp == g_file_menu) file_menu_update_state();
        if ((HMENU)wp == g_recent_menu) mru_fill_menu(g_recent_menu);
        if ((HMENU)wp == g_edit_menu) edit_menu_update_state();
        if ((HMENU)wp == g_view_menu) view_menu_update_state();
        if ((HMENU)wp == g_search_menu) search_menu_update_state();
        return 0;

    case WM_COMMAND: {
        int id = LOWORD(wp);
        win_log(WIN_LOG_DEBUG, "cmd: %d", id);
        if (id >= IDM_FILE_MRU_FIRST && id <= IDM_FILE_MRU_LAST) {
            size_t k = (size_t)(id - IDM_FILE_MRU_FIRST);
            if (k < g_mru_cmd_count) mru_open_entry(g_mru_cmd_entry[k]);
        } else switch (id) {
        case IDM_FILE_NEW:
            if (prompt_save_changes()) doc_new();
            break;
        case IDM_FILE_OPEN:
            if (prompt_save_changes()) open_flow();
            break;
        case IDM_FILE_SAVE:
            if (win_session_save_enabled(&g_session)) doc_save();
            break;
        case IDM_FILE_SAVE_AS:
            save_as_flow();
            break;
        case IDM_FILE_PRINT:
            print_flow();
            break;
        case IDM_FILE_COPY_PATH:
            copy_full_path();
            break;
        case IDM_FILE_MRU_CLEAR:
            mru_ensure_loaded();
            win_mru_clear(&g_mru);
            break;
        case IDM_FILE_MRU_EMPTY:
            break;
        case IDM_FILE_EXIT:
            win_log(WIN_LOG_INFO, "exit: by menu");
            app_close_request();
            break;
        case IDM_RELOAD_AUTO:
            reload_as_flow(BRD_ENC_AUTO);
            break;
        case IDM_EDIT_UNDO:       active_pane_command(BRED4CMD_UNDO);       break;
        case IDM_EDIT_REDO:       active_pane_command(BRED4CMD_REDO);       break;
        case IDM_EDIT_CUT:        active_pane_command(BRED4CMD_CUT);        break;
        case IDM_EDIT_COPY:       active_pane_command(BRED4CMD_COPY);       break;
        case IDM_EDIT_PASTE:      active_pane_command(BRED4CMD_PASTE);      break;
        case IDM_EDIT_PASTE_PLAIN:
            active_pane_command(BRED4CMD_PASTE_PLAIN);
            break;
        case IDM_EDIT_DELETE:     active_pane_command(BRED4CMD_DELETE_FWD); break;
        case IDM_EDIT_SELECT_ALL: active_pane_command(BRED4CMD_SELECT_ALL); break;
        case IDM_EDIT_CONVERT_SPACES:
            active_pane_command(BRED4CMD_CONVERT_SPACES);
            break;
        case IDM_EDIT_CONVERT_TABS:
            active_pane_command(BRED4CMD_CONVERT_TABS);
            break;
        case IDM_EDIT_TRIM_TRAILING:
            active_pane_command(BRED4CMD_TRIM_TRAILING);
            break;
        case IDM_SEARCH_NEXT_UNDECODABLE:
            active_pane_command(BRED4CMD_NEXT_UNDECODABLE);
            break;
        case IDM_SEARCH_PREV_UNDECODABLE:
            active_pane_command(BRED4CMD_PREV_UNDECODABLE);
            break;
        case IDM_SEARCH_NEXT_ERROR:
            active_pane_command(BRED4CMD_NEXT_ERROR);
            break;
        case IDM_SEARCH_PREV_ERROR:
            active_pane_command(BRED4CMD_PREV_ERROR);
            break;
        case IDM_SEARCH_FIND:
            if (win_session_has_text(&g_session) && g_active_pane)
                win_find_open(g_active_pane, false);
            break;
        case IDM_SEARCH_REPLACE:
            if (win_session_has_text(&g_session) && g_active_pane)
                win_find_open(g_active_pane, true);
            break;
        case IDM_SEARCH_FIND_NEXT:
            if (win_session_has_text(&g_session) && g_active_pane)
                win_find_repeat(g_active_pane, false);
            break;
        case IDM_SEARCH_FIND_PREV:
            if (win_session_has_text(&g_session) && g_active_pane)
                win_find_repeat(g_active_pane, true);
            break;
        case IDM_SEARCH_GOTO:
            goto_line_flow();
            break;
        case IDM_VIEW_WRAP: {
            SendMessageW(wnd, BRED4WM_SET_WRAP,
                         (WPARAM)(g_ui.wrap ? FALSE : TRUE), 0);
            break;
        }
        case IDM_VIEW_INVIS: {
            SendMessageW(wnd, BRED4WM_SET_INVIS,
                         (WPARAM)(g_ui.invisibles ? FALSE : TRUE), 0);
            break;
        }
        case IDM_VIEW_LINE_NUMBERS: {
            SendMessageW(wnd, BRED4WM_SET_LINE_NUMBERS,
                         (WPARAM)(g_ui.line_numbers ? FALSE : TRUE), 0);
            break;
        }
        case IDM_VIEW_SPLIT:
            SendMessageW(wnd, BRED4WM_TOGGLE_SPLIT, 0, 0);
            break;
        case IDM_VIEW_SYNTAX:
            syntax_show_dropdown(NULL);
            break;
        case IDM_VIEW_SYNTAX_AUTO:
            syntax_apply(0);
            break;
        case IDM_VIEW_SYNTAX_OFF:
            syntax_apply(-1);
            break;
        case IDM_TOOLS_SETTINGS:
            settings_flow(WIN_SETTINGS_PAGE_APP);
            break;
        case IDM_TOOLS_SETTINGS_TYPE:
            settings_flow(WIN_SETTINGS_PAGE_TYPE);
            break;
        case IDM_HELP_ABOUT:
            about_flow();
            break;
        case IDM_HELP_UPDATE:
            win_update_check_flow(g_main);
            break;
        default:
            if (id >= IDM_RELOAD_ENC_FIRST && id <= IDM_RELOAD_ENC_LAST) {
                const BrdEncoding *list = NULL;
                size_t n = 0;
                brd_enc_list(&list, &n);
                size_t k = (size_t)(id - IDM_RELOAD_ENC_FIRST);
                if (k < n) reload_as_flow((int)list[k]);
            } else if (id >= IDM_VIEW_SYNTAX_FIRST
                       && id <= IDM_VIEW_SYNTAX_LAST) {
                int lang = id - IDM_VIEW_SYNTAX_FIRST + 1;
                if (lang < BRD_LANG_COUNT) syntax_apply(lang);
            }
            break;
        }
        if (g_toolbar && IsWindow(g_toolbar))
            win_toolbar_refresh_clipboard();
        return 0;
    }

    case WM_NOTIFY: {
        const NMHDR *nm = (const NMHDR *)lp;
        if (nm->hwndFrom == g_toolbar
            && nm->code == (UINT)TBN_GETINFOTIP) {
            NMTBGETINFOTIPW *tip = (NMTBGETINFOTIPW *)lp;
            int cmd = tip->iItem;
            TBBUTTON btn;
            if (SendMessageW(g_toolbar, TB_GETBUTTON,
                             (WPARAM)tip->iItem, (LPARAM)&btn))
                cmd = btn.idCommand;
            win_toolbar_tip(cmd, tip->pszText, tip->cchTextMax);
            return 0;
        }
        if (nm->hwndFrom == g_toolbar
            && nm->code == (UINT)TBN_DROPDOWN) {
            const NMTOOLBARW *tb = (const NMTOOLBARW *)lp;
            if (tb->iItem == IDM_FILE_OPEN) {
                mru_show_dropdown(tb);
                return TBDDRET_DEFAULT;
            }
            if (tb->iItem == IDM_VIEW_SYNTAX) {
                syntax_show_dropdown(tb);
                return TBDDRET_DEFAULT;
            }
        }
        break;
    }

    case WM_CLIPBOARDUPDATE:
        win_toolbar_refresh_clipboard();
        return 0;

    case WM_DROPFILES:
        win_drop_begin((HDROP)wp);
        return 0;

    case BRED4WM_DROP:
        win_drop_dispatch();
        return 0;

    case WM_CLOSE:
        if (!IsWindowEnabled(wnd)) {
            /* a modal dialog disables the owner: raise the dialog instead */
            HWND popup = GetLastActivePopup(wnd);
            if (popup && popup != wnd) {
                if (IsIconic(popup)) ShowWindow(popup, SW_RESTORE);
                SetForegroundWindow(popup);
            }
            win_log(WIN_LOG_INFO, "close: ignored, modal popup raised");
            return 0;
        }
        if (win_session_dirty(&g_session)) {
            /* the taskbar close button does not activate the window: bring
             * it up so the save prompt is visible */
            if (IsIconic(wnd)) ShowWindow(wnd, SW_RESTORE);
            if (!SetForegroundWindow(wnd)) {
                /* foreground lock: flash the taskbar button */
                FLASHWINFO fi;
                memset(&fi, 0, sizeof(fi));
                fi.cbSize  = (UINT)sizeof(fi);
                fi.hwnd    = wnd;
                fi.dwFlags = FLASHW_TRAY | FLASHW_TIMERNOFG;
                fi.uCount  = 3;
                FlashWindowEx(&fi);
            }
        }
        if (!prompt_save_changes()) return 0;
        mru_capture_view();
        recovery_forget();
        win_log(WIN_LOG_INFO, "close: exiting");
        /* the typed query lives in the widget's combo: save and destroy it
         * while its handles, and the owner it hangs on, are still real */
        win_find_destroy();
        DestroyWindow(wnd);
        return 0;

    case WM_QUERYENDSESSION:
        win_log(WIN_LOG_INFO, "endsession: query lParam=0x%08lx",
                (unsigned long)lp);
        mru_capture_view();
        if (g_main) {
            /* declare the operation before it can take long; a repeated
             * query replaces the previous reason instead of failing on an
             * existing one */
            ShutdownBlockReasonDestroy(g_main);
            if (!ShutdownBlockReasonCreate(g_main,
                    L"Bred4 is saving a recovery copy before shutdown."))
                win_log(WIN_LOG_WARN,
                        "endsession: block reason create failed (err %lu)",
                        GetLastError());
        }
        if (!recovery_write_if_dirty()) {
            if (g_main) {
                ShutdownBlockReasonDestroy(g_main);
                if (!ShutdownBlockReasonCreate(g_main,
                        L"Bred4 could not save a recovery copy. Save your "
                        L"changes before shutting down."))
                    win_log(WIN_LOG_WARN,
                            "endsession: block reason failed (err %lu)",
                            GetLastError());
            }
            win_log(WIN_LOG_INFO,
                    "endsession: blocked (recovery write failed)");
            return FALSE;
        }
        if (g_main) ShutdownBlockReasonDestroy(g_main);
        win_log(WIN_LOG_INFO, "endsession: allowed");
        return TRUE;

    case WM_ENDSESSION:
        win_log(WIN_LOG_INFO, "endsession: wParam=%d", (int)wp);
        if (!wp) recovery_session_end_unblock();
        return 0;

    case BRED4WM_CARET:
        win_statusbar_set_caret(g_status, (HWND)wp);
        win_toolbar_update_state();
        return 0;

    case BRED4WM_PANE_FOCUSED:
        g_active_pane = (HWND)wp;
        win_find_set_pane(g_active_pane);
        win_statusbar_set_caret(g_status, g_active_pane);
        view_menu_update_state();
        win_toolbar_update_state();
        return 0;

    case BRED4WM_DOC_CHANGED: {
        /* synchronous fan-out: lp points to a stack BrdEditNote of the
         * sending pane and must reach every sibling before the sender's
         * call frame unwinds */
        HWND src = (HWND)wp;
        if (!src) src = g_active_pane;
        for (int i = 0; i < 2; i++)
            if (g_panes[i] && g_panes[i] != src)
                SendMessageW(g_panes[i], BRED4WM_DOC_APPLY, 0, lp);
        win_find_on_doc_changed();
        doc_dirty_recheck();
        recovery_note_edit();
        win_statusbar_set_doc(g_status, &g_session);
        win_toolbar_update_state();
        return 0;
    }

    case BRED4WM_SCAN_PUBLISHED:
        for (int i = 0; i < 2; i++)
            if (g_panes[i])
                SendMessageW(g_panes[i], BRED4WM_SCAN_PUBLISHED, 0, 0);
        /* the scan may move visual rows under the open find widget */
        if (win_find_is_open()) win_find_layout(g_main);
        return 0;

    case BRED4WM_DIAG_PUBLISHED: {
        HWND src = (HWND)wp;
        win_statusbar_set_doc(g_status, &g_session);
        for (int i = 0; i < 2; i++)
            if (g_panes[i] && g_panes[i] != src)
                SendMessageW(g_panes[i], BRED4WM_DIAG_PUBLISHED, 0, 0);
        return 0;
    }

    case BRED4WM_SCAN_DONE: {
        HWND src = (HWND)wp;
        for (int i = 0; i < 2; i++)
            if (g_panes[i] && g_panes[i] != src)
                SendMessageW(g_panes[i], BRED4WM_SCAN_DONE, 0, 0);
        return 0;
    }

    case BRED4WM_SET_WRAP: {
        g_ui.wrap = wp != 0;
        win_ui_apply_all(&g_ui, g_panes, g_split_on);
        view_menu_update_state();
        win_toolbar_update_state();
        return 0;
    }

    case BRED4WM_SET_INVIS: {
        g_ui.invisibles = wp != 0;
        win_ui_apply_all(&g_ui, g_panes, g_split_on);
        view_menu_update_state();
        return 0;
    }

    case BRED4WM_SET_LINE_NUMBERS: {
        g_ui.line_numbers = wp != 0;
        win_ui_apply_all(&g_ui, g_panes, g_split_on);
        WinSettings s = *win_prefs_get();
        s.show_line_numbers = g_ui.line_numbers;
        if (!win_prefs_set(&s))
            win_log(WIN_LOG_WARN, "settings: save failed");
        view_menu_update_state();
        return 0;
    }

    case BRED4WM_CLOSE_REQUEST:
        app_close_request();
        return 0;

    case BRED4WM_ESCAPE:
        /* bare Esc at the pane level: the open find widget owns the
         * first level, only then does the window close */
        if (win_find_is_open())
            win_find_close();
        else
            app_close_request();
        return 0;

    case BRED4WM_CONTEXT_MENU: {
        HWND pane = (HWND)wp;
        const POINT *pt = (const POINT *)lp;
        if (pane && pt) win_edit_context_menu_show(pane, *pt);
        return 0;
    }

    case BRED4WM_TOGGLE_SPLIT:
        split_drag_finish(false);
        g_split_on = !g_split_on;
        if (g_split_on) {
            split_reveal_pane();
            if (g_panes[1]) SetFocus(g_panes[1]);
        } else {
            /* unsplit keeps the active pane's state: if it was the lower
             * one, hand its view to the pane that stays on screen */
            bool lower = g_panes[1] && g_active_pane == g_panes[1];
            if (lower) win_edit_copy_view(g_panes[0], g_panes[1]);
            if (g_panes[1]) ShowWindow(g_panes[1], SW_HIDE);
            if (lower) SetFocus(g_panes[0]);
            win_main_layout();
        }
        win_log(WIN_LOG_INFO, "split: %d (pane %d)",
                (int)g_split_on, pane_index(g_active_pane));
        view_menu_update_state();
        return 0;

    case BRED4WM_FOCUS_NEXT_PANE:
        if (!g_split_on) {
            g_split_on = true;
            split_reveal_pane();
            win_log(WIN_LOG_INFO, "split: %d (pane %d)",
                    (int)g_split_on, pane_index(g_active_pane));
            view_menu_update_state();
        }
        SetFocus(g_active_pane == g_panes[0] ? g_panes[1] : g_panes[0]);
        return 0;

    case WM_DPICHANGED: {
        UINT dpi = LOWORD(wp);
        const RECT *sug = (const RECT *)lp;
        g_dpi = dpi;
        panes_set_dpi(dpi);
        win_toolbar_set_dpi(dpi);
        win_dark_apply_chrome(g_main, g_toolbar, g_status, g_panes,
                              win_chrome_is_dark());
        SetWindowPos(wnd, NULL, sug->left, sug->top,
                     sug->right - sug->left, sug->bottom - sug->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        win_main_layout();
        win_find_layout(g_main);
        return 0;
    }

    case WM_ACTIVATE:
        win_log(WIN_LOG_DEBUG, "main activate: state=%u min=%d",
                (unsigned)LOWORD(wp), (int)(short)HIWORD(wp));
        if (LOWORD(wp) != WA_INACTIVE)
            activate_disk_check();
        break;

    case WM_SETFOCUS:
        win_log(WIN_LOG_DEBUG, "focus: main set");
        if (g_active_pane) SetFocus(g_active_pane);
        return 0;

    case WM_ACTIVATEAPP:
        win_log(WIN_LOG_DEBUG, "main activateapp: %d", (int)wp);
        win_toast_notify_app_active(wp != 0);
        for (int i = 0; i < 2; i++)
            if (g_panes[i])
                win_edit_notify_app_active(g_panes[i], wp != 0);
        win_toolbar_refresh_clipboard();
        if (!wp) recovery_flush_background();
        return 0;

    case WM_SETTINGCHANGE:
        for (int i = 0; i < 2; i++)
            if (g_panes[i])
                win_edit_notify_settings_changed(g_panes[i]);
        theme_follow_system();
        return 0;

    case WM_DESTROY:
        split_drag_finish(false);
        RemoveClipboardFormatListener(wnd);
        g_main = NULL;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

static ATOM register_main_class(HINSTANCE inst)
{
    WNDCLASSEXW wc = { 0 };
    wc.cbSize        = sizeof(wc);
    wc.style          = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc    = main_wnd_proc;
    wc.hInstance      = inst;
    wc.hIcon          = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
    if (!wc.hIcon)
        wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    wc.hIconSm        = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP),
                                          IMAGE_ICON,
                                          GetSystemMetrics(SM_CXSMICON),
                                          GetSystemMetrics(SM_CYSMICON),
                                          LR_SHARED);
    if (!wc.hIconSm)
        wc.hIconSm = wc.hIcon;
    wc.hCursor        = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground  = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName  = MAIN_WND_CLASS;
    if (!RegisterClassExW(&wc)) return 0;

    WNDCLASSEXW mc = { 0 };
    mc.cbSize       = sizeof(mc);
    mc.lpfnWndProc  = DefWindowProcW;
    mc.hInstance    = inst;
    mc.lpszClassName = DOC_MARKER_CLASS;
    if (!RegisterClassExW(&mc)) return 0;
    return 1;
}

static void app_oom_report(const char *source, const char *site,
                           size_t bytes, const char *detail)
{
    win_log(WIN_LOG_ERROR, "OOM: %s %s %Iu bytes%s",
            source, site, bytes, detail ? detail : "");
}

/* Deriv eviction: once a second, hand the core the visible bands of the
 * live panes so the rotating sweep never frees derivs someone paints.
 * The core keeps its own watermark; a quiet idle window does nothing. */
#define EVICT_TIMER    2
#define EVICT_PERIOD_MS 1000

static void CALLBACK evict_timer_proc(HWND wnd, UINT msg, UINT_PTR id,
                                      DWORD ticks)
{
    (void)wnd;
    (void)msg;
    (void)id;
    (void)ticks;
    if (!g_main) return;

    BrdDoc *doc = NULL;
    BrdDerivBand bands[2];
    int n = 0;
    for (int i = 0; i < 2; i++) {
        if (!g_panes[i] || !IsWindow(g_panes[i])
            || !IsWindowVisible(g_panes[i]))
            continue;
        int first = 0, last = 0;
        BrdDoc *pane_doc = NULL;
        win_edit_visible_band(g_panes[i], &pane_doc, &first, &last);
        if (!pane_doc || first > last) continue;
        if (!doc) doc = pane_doc;
        bands[n].first = first;
        bands[n].last = last;
        n++;
    }
    if (!doc || !n) return;
    int evicted = brd_doc_deriv_evict(doc, bands, n, 4096);
    if (evicted > 0)
        win_log(WIN_LOG_INFO, "deriv evict: %d rows (live %u)",
                evicted, (unsigned)doc->deriv_count);
}

static void app_shutdown(void)
{
    win_find_destroy();
    win_drop_shutdown();
    recovery_shutdown();
    if (g_main) {
        KillTimer(g_main, EVICT_TIMER);
        DestroyWindow(g_main);
        g_main = NULL;
    }
    win_print_shutdown();
    win_session_destroy(&g_session);

    if (g_pool) {
        size_t live_blocks = 0, live_bytes = 0;
        size_t kb[FLO_KIND_COUNT];
        flo_live_state(g_pool, &live_blocks, &live_bytes);
        flo_live_state_kind(g_pool, kb, NULL);
        char kinds[128] = "";
        if (live_blocks)
            snprintf(kinds, sizeof kinds,
                     " (lines %Iu, gap %Iu, undo %Iu, other %Iu)",
                     kb[FLO_KIND_LINES], kb[FLO_KIND_GAP],
                     kb[FLO_KIND_UNDO], kb[FLO_KIND_OTHER]);
        if (live_blocks) {
            WinLogLevel saved = win_log_get_level();
            if (saved < WIN_LOG_ERROR)
                win_log_set_level(WIN_LOG_ERROR);
            win_log(WIN_LOG_ERROR,
                    "flo exit: %Iu live blocks, %Iu bytes - LEAK%s",
                    live_blocks, live_bytes, kinds);
            if (saved < WIN_LOG_ERROR)
                win_log_set_level(saved);
        } else {
            win_log(WIN_LOG_INFO,
                    "flo exit: 0 live blocks, 0 bytes");
        }
    }

    win_toolbar_destroy();
    win_prefs_flush();
    brd_mru_free(&g_mru);
    if (g_pool) {
        flo_pool_destroy(g_pool);
        g_pool = NULL;
    }
    win_log_shutdown();
}

static HWND main_pane_source(int index)
{
    return (index >= 0 && index < 2) ? g_panes[index] : NULL;
}

static UINT main_dpi_source(void) { return g_dpi; }
static HINSTANCE main_instance_source(void) { return g_inst; }
static bool find_prefs_load(BrdFindPrefs *out)
{
    return win_find_store_load(out);
}
static bool find_prefs_save(const BrdFindPrefs *in)
{
    return win_find_store_save(in);
}

static bool startup_recovery_claim(void *ud, WCHAR claim[MAX_PATH])
{
    (void)ud;
    return win_recovery_claim_next(NULL, claim);
}

static bool startup_recovery_install(void *ud, const WCHAR *claim,
                                     WinRecoveryLoadStatus *out_status)
{
    (void)ud;
    return recovery_install(claim, true, out_status);
}

static void startup_recovery_fail(void *ud, const WCHAR *claim,
                                  WinRecoveryLoadStatus status)
{
    (void)ud;
    recovery_quarantine_claim(claim, status);
}

int APIENTRY wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show)
{
    (void)prev;
    (void)cmdline;

    WinCliParse early;
    if (cli_parse_raw(&early) && early.elevated_seen) {
        if (win_cli_mode(&early) == WIN_CLI_MODE_ELEVATED_SAVE) {
            win_log_init();
            int rc = win_elevate_child_main(early.opts.elevated_pipe);
            win_log_shutdown();
            return rc;
        }
        return 1;
    }

    win_log_init();
    win_session_init(&g_session);
    win_session_set_replace_hook(&g_session, print_on_doc_replace, NULL);
    win_prefs_load();
    brd_oom_set_hook(app_oom_report);

    WinCliParse cli;
    cli_parse_command_line(&cli);
    const WinCliMode cli_mode = win_cli_mode(&cli);
    if (cli_mode == WIN_CLI_MODE_ERROR) {
        app_shutdown();
        return 1;
    }
    if (cli_mode == WIN_CLI_MODE_PRINT) {
        const int code = cli_print_direct(&cli.opts);
        app_shutdown();
        return code;
    }

    win_dark_init();
    win_elevate_set_theme_hook(win_dark_theme_window);
    bool system_dark = win_dark_system_is_dark();
    bool high_contrast = win_dark_high_contrast();
    {
        static const int backend[WIN_RENDER_AUTO + 1] = {
            BRD_RENDER_BACKEND_D2D,
            BRD_RENDER_BACKEND_D3D,
            BRD_RENDER_BACKEND_AUTO,
        };
        uint8_t rb = win_prefs_get()->renderer;
        brd_render_set_backend(rb <= WIN_RENDER_AUTO ? backend[rb]
                                                     : BRD_RENDER_BACKEND_AUTO);
    }
    win_ui_init(&g_ui, win_prefs_get(), system_dark, high_contrast);
    g_theme_stamp = g_ui.theme == WIN_THEME_SYSTEM ? win_theme_system_stamp()
                                                  : 0u;
    win_chrome_set(g_ui.theme == WIN_THEME_DARK && win_dark_capable());
    win_find_set_avoid_occlusion(win_prefs_get()->find_avoid_occlusion);
    win_find_set_services(&(WinFindServices){
        .pane               = main_pane_source,
        .dpi                = main_dpi_source,
        .instance           = main_instance_source,
        .prefs_load         = find_prefs_load,
        .prefs_save         = find_prefs_save,
        .dialog_buttons     = dlg_buttons,
    });
    LARGE_INTEGER pt0;
    QueryPerformanceCounter(&pt0);
#define PROF_TMARK(name)                                                  \
    do { if (win_log_prof())                                              \
             win_log(WIN_LOG_INFO, "prof: t+%7.0f ms %s",                 \
                     win_log_prof_ms(pt0), name); } while (0)

    INITCOMMONCONTROLSEX icc = {
        sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES
                     | ICC_LISTVIEW_CLASSES
    };
    InitCommonControlsEx(&icc);

    if (!register_main_class(inst)) {
        win_log(WIN_LOG_ERROR, "startup: window classes failed");
        app_shutdown();
        return 1;
    }
    if (!win_edit_register(inst)) {
        win_log(WIN_LOG_ERROR, "startup: edit control class failed");
        app_shutdown();
        return 1;
    }
    PROF_TMARK("classes");

    g_pool = flo_pool_create(512, win_vmem_ops());
    if (!g_pool) {
        win_log(WIN_LOG_ERROR, "startup: document pool failed");
        app_shutdown();
        return 1;
    }

    g_main = CreateWindowExW(0, MAIN_WND_CLASS, L"NoName - Bred4 " APP_VERSION,
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1000, 700,
        NULL, NULL, inst, NULL);
    if (!g_main) {
        win_log(WIN_LOG_ERROR, "startup: main window failed");
        app_shutdown();
        return 1;
    }
    g_inst = inst;
    g_marker = CreateWindowExW(0, DOC_MARKER_CLASS, L"", WS_CHILD,
                               0, 0, 0, 0, g_main, NULL, inst, NULL);
    if (!g_marker)
        win_log(WIN_LOG_ERROR, "marker: create failed");

    PROF_TMARK("main window");

    {
        HDC hdc = GetDC(g_main);
        g_dpi = (UINT)GetDeviceCaps(hdc, LOGPIXELSX);
        ReleaseDC(g_main, hdc);
    }
    g_toolbar = win_toolbar_create(g_main, inst, g_dpi);
    g_status  = win_statusbar_create(g_main, inst);
    if (!g_status)
        win_log(WIN_LOG_WARN, "startup: status bar create failed");
    if (!AddClipboardFormatListener(g_main))
        win_log(WIN_LOG_WARN, "clipboard: listener failed (err %lu)",
                GetLastError());
    if (!win_toast_init(g_main, inst))
        win_log(WIN_LOG_WARN, "startup: toast window unavailable");

    /* both panes exist from the start; the sibling only shows on
     * Ctrl+Divide */
    g_panes[0] = win_edit_create(g_main, inst);
    g_panes[1] = win_edit_create(g_main, inst);
    switch (win_panes_resolve(g_panes)) {
    case WIN_PANES_PROMOTED:
        win_log(WIN_LOG_WARN,
                "startup: pane 0 unavailable, pane 1 promoted");
        win_toast_show(L"Only one editor pane is available.");
        break;
    case WIN_PANES_NONE:
        win_log(WIN_LOG_ERROR, "startup: no editor pane");
        MessageBoxW(g_main, L"Bred4 could not create the editor window.",
                    L"Bred4", MB_OK | MB_ICONERROR);
        app_shutdown();
        return 1;
    case WIN_PANES_OK:
        break;
    }
    if (g_panes[0]) win_edit_set_pane_index(g_panes[0], 0);
    if (g_panes[1]) win_edit_set_pane_index(g_panes[1], 1);
    g_active_pane = g_panes[0];
#ifdef _DEBUG
    for (int i = 0; i < 2; i++)
        if (g_panes[i]) win_edit_set_crosshair(g_panes[i], true);
#endif
    win_ui_apply_all(&g_ui, g_panes, g_split_on);
    if (g_panes[1])
        ShowWindow(g_panes[1], g_split_on ? SW_SHOWNOACTIVATE : SW_HIDE);
    if (!win_find_init(g_main, inst))
        win_log(WIN_LOG_WARN, "startup: find widget unavailable");
    PROF_TMARK("edit (fonts, 2 panes)");

    build_menus(inst);
    PROF_TMARK("menu");

    win_dark_apply_chrome(g_main, g_toolbar, g_status, g_panes,
                          win_chrome_is_dark());
    win_find_apply_theme();
    win_toast_apply_theme();

    /* drops land on the main window or either pane */
    DragAcceptFiles(g_main, TRUE);
    DragAcceptFiles(g_panes[0], TRUE);
    DragAcceptFiles(g_panes[1], TRUE);

    SetTimer(g_main, EVICT_TIMER, EVICT_PERIOD_MS, evict_timer_proc);

    const WCHAR *cli_path = cli.opts.open_path;

    bool drop_child = false;
    int restored = 0;
    bool primary_restored = false;

    if (cli_path[0] && activate_existing(cli_path)) {
        win_log(WIN_LOG_INFO, "activate: exiting");
        app_shutdown();
        return 0;
    }

    WCHAR child_claim[MAX_PATH];
    const int child_state = win_recovery_child_file(child_claim);
    if (child_state < 0) {
        win_log(WIN_LOG_ERROR,
                "recovery: invalid claim in the environment, exiting");
        app_shutdown();
        return 0;
    }
    const bool child_mode = child_state > 0;
    drop_child = win_drop_child_mode();
    if (drop_child) win_log(WIN_LOG_INFO, "drop: child process");
    if (!child_mode && !drop_child) win_recovery_cleanup();

    if (child_mode) {
        WinRecoveryLoadStatus status = WIN_RECOVERY_LOAD_INVALID;
        if (recovery_install(child_claim, true, &status)) {
            recovery_unclaim_tracked();
            restored = 1;
            primary_restored = true;
        } else {
            recovery_quarantine_claim(child_claim, status);
            win_log(WIN_LOG_ERROR, "recovery: child restore failed: %ls",
                    child_claim);
            app_shutdown();
            return 0;
        }
    } else {
        WCHAR claim[MAX_PATH];
        if (cli_path[0]) {
            if (win_recovery_claim_next(cli_path, claim)) {
                WinRecoveryLoadStatus status = WIN_RECOVERY_LOAD_INVALID;
                if (recovery_install(claim, true, &status)) {
                    restored = 1;
                    primary_restored = true;
                } else {
                    recovery_quarantine_claim(claim, status);
                    doc_load_enc(cli_path, BRD_ENC_AUTO);
                }
            } else {
                doc_load_enc(cli_path, BRD_ENC_AUTO);
            }
        } else {
            /* the newest recovery becomes the primary window; a broken
             * one is quarantined and the next is tried, while a
             * pool-budget refusal stops the loop for a later launch */
            WinRecoveryRestoreOps ops = {
                .claim = startup_recovery_claim,
                .install = startup_recovery_install,
                .fail = startup_recovery_fail,
                .ud = NULL,
            };
            if (win_recovery_restore_loop(&ops)) {
                restored = 1;
                primary_restored = true;
            }
        }

        if (cli_path[0] && g_session.meta.path[0] && !drop_child)
            mru_touch_current();

        if (!g_session.doc) {
            /* no file at startup: an empty NoName document */
            BrdDoc *nd = brd_doc_new(g_pool);
            if (nd) {
                panes_detach_doc();
                win_session_install_new(&g_session, nd);
                panes_set_doc(g_session.doc);
                doc_ui_refresh();
            } else {
                win_log(WIN_LOG_ERROR, "startup: empty document create failed");
            }
        }

        /* one window per dirty document, silently; a spawn failure stops
         * the fan-out and leaves the rest of the .brd files for the next
         * launch instead of re-claiming them in a loop */
        if (!drop_child)
            restored += win_recovery_spawn_all(win_recovery_spawn);
        recovery_unclaim_tracked();
    }
    PROF_TMARK("autoload");

    UINT placement_show = 0;
    if (g_has_pending_placement)
        placement_show = g_pending_placement.showCmd;
    apply_pending_placement();

    RECT rc;
    GetClientRect(g_main, &rc);
    SendMessageW(g_main, WM_SIZE, SIZE_RESTORED,
                 MAKELPARAM(rc.right, rc.bottom));

    apply_pending_view();
    win_toolbar_refresh_clipboard();

    if (placement_show == SW_SHOWMINIMIZED
        || placement_show == SW_SHOWMAXIMIZED)
        ShowWindow(g_main, (int)placement_show);
    else
        ShowWindow(g_main, show);

    /* Recovery children insert themselves below the window that started
     * the fan-out (it stays on top). Drop children go to the bottom of
     * the z-order: their own ShowWindow races with the aimed window, and
     * the initiating window must stay visible. */
    if (child_mode) {
        HWND parent = find_main_window_for_pid(win_recovery_child_parent());
        if (!parent) {
            win_log(WIN_LOG_WARN, "z-order: recovery parent not found");
        } else if (!SetWindowPos(g_main, parent, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)) {
            win_log(WIN_LOG_WARN, "z-order: recovery insert failed (err %lu)",
                    GetLastError());
            SetWindowPos(g_main, HWND_BOTTOM, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    } else if (drop_child) {
        SetWindowPos(g_main, HWND_BOTTOM, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    UpdateWindow(g_main);
    win_update_startup(g_main);
    PROF_TMARK("shown");
#undef PROF_TMARK
    if (!child_mode) SetFocus(g_active_pane);
    recovery_toast(restored, primary_restored, child_mode);

    MSG msg;
    BOOL got;
    while ((got = GetMessageW(&msg, NULL, 0, 0)) > 0) {
        if (g_accel && TranslateAcceleratorW(g_main, g_accel, &msg))
            continue;
        if (win_print_dialog_message(&msg))
            continue;
        if (win_find_dialog_message(&msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    app_shutdown();
    if (got < 0) return 1;          /* GetMessage error: msg is undefined */
    return (int)msg.wParam;
}