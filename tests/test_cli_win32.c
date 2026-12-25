/*
 * tests/test_cli_win32.c — command-line grammar (win_cli).
 *
 * Pure parsing: no windows, no prefs, no log. Print commands are strict
 * (any issue aborts the headless print); editor launches keep the
 * warning-only behavior.
 */

#include "platform/win32/win_cli.h"
#include "core/brd_file.h"
#include "utest.h"
#include <wchar.h>

static WinCliParse parse_args(WCHAR **argv, int argc)
{
    WinCliParse p;
    win_cli_parse(argc, argv, &p);
    return p;
}

static int has_issue(const WinCliParse *p, WinCliIssueKind kind)
{
    for (int i = 0; i < p->issue_count; i++)
        if (p->issues[i].kind == kind) return 1;
    return 0;
}

static int path_is(const WCHAR *path, const WCHAR *want)
{
    return wcscmp(path, want) == 0;
}

UTEST(Cli, Defaults)
{
    WCHAR *argv[] = { L"bred4" };
    WinCliParse p = parse_args(argv, 1);
    ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_EDITOR);
    ASSERT_TRUE(!p.fatal);
    ASSERT_EQ(0, p.issue_count);
    ASSERT_TRUE(p.opts.open_path[0] == 0);
    ASSERT_TRUE(p.opts.print_path[0] == 0);
    ASSERT_TRUE(p.opts.printer[0] == 0);
    ASSERT_TRUE(p.opts.out[0] == 0);
    ASSERT_TRUE(!p.opts.has_pages);
    ASSERT_EQ(-1, p.opts.syntax_colors);
    ASSERT_EQ(-1, p.opts.nums);
    ASSERT_EQ(-1, p.opts.margin_x_mm);
    ASSERT_EQ(-1, p.opts.margin_y_mm);
    ASSERT_EQ(BRD_ENC_AUTO, p.opts.encoding);
}

UTEST(Cli, PositionalFile)
{
    WCHAR *argv[] = { L"bred4", L"notes.txt" };
    WinCliParse p = parse_args(argv, 2);
    ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_EDITOR);
    ASSERT_TRUE(!p.fatal);
    ASSERT_EQ(0, p.issue_count);
    ASSERT_TRUE(path_is(p.opts.open_path, L"notes.txt"));
}

UTEST(Cli, PrintCommand)
{
    WCHAR *argv[] = { L"bred4", L"--print", L"a.txt",
                      L"--printer", L"MS Print to PDF" };
    WinCliParse p = parse_args(argv, 5);
    ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_PRINT);
    ASSERT_TRUE(!p.fatal);
    ASSERT_EQ(0, p.issue_count);
    ASSERT_TRUE(path_is(p.opts.print_path, L"a.txt"));
    ASSERT_TRUE(path_is(p.opts.printer, L"MS Print to PDF"));
    ASSERT_TRUE(p.opts.open_path[0] == 0);
}

UTEST(Cli, PrintRequiresPrinter)
{
    WCHAR *argv[] = { L"bred4", L"--print", L"a.txt" };
    WinCliParse p = parse_args(argv, 3);
    ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
    ASSERT_TRUE(p.fatal);
    ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_PRINT_WITHOUT_PRINTER));
}

UTEST(Cli, PrintOptionWithoutPrint)
{
    {
        WCHAR *argv[] = { L"bred4", L"--syntax-colors" };
        WinCliParse p = parse_args(argv, 2);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_OPTION_WITHOUT_PRINT));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--printer", L"p" };
        WinCliParse p = parse_args(argv, 3);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_OPTION_WITHOUT_PRINT));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--out", L"o.pdf" };
        WinCliParse p = parse_args(argv, 3);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_OPTION_WITHOUT_PRINT));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--pages", L"1-2" };
        WinCliParse p = parse_args(argv, 3);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_OPTION_WITHOUT_PRINT));
    }
}

UTEST(Cli, MissingValues)
{
    {
        WCHAR *argv[] = { L"bred4", L"--print" };
        WinCliParse p = parse_args(argv, 2);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_MISSING_VALUE));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"--printer", L"p" };
        WinCliParse p = parse_args(argv, 4);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_MISSING_VALUE));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer" };
        WinCliParse p = parse_args(argv, 4);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_MISSING_VALUE));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"", L"--printer", L"p" };
        WinCliParse p = parse_args(argv, 5);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_MISSING_VALUE));
    }
}

