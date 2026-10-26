#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "brd_doc.h"

/*
 * brd_save.h — document -> raw bytes for faithful save.
 *
 * Every line — clean or active — is internal bytes (the load already
 * decoded the file), so save is one walk: real codepoints re-encode
 * into the target, escapes restore the undecodable bytes of the source
 * encoding byte-exactly, real codepoints the target cannot represent
 * become '?' (counted in stats — the save layer toasts them). Per-line
 * EOLs ride along; eol_override replaces the terminators. Buffer is
 * malloc'd, owned by the caller.
 */

typedef struct {
    BrdEncoding encoding;      /* target encoding                      */
    BrdEol      eol_override;  /* BRD_EOL_NONE = keep each line's own  */
    bool        bom;           /* write UTF-8/UTF-16 BOM               */
} BrdSaveOpts;

typedef struct {
    int  unrepr_count;         /* real characters replaced with '?'    */
    int  unrepr_row0;          /* first row bearing a replacement, -1  */
    bool has_escapes;          /* escapes present (old-encoding block) */
} BrdSaveStats;

uint8_t *brd_doc_serialize(const BrdDoc *doc, const BrdSaveOpts *opts,
                           size_t *out_len, BrdSaveStats *stats);

/* True when any line carries a byte escape (an undecodable byte of the
 * source encoding). A cheap read-only scan — the Save As escape rule
 * needs only this bit, not a full serialization. */
bool brd_doc_has_escapes(const BrdDoc *doc);