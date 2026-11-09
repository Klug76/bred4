#pragma once

#include <windows.h>
#include "core/brd_doc.h"

/* Lex availability notices: the size cap and the scanner limit each
 * deserve one toast per document, not one per repaint. The latch state
 * lives with the caller. */

typedef struct {
    uint32_t off_doc;
    uint32_t fail_doc;
} WinLexNotice;

typedef enum {
    WIN_LEX_NOTICE_NONE = 0,
    WIN_LEX_NOTICE_TOO_LARGE,
    WIN_LEX_NOTICE_SCAN_LIMIT,
} WinLexNoticeKind;

WinLexNoticeKind win_lex_notice_check(WinLexNotice *n, const BrdDoc *doc);
const WCHAR *win_lex_notice_text(WinLexNoticeKind kind);