UTEST(Cli, StyleFlags)
{
    WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                      L"--syntax-colors", L"--page-numbers" };
    WinCliParse p = parse_args(argv, 7);
    ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_PRINT);
    ASSERT_EQ(1, p.opts.syntax_colors);
    ASSERT_EQ(1, p.opts.nums);

    WCHAR *off[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                     L"--no-syntax-colors", L"--no-page-numbers" };
    WinCliParse q = parse_args(off, 7);
    ASSERT_TRUE(win_cli_mode(&q) == WIN_CLI_MODE_PRINT);
    ASSERT_EQ(0, q.opts.syntax_colors);
    ASSERT_EQ(0, q.opts.nums);

    WCHAR *last[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                      L"--syntax-colors", L"--no-syntax-colors" };
    WinCliParse r = parse_args(last, 7);
    ASSERT_TRUE(win_cli_mode(&r) == WIN_CLI_MODE_PRINT);
    ASSERT_EQ(0, r.opts.syntax_colors);
}

UTEST(Cli, MarginFlags)
{
    WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                      L"--margin-x-mm", L"20", L"--margin-y-mm", L"0" };
    WinCliParse p = parse_args(argv, 9);
    ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_PRINT);
    ASSERT_TRUE(!p.fatal);
    ASSERT_EQ(20, p.opts.margin_x_mm);
    ASSERT_EQ(0, p.opts.margin_y_mm);

    /* last one wins, flags are case-insensitive */
    WCHAR *last[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                      L"--margin-x-mm", L"5", L"--MARGIN-X-MM", L"40" };
    WinCliParse q = parse_args(last, 9);
    ASSERT_TRUE(!q.fatal);
    ASSERT_EQ(40, q.opts.margin_x_mm);
    ASSERT_EQ(-1, q.opts.margin_y_mm);   /* not given: prefs */
}

UTEST(Cli, BadMargins)
{
    WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                      L"--margin-x-mm", L"51" };
    WinCliParse p = parse_args(argv, 7);
    ASSERT_TRUE(p.fatal);
    ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_BAD_MARGIN));

    WCHAR *text[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                      L"--margin-y-mm", L"abc" };
    WinCliParse q = parse_args(text, 7);
    ASSERT_TRUE(q.fatal);
    ASSERT_TRUE(has_issue(&q, WIN_CLI_ISSUE_BAD_MARGIN));

    /* a leading '-' is read as a missing value, not a bad margin */
    WCHAR *neg[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                     L"--margin-x-mm", L"-1" };
    WinCliParse r = parse_args(neg, 7);
    ASSERT_TRUE(r.fatal);
    ASSERT_TRUE(has_issue(&r, WIN_CLI_ISSUE_MISSING_VALUE));
}

UTEST(Cli, MarginsWithoutPrint)
{
    WCHAR *argv[] = { L"bred4", L"--margin-x-mm", L"20" };
    WinCliParse p = parse_args(argv, 3);
    ASSERT_TRUE(p.fatal);
    ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_OPTION_WITHOUT_PRINT));
}

UTEST(Cli, EncodingFlag)
{
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--encoding", L"utf-8" };
        WinCliParse p = parse_args(argv, 7);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_PRINT);
        ASSERT_EQ(BRD_ENC_UTF8, p.opts.encoding);
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--encoding", L"Windows_1251" };
        WinCliParse p = parse_args(argv, 7);
        ASSERT_EQ(BRD_ENC_CP1251, p.opts.encoding);
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--encoding", L"CP866" };
        WinCliParse p = parse_args(argv, 7);
        ASSERT_EQ(BRD_ENC_CP866, p.opts.encoding);
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--encoding", L"utf16le" };
        WinCliParse p = parse_args(argv, 7);
        ASSERT_EQ(BRD_ENC_UTF16_LE, p.opts.encoding);
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--encoding", L"auto" };
        WinCliParse p = parse_args(argv, 7);
        ASSERT_EQ(BRD_ENC_AUTO, p.opts.encoding);
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--encoding", L"klingon" };
        WinCliParse p = parse_args(argv, 7);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_BAD_ENCODING));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--encoding" };
        WinCliParse p = parse_args(argv, 6);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_MISSING_VALUE));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--encoding", L"utf-8" };
        WinCliParse p = parse_args(argv, 3);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_OPTION_WITHOUT_PRINT));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--encoding", L"utf8", L"--encoding", L"cp1251" };
        WinCliParse p = parse_args(argv, 9);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_PRINT);
        ASSERT_EQ(BRD_ENC_CP1251, p.opts.encoding);
    }
}

UTEST(Cli, RemovedPrintExit)
{
    {
        WCHAR *argv[] = { L"bred4", L"--print-exit" };
        WinCliParse p = parse_args(argv, 2);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_EDITOR);
        ASSERT_TRUE(!p.fatal);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_UNKNOWN_FLAG));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print-exit", L"a.txt" };
        WinCliParse p = parse_args(argv, 3);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_EDITOR);
        ASSERT_TRUE(path_is(p.opts.open_path, L"a.txt"));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--print-exit" };
        WinCliParse p = parse_args(argv, 6);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_UNKNOWN_FLAG));
    }
}

