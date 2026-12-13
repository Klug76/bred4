#include "win_lex_notice.h"
#include "core/lex/brd_lex.h"

WinLexNoticeKind win_lex_notice_check(WinLexNotice *n, const BrdDoc *doc)
{
    if (!n || !doc) return WIN_LEX_NOTICE_NONE;
    if (n->off_doc != doc->doc_id
        && brd_lex_off_reason(doc) == BRD_LEX_ATTACH_TOO_LARGE) {
        n->off_doc = doc->doc_id;
        return WIN_LEX_NOTICE_TOO_LARGE;
    }
    if (!brd_lex_scan_failed(doc)) n->fail_doc = 0;
    if (n->fail_doc != doc->doc_id && brd_lex_scan_failed(doc)) {
        n->fail_doc = doc->doc_id;
        return WIN_LEX_NOTICE_SCAN_LIMIT;
    }
    return WIN_LEX_NOTICE_NONE;
}

const WCHAR *win_lex_notice_text(WinLexNoticeKind kind)
{
    switch (kind) {
    case WIN_LEX_NOTICE_TOO_LARGE:
        return L"Syntax highlighting is off: the document is larger than "
               L"16 MB.";
    case WIN_LEX_NOTICE_SCAN_LIMIT:
        return L"Syntax highlighting hit its limit; using the approximate "
               L"highlighter.";
    default:
        return NULL;
    }
}
