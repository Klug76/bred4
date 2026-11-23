#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>
#include "brd_oom.h"
#include "brd_snapshot.h"

/* Header: magic/version/line_count/body_len + source encoding flags and
 * the load-time escape diagnostics. */
#define SNAP_HEADER_SIZE  32u
#define SNAP_LINE_SIZE    8u

static uint8_t *put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(v >> 8);
    return p + 2;
}

static uint8_t *put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)(v >> 24);
    return p + 4;
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

/* Line length without flattening an active line: snapshot needs the size
 * up front to allocate its body, and a flatten per line would double the
 * work on long lines. */
static uint32_t doc_line_len_fast(BrdDoc *doc, int row)
{
    BrdLine *line = brd_doc_line(doc, row);
    if (line->flags & BRD_LF_ACTIVE)
        return line->gap ? brd_gap_len(line->gap) : 0;
    return line->text_len;
}

uint8_t *brd_doc_snapshot(BrdDoc *doc, size_t *out_len)
{
    if (out_len) *out_len = 0;
    if (!doc || doc->line_count < 1) return NULL;
    brd_doc_verify(doc, "snapshot");

    uint64_t body_len = 0;
    for (int i = 0; i < doc->line_count; i++) {
        body_len += doc_line_len_fast(doc, i);
        if (body_len > UINT32_MAX) return NULL;
    }

    uint64_t index_size = (uint64_t)SNAP_HEADER_SIZE
                        + (uint64_t)doc->line_count * SNAP_LINE_SIZE;
    if (index_size > SIZE_MAX || (uint64_t)body_len > SIZE_MAX - index_size)
        return NULL;

    size_t total = (size_t)index_size + (size_t)body_len;
    uint8_t *out = (uint8_t *)malloc(total ? total : 1);
    if (!out) {
        brd_oom_report("malloc", "brd_snapshot.write", total, NULL);
        return NULL;
    }

    BrdFile *src = doc->file;
    uint8_t *p = out;
    p = put_u32(p, BRD_SNAPSHOT_MAGIC);
    p = put_u16(p, BRD_SNAPSHOT_VERSION);
    p = put_u16(p, 0);
    p = put_u32(p, (uint32_t)doc->line_count);
    p = put_u32(p, (uint32_t)body_len);
    *p++ = (uint8_t)(src ? src->encoding : BRD_ENC_UTF8);
    *p++ = src ? src->bom_len : 0;
    *p++ = (src && src->is_binary) ? 1 : 0;
    *p++ = (uint8_t)doc->paste_eol;
    *p++ = doc->is_mixed_eol ? 1 : 0;
    *p++ = (src && src->odd_tail) ? 1 : 0;
    p = put_u32(p, doc->escape_count);
    *p++ = 0;
    *p++ = 0;
    *p++ = 0;
    *p++ = 0;
    *p++ = 0;
    *p++ = 0;

    uint8_t *idx = out + SNAP_HEADER_SIZE;
    uint8_t *body = out + (size_t)index_size;
    size_t off = 0;
    for (int i = 0; i < doc->line_count; i++) {
        uint32_t expected = doc_line_len_fast(doc, i);
        uint8_t eol = brd_doc_line(doc, i)->eol;
        BrdLineBytes b = brd_doc_line_bytes(doc, i);

        /* A scratch allocation failure inside line_bytes shows up as a
         * short/flat view; the snapshot must not contain a silent hole. */
        if (b.len != expected || (b.len && !b.ptr)) {
            free(out);
            return NULL;
        }

        idx = put_u32(idx, b.len);
        *idx++ = eol;
        *idx++ = 0;
        *idx++ = 0;
        *idx++ = 0;
        if (b.len) memcpy(body + off, b.ptr, b.len);
        off += b.len;
    }

    if (out_len) *out_len = total;
    return out;
}

uint32_t brd_snapshot_line_count(const uint8_t *buf, size_t len)
{
    if (!buf || len < SNAP_HEADER_SIZE) return 0;
    if (get_u32(buf) != BRD_SNAPSHOT_MAGIC) return 0;
    if (get_u16(buf + 4) != BRD_SNAPSHOT_VERSION) return 0;
    return get_u32(buf + 8);
}