UTEST(Cli, UnknownFlag)
{
    WCHAR *argv[] = { L"bred4", L"--nope", L"a.txt" };
    WinCliParse p = parse_args(argv, 3);
    ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_EDITOR);
    ASSERT_TRUE(!p.fatal);
    ASSERT_TRUE(path_is(p.opts.open_path, L"a.txt"));
    ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_UNKNOWN_FLAG));

    WCHAR *single[] = { L"bred4", L"-x" };
    WinCliParse q = parse_args(single, 2);
    ASSERT_TRUE(win_cli_mode(&q) == WIN_CLI_MODE_EDITOR);
    ASSERT_TRUE(has_issue(&q, WIN_CLI_ISSUE_UNKNOWN_FLAG));

    WCHAR *bad[] = { L"bred4", L"--print", L"a", L"--printer", L"p", L"-x" };
    WinCliParse r = parse_args(bad, 6);
    ASSERT_TRUE(win_cli_mode(&r) == WIN_CLI_MODE_ERROR);
    ASSERT_TRUE(has_issue(&r, WIN_CLI_ISSUE_UNKNOWN_FLAG));
}

UTEST(Cli, PagesGrammar)
{
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--pages", L"2-5" };
        WinCliParse p = parse_args(argv, 7);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_PRINT);
        ASSERT_TRUE(p.opts.has_pages);
        ASSERT_EQ(2u, p.opts.pages_first);
        ASSERT_EQ(5u, p.opts.pages_last);
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--pages", L"7" };
        WinCliParse p = parse_args(argv, 7);
        ASSERT_TRUE(p.opts.has_pages);
        ASSERT_EQ(7u, p.opts.pages_first);
        ASSERT_EQ(7u, p.opts.pages_last);
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--pages", L"2-" };
        WinCliParse p = parse_args(argv, 7);
        ASSERT_TRUE(p.opts.has_pages);
        ASSERT_EQ(2u, p.opts.pages_first);
        ASSERT_EQ(UINT32_MAX, p.opts.pages_last);
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--pages", L"1-4294967295" };
        WinCliParse p = parse_args(argv, 7);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_PRINT);
        ASSERT_TRUE(p.opts.has_pages);
        ASSERT_EQ(UINT32_MAX, p.opts.pages_last);
    }
}

UTEST(Cli, BadPages)
{
    static const WCHAR *bad[] = {
        L"0", L"0-5", L"5-3", L"5-0", L"abc", L"1--2", L"2-5-7",
        L"4294967296", L"99999999999-2",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--pages", (WCHAR *)bad[i] };
        WinCliParse p = parse_args(argv, 7);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(p.fatal);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_BAD_PAGES));
        ASSERT_TRUE(!p.opts.has_pages);
    }
}

UTEST(Cli, PagesAndOutWithoutPrinter)
{
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--pages", L"1-2" };
        WinCliParse p = parse_args(argv, 5);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_PAGES_WITHOUT_PRINTER));
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_PRINT_WITHOUT_PRINTER));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--out", L"o.pdf" };
        WinCliParse p = parse_args(argv, 5);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_OUT_WITHOUT_PRINTER));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--out", L"o.pdf" };
        WinCliParse p = parse_args(argv, 7);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_PRINT);
        ASSERT_TRUE(path_is(p.opts.out, L"o.pdf"));
    }
}

UTEST(Cli, ExtraPositional)
{
    {
        WCHAR *argv[] = { L"bred4", L"f.txt", L"g.txt" };
        WinCliParse p = parse_args(argv, 3);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_EDITOR);
        ASSERT_TRUE(!p.fatal);
        ASSERT_TRUE(path_is(p.opts.open_path, L"f.txt"));
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_EXTRA_ARG));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"g.txt" };
        WinCliParse p = parse_args(argv, 6);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_EXTRA_ARG));
    }
    {
        WCHAR *argv[] = { L"bred4", L"f.txt", L"--print", L"a",
                          L"--printer", L"p" };
        WinCliParse p = parse_args(argv, 6);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_EXTRA_ARG));
    }
}

UTEST(Cli, Terminator)
{
    {
        WCHAR *argv[] = { L"bred4", L"--", L"--syntax-colors" };
        WinCliParse p = parse_args(argv, 3);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_EDITOR);
        ASSERT_TRUE(path_is(p.opts.open_path, L"--syntax-colors"));
        ASSERT_EQ(-1, p.opts.syntax_colors);
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--printer", L"p",
                          L"--", L"--syntax-colors" };
        WinCliParse p = parse_args(argv, 7);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_EXTRA_ARG));
    }
}

