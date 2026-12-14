#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>
#include "brd_alloc.h"
#include "brd_oom.h"
#include "brd_snapshot.h"

/* Header: magic/version/line_count/body_len + source encoding flags and
 * the load-time escape diagnostics. v1 is the pre-r192 24-byte header;
 * v2 adds odd_tail/escape_count and keeps six reserved bytes. */
#define SNAP_HEADER_SIZE_V1 24u
#define SNAP_HEADER_SIZE_V2 32u
#define SNAP_LINE_SIZE      8u

/* v2 trailer: checksum flag + CRC32 over the blob minus these bytes. */
#define SNAP_V2_FLAG_OFF    26u
#define SNAP_V2_RSV_OFF     27u
#define SNAP_V2_CRC_OFF     28u
#define SNAP_V2_TRAILER_END 32u
#define SNAP_V2_FLAG_CRC    1u

_Static_assert(SNAP_V2_CRC_OFF + 4u == SNAP_V2_TRAILER_END,
               "snapshot v2 trailer layout");
_Static_assert(SNAP_V2_TRAILER_END == SNAP_HEADER_SIZE_V2,
               "snapshot v2 header size");

/* Tests: successful writes, see brd_snapshot.h. */
static uint64_t g_snapshot_writes;

uint64_t brd_snapshot_debug_write_count(void)
{
    return g_snapshot_writes;
}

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

/* CRC32 (IEEE) with a nibble table: one linear pass, no allocation. */
uint32_t brd_crc32_update(uint32_t crc, const void *data, size_t len)
{
    static const uint32_t nibble[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
        0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
        0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
    };
    const uint8_t *p = (const uint8_t *)data;
    while (len--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ nibble[crc & 0xFu];
        crc = (crc >> 4) ^ nibble[crc & 0xFu];
    }
    return crc;
}

uint32_t brd_crc32_final(uint32_t crc)
{
    return ~crc;
}

/* The trailer bytes themselves are not part of the checksum. */
static uint32_t snapshot_crc(const uint8_t *buf, size_t used)
{
    uint32_t crc = BRD_CRC32_INIT;
    crc = brd_crc32_update(crc, buf, SNAP_V2_FLAG_OFF);
    crc = brd_crc32_update(crc, buf + SNAP_HEADER_SIZE_V2,
                           used - SNAP_HEADER_SIZE_V2);
    return brd_crc32_final(crc);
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

    uint64_t index_size = (uint64_t)SNAP_HEADER_SIZE_V2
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
    *p++ = (uint8_t)(doc->paste_eol >= BRD_EOL_LF
                     ? doc->paste_eol : BRD_EOL_CRLF);
    *p++ = doc->is_mixed_eol ? 1 : 0;
    *p++ = (src && src->odd_tail) ? 1 : 0;
    p = put_u32(p, doc->escape_count);
    *p++ = SNAP_V2_FLAG_CRC;
    *p++ = 0;
    p = put_u32(p, 0);          /* CRC is patched after the body */

    uint8_t *idx = out + SNAP_HEADER_SIZE_V2;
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

    put_u32(out + SNAP_V2_CRC_OFF, snapshot_crc(out, total));

    g_snapshot_writes++;
    if (out_len) *out_len = total;
    return out;
}