BrdDoc *brd_doc_from_snapshot(const uint8_t *buf, size_t len, FloPool *pool)
{
    if (!buf || !pool || len < SNAP_HEADER_SIZE) return NULL;
    if (get_u32(buf) != BRD_SNAPSHOT_MAGIC) return NULL;
    if (get_u16(buf + 4) != BRD_SNAPSHOT_VERSION) return NULL;

    uint32_t line_count = get_u32(buf + 8);
    uint32_t body_len   = get_u32(buf + 12);
    uint8_t enc    = buf[16];
    uint8_t bom    = buf[17];
    uint8_t binary = buf[18];
    uint8_t paste  = buf[19];
    uint8_t mixed  = buf[20];
    uint8_t odd    = buf[21];

    if (line_count < 1 || line_count > (uint32_t)INT_MAX) return NULL;
    if (!brd_enc_is_valid((int)enc)) return NULL;
    if (bom != 0 && bom != 2 && bom != 3) return NULL;
    if (binary > 1 || mixed > 1 || odd > 1) return NULL;
    if (paste > (uint8_t)BRD_EOL_CRLF) return NULL;

    uint64_t index_size = (uint64_t)SNAP_HEADER_SIZE
                        + (uint64_t)line_count * SNAP_LINE_SIZE;
    if (index_size > len) return NULL;
    if ((uint64_t)body_len > (uint64_t)len - index_size) return NULL;

    uint64_t sum = 0;
    for (uint32_t i = 0; i < line_count; i++) {
        const uint8_t *lp = buf + SNAP_HEADER_SIZE
                          + (size_t)i * SNAP_LINE_SIZE;
        uint32_t n = get_u32(lp);
        uint8_t eol = lp[4];
        if (eol > (uint8_t)BRD_EOL_CRLF) return NULL;
        if (i + 1 == line_count && eol != (uint8_t)BRD_EOL_NONE)
            return NULL;
        sum += n;
        if (sum > body_len) return NULL;
    }
    if (sum != body_len) return NULL;
    size_t raw_len = (size_t)body_len + 2;
    if (raw_len < (size_t)body_len) return NULL;   /* size_t wrap */

    BrdFile *file = (BrdFile *)calloc(1, sizeof(*file));
    BrdFileLine *lines = (BrdFileLine *)malloc(
        (size_t)line_count * sizeof(*lines));
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    if (!file || !lines || !raw) {
        free(file);
        free(lines);
        free(raw);
        return NULL;
    }

    memcpy(raw, buf + index_size, body_len);
    raw[body_len]     = 0;
    raw[body_len + 1] = 0;

    /* Recovery is untrusted input: the body must be valid internal text.
     * The header escape count is not trusted; recount from the body. */
    BrdTextAudit audit;
    if (!brd_sesc_audit(raw, body_len, &audit)) {
        free(file);
        free(lines);
        free(raw);
        return NULL;
    }

    uint32_t off = 0;
    for (uint32_t i = 0; i < line_count; i++) {
        const uint8_t *lp = buf + SNAP_HEADER_SIZE
                          + (size_t)i * SNAP_LINE_SIZE;
        uint32_t n = get_u32(lp);
        lines[i].off = off;
        lines[i].len = n;
        lines[i].eol = (BrdEol)lp[4];
        off += n;
    }

    file->text_buf    = raw;
    file->text_len   = (size_t)body_len;
    file->encoding   = (BrdEncoding)enc;
    file->bom_len    = bom;
    file->is_binary  = binary != 0;
    file->odd_tail   = odd != 0;
    file->escape_count = audit.escapes;
    file->line_index  = lines;
    file->line_count = (int)line_count;

    BrdDoc *doc = brd_doc_from_file(file, pool);
    if (!doc) {
        brd_file_close(file);
        return NULL;
    }
    doc->paste_eol    = (BrdEol)paste;
    doc->is_mixed_eol = mixed != 0;
    return doc;
}
