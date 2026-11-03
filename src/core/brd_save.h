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
 * into the target, real codepoints the target cannot represent become
 * '?' (counted in stats — the save layer toasts them). Escapes restore
 * the undecodable bytes of the source encoding byte-exactly when the
 * target is that same encoding; any other target turns them into '?'
 * (also counted). Per-line EOLs ride along; eol_override replaces the
 * terminators. Buffer is malloc'd, owned by the caller.
 */

typedef struct {
    BrdEncoding encoding;      /* target encoding                      */
    BrdEol      eol_override;  /* BRD_EOL_NONE = keep each line's own  */
    bool        bom;           /* write UTF-8/UTF-16 BOM               */
} BrdSaveOpts;

typedef struct {
    int  unrepr_count;         /* real characters replaced with '?'    */
    int  unrepr_row0;          /* first row bearing a replacement, -1  */
    bool has_escapes;          /* escapes written raw (same encoding)  */
    bool odd_tail_shifted;     /* raw escape no longer UTF-16-aligned  */
    int  escape_count;         /* escapes replaced with '?'            */
} BrdSaveStats;

uint8_t *brd_doc_serialize(const BrdDoc *doc, const BrdSaveOpts *opts,
                           size_t *out_len, BrdSaveStats *stats);

/* Raw-file offsets of a document point under `opts`: the caret byte and
 * the start of its line, both absolute (BOM included). Mirrors emit_line. */
typedef struct {
    size_t caret;
    size_t line;
} BrdSourceOffsets;

bool brd_doc_source_offsets(const BrdDoc *doc, const BrdSaveOpts *opts,
                            int row, uint32_t col, BrdSourceOffsets *out);