BrdDoc *brd_doc_clone_internal(BrdDoc *doc, FloPool *pool)
{
    if (!doc || !pool || doc->line_count < 1) return NULL;
    brd_doc_verify(doc, "clone");

    /* The document model keeps the last line unterminated; the snapshot
     * restore rejects the same shape, so a direct clone must not accept
     * a document the blob path would refuse. */
    if (brd_doc_line(doc, doc->line_count - 1)->eol
        != (uint8_t)BRD_EOL_NONE)
        return NULL;

    uint64_t body_len = 0;
    for (int i = 0; i < doc->line_count; i++) {
        body_len += doc_line_len_fast(doc, i);
        if (body_len > UINT32_MAX) return NULL;
    }
    uint64_t index_size = (uint64_t)doc->line_count * sizeof(BrdFileLine);
    if (index_size > SIZE_MAX || (uint64_t)body_len > SIZE_MAX - 2)
        return NULL;

    BrdFile *file = (BrdFile *)calloc(1, sizeof(*file));
    if (!file) {
        brd_oom_report("calloc", "brd_snapshot.clone.file",
                       sizeof(*file), NULL);
        return NULL;
    }
    BrdFileLine *lines = (BrdFileLine *)malloc((size_t)index_size);
    if (!lines) {
        brd_oom_report("malloc", "brd_snapshot.clone.index",
                       (size_t)index_size, NULL);
        free(file);
        return NULL;
    }
    uint8_t *text = (uint8_t *)malloc((size_t)body_len + 2);
    if (!text) {
        brd_oom_report("malloc", "brd_snapshot.clone.body",
                       (size_t)body_len + 2, NULL);
        free(lines);
        free(file);
        return NULL;
    }

    /* Same body layout as the blob: line bytes only, EOLs live in the
     * index. A scratch failure inside line_bytes would show as a hole. */
    uint32_t off = 0;
    for (int i = 0; i < doc->line_count; i++) {
        uint32_t expected = doc_line_len_fast(doc, i);
        BrdLineBytes b = brd_doc_line_bytes(doc, i);
        if (b.len != expected || (b.len && !b.ptr)) {
            free(text);
            free(lines);
            free(file);
            return NULL;
        }
        if (b.len) memcpy(text + off, b.ptr, b.len);
        lines[i].off = off;
        lines[i].len = b.len;
        lines[i].eol = (BrdEol)brd_doc_line(doc, i)->eol;
        off += b.len;
    }
    text[body_len]     = 0;
    text[body_len + 1] = 0;

    BrdFile *src = doc->file;
    file->text_buf     = text;
    file->text_len     = (size_t)body_len;
    file->encoding     = src ? src->encoding : BRD_ENC_UTF8;
    file->bom_len      = src ? src->bom_len : 0;
    file->is_binary    = src && src->is_binary;
    file->odd_tail     = src && src->odd_tail;
    file->escape_count = doc->escape_count;
    file->line_index   = lines;
    file->line_count   = doc->line_count;

    BrdDoc *clone = brd_doc_from_file(file, pool);
    if (!clone) {
        brd_file_close(file);
        return NULL;
    }
    clone->content_version = doc->content_version;
    clone->text_bytes_version = clone->content_version;
    clone->paste_eol       = doc->paste_eol;
    clone->is_mixed_eol    = doc->is_mixed_eol;
    brd_doc_set_tab_size(clone, doc->tab_size);
    return clone;
}

static uint32_t snapshot_header_size(uint16_t version)
{
    if (version == 1u) return SNAP_HEADER_SIZE_V1;
    if (version == 2u) return SNAP_HEADER_SIZE_V2;
    return 0;
}

uint32_t brd_snapshot_line_count(const uint8_t *buf, size_t len)
{
    if (!buf || len < SNAP_HEADER_SIZE_V1) return 0;
    if (get_u32(buf) != BRD_SNAPSHOT_MAGIC) return 0;
    size_t hdr = snapshot_header_size(get_u16(buf + 4));
    if (!hdr || len < hdr) return 0;
    return get_u32(buf + 8);
}

BrdDoc *brd_doc_from_snapshot(const uint8_t *buf, size_t len, FloPool *pool)
{
    return brd_doc_from_snapshot_ex(buf, len, pool, NULL);
}

