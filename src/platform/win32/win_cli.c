#include "win_cli.h"
#include <string.h>
#include <wchar.h>

static bool flag_is(const WCHAR *tok, const WCHAR *name)
{
    return _wcsicmp(tok, name) == 0;
}

static void push_issue(WinCliParse *p, WinCliIssueKind kind, const WCHAR *arg)
{
    if (p->issue_count >= WIN_CLI_ISSUE_MAX) return;
    WinCliIssue *issue = &p->issues[p->issue_count++];
    issue->kind = kind;
    issue->arg = arg;
}

static void copy_path(WCHAR dst[MAX_PATH], const WCHAR *src, WinCliParse *p)
{
    const size_t len = wcslen(src);
    if (len >= MAX_PATH) {
        push_issue(p, WIN_CLI_ISSUE_VALUE_TOO_LONG, src);
        return;
    }
    wmemcpy(dst, src, len + 1);
}

/* A separate token: present, non-empty and not another flag. */
static bool take_value(int argc, WCHAR *const *argv, int *i,
                       const WCHAR **value)
{
    const int next = *i + 1;
    if (next >= argc) return false;
    const WCHAR *v = argv[next];
    if (!v || !v[0] || v[0] == L'-') return false;
    *i = next;
    *value = v;
    return true;
}

/* "A", "A-B" or "A-"; A >= 1, B >= A and B >= 1. */
static bool parse_pages(const WCHAR *s, uint32_t *first, uint32_t *last)
{
    const WCHAR *p = s;
    uint32_t a = 0;
    if (*p < L'0' || *p > L'9') return false;
    while (*p >= L'0' && *p <= L'9') {
        const uint32_t d = (uint32_t)(*p - L'0');
        if (a > (UINT32_MAX - d) / 10u) return false;
        a = a * 10u + d;
        p++;
    }
    if (a == 0) return false;
    if (*p == 0) {
        *first = a;
        *last = a;
        return true;
    }
    if (*p != L'-') return false;
    p++;
    if (*p == 0) {
        *first = a;
        *last = UINT32_MAX;
        return true;
    }
    uint32_t b = 0;
    while (*p >= L'0' && *p <= L'9') {
        const uint32_t d = (uint32_t)(*p - L'0');
        if (b > (UINT32_MAX - d) / 10u) return false;
        b = b * 10u + d;
        p++;
    }
    if (*p != 0 || b == 0 || b < a) return false;
    *first = a;
    *last = b;
    return true;
}

void win_cli_parse(int argc, WCHAR *const *argv, WinCliParse *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->opts.bw = -1;
    out->opts.nums = -1;

    bool end_flags = false;
    bool print_seen = false;
    bool printer_seen = false;
    bool out_seen = false;
    bool pages_seen = false;
    bool style_seen = false;
    bool open_seen = false;
    const WCHAR *first_print_opt = NULL;
    const WCHAR *open_arg = NULL;

    for (int i = 1; i < argc; i++) {
        const WCHAR *tok = argv[i];
        if (!tok) continue;
        if (!end_flags && wcscmp(tok, L"--") == 0) {
            end_flags = true;
            continue;
        }
        if (!end_flags && tok[0] == L'-') {
            if (flag_is(tok, L"--print")) {
                print_seen = true;
                if (!first_print_opt) first_print_opt = tok;
                const WCHAR *v = NULL;
                if (!take_value(argc, argv, &i, &v))
                    push_issue(out, WIN_CLI_ISSUE_MISSING_VALUE, tok);
                else
                    copy_path(out->opts.print_path, v, out);
            } else if (flag_is(tok, L"--printer")) {
                printer_seen = true;
                if (!first_print_opt) first_print_opt = tok;
                const WCHAR *v = NULL;
                if (!take_value(argc, argv, &i, &v))
                    push_issue(out, WIN_CLI_ISSUE_MISSING_VALUE, tok);
                else
                    copy_path(out->opts.printer, v, out);
            } else if (flag_is(tok, L"--out")) {
                out_seen = true;
                if (!first_print_opt) first_print_opt = tok;
                const WCHAR *v = NULL;
                if (!take_value(argc, argv, &i, &v))
                    push_issue(out, WIN_CLI_ISSUE_MISSING_VALUE, tok);
                else
                    copy_path(out->opts.out, v, out);
            } else if (flag_is(tok, L"--pages")) {
                pages_seen = true;
                if (!first_print_opt) first_print_opt = tok;
                out->opts.has_pages = false;
                const WCHAR *v = NULL;
                if (!take_value(argc, argv, &i, &v)) {
                    push_issue(out, WIN_CLI_ISSUE_MISSING_VALUE, tok);
                } else {
                    uint32_t first = 0, last = 0;
                    if (parse_pages(v, &first, &last)) {
                        out->opts.has_pages = true;
                        out->opts.pages_first = first;
                        out->opts.pages_last = last;
                    } else {
                        push_issue(out, WIN_CLI_ISSUE_BAD_PAGES, v);
                    }
                }
            } else if (flag_is(tok, L"--bw")) {
                style_seen = true;
                if (!first_print_opt) first_print_opt = tok;
                out->opts.bw = 1;
            } else if (flag_is(tok, L"--no-bw")) {
                style_seen = true;
                if (!first_print_opt) first_print_opt = tok;
                out->opts.bw = 0;
            } else if (flag_is(tok, L"--page-numbers")) {
                style_seen = true;
                if (!first_print_opt) first_print_opt = tok;
                out->opts.nums = 1;
            } else if (flag_is(tok, L"--no-page-numbers")) {
                style_seen = true;
                if (!first_print_opt) first_print_opt = tok;
                out->opts.nums = 0;
            } else {
                push_issue(out, WIN_CLI_ISSUE_UNKNOWN_FLAG, tok);
            }
            continue;
        }
        if (!open_seen) {
            open_seen = true;
            open_arg = tok;
            copy_path(out->opts.open_path, tok, out);
        } else {
            push_issue(out, WIN_CLI_ISSUE_EXTRA_ARG, tok);
        }
    }

    const bool print_ctx = print_seen || printer_seen || out_seen
                        || pages_seen || style_seen;
    if (!print_ctx) return;   /* editor mode: issues stay warnings */

    if (!print_seen)
        push_issue(out, WIN_CLI_ISSUE_OPTION_WITHOUT_PRINT,
                   first_print_opt ? first_print_opt : L"--print");
    if (print_seen && !printer_seen)
        push_issue(out, WIN_CLI_ISSUE_PRINT_WITHOUT_PRINTER, NULL);
    if (out_seen && !printer_seen)
        push_issue(out, WIN_CLI_ISSUE_OUT_WITHOUT_PRINTER, NULL);
    if (pages_seen && !printer_seen)
        push_issue(out, WIN_CLI_ISSUE_PAGES_WITHOUT_PRINTER, NULL);
    if (open_seen)
        push_issue(out, WIN_CLI_ISSUE_EXTRA_ARG, open_arg);

    out->fatal = out->issue_count > 0;
}

WinCliMode win_cli_mode(const WinCliParse *p)
{
    if (!p || p->fatal) return WIN_CLI_MODE_ERROR;
    return p->opts.print_path[0] ? WIN_CLI_MODE_PRINT : WIN_CLI_MODE_EDITOR;
}