UTEST(Cli, ValueTooLong)
{
    WCHAR long_path[MAX_PATH + 8];
    for (size_t i = 0; i < sizeof long_path / sizeof long_path[0] - 1; i++)
        long_path[i] = L'a';
    long_path[sizeof long_path / sizeof long_path[0] - 1] = 0;

    {
        WCHAR *argv[] = { L"bred4", long_path };
        WinCliParse p = parse_args(argv, 2);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_EDITOR);
        ASSERT_TRUE(!p.fatal);
        ASSERT_TRUE(p.opts.open_path[0] == 0);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_VALUE_TOO_LONG));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", long_path,
                          L"--printer", L"p" };
        WinCliParse p = parse_args(argv, 5);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_VALUE_TOO_LONG));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--print", L"a",
                          L"--printer", long_path };
        WinCliParse p = parse_args(argv, 5);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_VALUE_TOO_LONG));
    }
}

UTEST(Cli, LastWins)
{
    WCHAR *argv[] = { L"bred4", L"--print", L"a", L"--print", L"b",
                      L"--printer", L"one", L"--printer", L"two",
                      L"--pages", L"1-2", L"--pages", L"3" };
    WinCliParse p = parse_args(argv, 13);
    ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_PRINT);
    ASSERT_TRUE(path_is(p.opts.print_path, L"b"));
    ASSERT_TRUE(path_is(p.opts.printer, L"two"));
    ASSERT_TRUE(p.opts.has_pages);
    ASSERT_EQ(3u, p.opts.pages_first);
    ASSERT_EQ(3u, p.opts.pages_last);
}

UTEST(Cli, CaseInsensitive)
{
    WCHAR *argv[] = { L"bred4", L"--PRINT", L"a", L"--Printer", L"p",
                      L"--SYNTAX-COLORS", L"--PAGE-NUMBERS", L"--PAGES",
                      L"2" };
    WinCliParse p = parse_args(argv, 9);
    ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_PRINT);
    ASSERT_TRUE(path_is(p.opts.print_path, L"a"));
    ASSERT_TRUE(path_is(p.opts.printer, L"p"));
    ASSERT_EQ(1, p.opts.syntax_colors);
    ASSERT_EQ(1, p.opts.nums);
    ASSERT_EQ(2u, p.opts.pages_first);
}

UTEST(Cli, ElevatedSave)
{
    {
        WCHAR *argv[] = { L"bred4", L"--elevated-save",
                          L"\\\\.\\pipe\\bred4-elevate-test" };
        WinCliParse p = parse_args(argv, 3);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ELEVATED_SAVE);
        ASSERT_TRUE(!p.fatal);
        ASSERT_EQ(0, p.issue_count);
        ASSERT_TRUE(p.elevated_seen);
        ASSERT_TRUE(path_is(p.opts.elevated_pipe,
                            L"\\\\.\\pipe\\bred4-elevate-test"));
        ASSERT_TRUE(p.opts.open_path[0] == 0);
    }
    {
        WCHAR *argv[] = { L"bred4", L"--elevated-save" };
        WinCliParse p = parse_args(argv, 2);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(p.fatal);
        ASSERT_TRUE(p.elevated_seen);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_MISSING_VALUE));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--elevated-save",
                          L"C:\\Windows\\Temp\\not-a-pipe" };
        WinCliParse p = parse_args(argv, 3);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(p.fatal);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_BAD_ELEVATED));
        ASSERT_TRUE(p.opts.elevated_pipe[0] == 0);
    }
    {
        WCHAR *argv[] = { L"bred4", L"--elevated-save", L"\\\\.\\pipe\\x",
                          L"file.txt" };
        WinCliParse p = parse_args(argv, 4);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(p.fatal);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_ELEVATED_MIXED));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--elevated-save", L"\\\\.\\pipe\\x",
                          L"--print", L"a", L"--printer", L"p" };
        WinCliParse p = parse_args(argv, 7);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(p.fatal);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_ELEVATED_MIXED));
    }
    {
        WCHAR *argv[] = { L"bred4", L"--elevated-save", L"\\\\.\\pipe\\x",
                          L"--elevated-save", L"\\\\.\\pipe\\y" };
        WinCliParse p = parse_args(argv, 5);
        ASSERT_TRUE(win_cli_mode(&p) == WIN_CLI_MODE_ERROR);
        ASSERT_TRUE(p.fatal);
        ASSERT_TRUE(has_issue(&p, WIN_CLI_ISSUE_ELEVATED_MIXED));
    }
}

UTEST_MAIN();