BrdDoc *brd_doc_from_snapshot_ex(const uint8_t *buf, size_t len, FloPool *pool,
                                 BrdDocLoadStatus *out_status)
{
    if (out_status) *out_status = BRD_DOC_LOAD_INVALID;
    if (!buf || !pool || len < SNAP_HEADER_SIZE_V1) return NULL;
    if (get_u32(buf) != BRD_SNAPSHOT_MAGIC) return NULL;

    uint16_t version = get_u16(buf + 4);
    size_t hdr_size = snapshot_header_size(version);
    if (!hdr_size || len < hdr_size) return NULL;

    uint32_t line_count = get_u32(buf + 8);
    uint32_t body_len   = get_u32(buf + 12);
    uint8_t enc    = buf[16];
    uint8_t bom    = buf[17];
    uint8_t binary = buf[18];
    uint8_t paste  = buf[19];
    uint8_t mixed  = buf[20];
    uint8_t odd    = version >= 2u ? buf[21] : 0;

    if (line_count < 1 || line_count > (uint32_t)INT_MAX) return NULL;
    if (!brd_enc_is_valid((int)enc)) return NULL;
    if (bom != 0 && bom != 2 && bom != 3) return NULL;
    if (binary > 1 || mixed > 1 || odd > 1) return NULL;
    if (paste < (uint8_t)BRD_EOL_LF || paste > (uint8_t)BRD_EOL_CRLF)
        return NULL;

    uint64_t index_size = (uint64_t)hdr_size
                        + (uint64_t)line_count * SNAP_LINE_SIZE;
    if (index_size > len) return NULL;
    if ((uint64_t)body_len > (uint64_t)len - index_size) return NULL;
    uint64_t used = index_size + body_len;

    if (version == 2u) {
        uint8_t flag = buf[SNAP_V2_FLAG_OFF];
        if (flag == SNAP_V2_FLAG_CRC) {
            if (buf[SNAP_V2_RSV_OFF] != 0) return NULL;
            if (get_u32(buf + SNAP_V2_CRC_OFF)
                != snapshot_crc(buf, (size_t)used))
                return NULL;
        } else if (flag == 0) {
            /* pre-checksum v2: the whole trailer is still reserved */
            for (size_t i = SNAP_V2_FLAG_OFF + 1;
                 i < SNAP_V2_TRAILER_END; i++)
                if (buf[i] != 0) return NULL;
        } else {
            return NULL;
        }
    }

    /* Trusted shape first, then one audit per line: a sequence split by a
     * line boundary passes the whole-body audit but not its own line's. */
    uint64_t sum = 0;
    uint32_t escapes = 0;
    for (uint32_t i = 0; i < line_count; i++) {
        const uint8_t *lp = buf + hdr_size
                          + (size_t)i * SNAP_LINE_SIZE;
        uint32_t n = get_u32(lp);
        uint8_t eol = lp[4];
        if (eol > (uint8_t)BRD_EOL_CRLF) return NULL;
        if (i + 1 == line_count) {
            if (eol != (uint8_t)BRD_EOL_NONE) return NULL;
        } else if (eol == (uint8_t)BRD_EOL_NONE) {
            return NULL;
        }
        if ((uint64_t)n > (uint64_t)body_len - sum) return NULL;
        BrdTextAudit audit;
        if (!brd_sesc_audit(buf + index_size + (size_t)sum, n, &audit))
            return NULL;
        escapes += audit.escapes;
        sum += n;
    }
    if (sum != body_len) return NULL;

    size_t raw_len = (size_t)body_len + 2;
    if (raw_len < (size_t)body_len) return NULL;   /* size_t wrap */

    BrdFile *file = (BrdFile *)brd_calloc(1, sizeof(*file));
    BrdFileLine *lines = (BrdFileLine *)brd_malloc(
        (size_t)line_count * sizeof(*lines));
    uint8_t *raw = (uint8_t *)brd_malloc(raw_len);
    if (!file || !lines || !raw) {
        free(file);
        free(lines);
        free(raw);
        if (out_status) *out_status = BRD_DOC_LOAD_OOM;
        return NULL;
    }

    memcpy(raw, buf + index_size, body_len);
    raw[body_len]     = 0;
    raw[body_len + 1] = 0;

    uint32_t off = 0;
    for (uint32_t i = 0; i < line_count; i++) {
        const uint8_t *lp = buf + hdr_size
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
    file->escape_count = escapes;
    file->line_index  = lines;
    file->line_count = (int)line_count;

    BrdDoc *doc = brd_doc_from_file_ex(file, pool, out_status);
    if (!doc) {
        brd_file_close(file);
        return NULL;
    }
    doc->paste_eol    = (BrdEol)paste;
    doc->is_mixed_eol = mixed != 0;
    if (out_status) *out_status = BRD_DOC_LOAD_OK;
    return doc;
}
