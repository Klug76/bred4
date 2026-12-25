#pragma once
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * win_cli.h — command-line parsing for the Windows frontend. Pure C:
 * no window, no prefs, no logging; the caller logs the returned issues.
 *
 * The CLI print surface is headless only: --print <file> requires
 * --printer <name>, the process prints directly and exits. The system
 * print UI is reachable from the editor menu only.
 */

#define WIN_CLI_ISSUE_MAX 16

typedef enum {
    WIN_CLI_MODE_EDITOR = 0,
    WIN_CLI_MODE_PRINT,
    WIN_CLI_MODE_ELEVATED_SAVE,
    WIN_CLI_MODE_ERROR,
} WinCliMode;

typedef struct {
    WCHAR    open_path[MAX_PATH];    /* first positional argument        */
    WCHAR    print_path[MAX_PATH];   /* --print                          */
    WCHAR    printer[MAX_PATH];      /* --printer                        */
    WCHAR    out[MAX_PATH];          /* --out                            */
    WCHAR    elevated_pipe[MAX_PATH];/* hidden --elevated-save <pipe>    */
    bool     has_pages;              /* --pages A | A-B | A-             */
    uint32_t pages_first;
    uint32_t pages_last;
    int      syntax_colors;          /* -1 unset, 0 off, 1 on            */
    int      nums;                   /* -1 unset, 0 off, 1 on            */
    int      margin_x_mm;            /* -1 unset, else 0..50             */
    int      margin_y_mm;            /* -1 unset, else 0..50             */
    int      encoding;               /* BRD_ENC_AUTO or BrdEncoding      */
} WinCliOptions;

typedef enum {
    WIN_CLI_ISSUE_UNKNOWN_FLAG,
    WIN_CLI_ISSUE_EXTRA_ARG,
    WIN_CLI_ISSUE_MISSING_VALUE,
    WIN_CLI_ISSUE_BAD_PAGES,
    WIN_CLI_ISSUE_BAD_MARGIN,
    WIN_CLI_ISSUE_BAD_ENCODING,
    WIN_CLI_ISSUE_VALUE_TOO_LONG,
    WIN_CLI_ISSUE_PRINT_WITHOUT_PRINTER,
    WIN_CLI_ISSUE_OUT_WITHOUT_PRINTER,
    WIN_CLI_ISSUE_PAGES_WITHOUT_PRINTER,
    WIN_CLI_ISSUE_OPTION_WITHOUT_PRINT,
    WIN_CLI_ISSUE_ELEVATED_MIXED,
    WIN_CLI_ISSUE_BAD_ELEVATED,
} WinCliIssueKind;

typedef struct {
    WinCliIssueKind kind;
    const WCHAR    *arg;             /* argv token; NULL when not useful */
} WinCliIssue;

typedef struct {
    WinCliOptions opts;
    WinCliIssue   issues[WIN_CLI_ISSUE_MAX];
    int           issue_count;
    bool          fatal;             /* print command cannot run         */
    bool          elevated_seen;     /* hidden child flag was present    */
} WinCliParse;

/* Parses argv[1..argc). Initializes `out` completely. `argc`/`argv` match
 * CommandLineToArgvW (argv[0] is the program name). */
void win_cli_parse(int argc, WCHAR *const *argv, WinCliParse *out);

/* ERROR when parsing found a print-command problem, PRINT when
 * print_path is set, EDITOR otherwise. */
WinCliMode win_cli_mode(const WinCliParse *p);
