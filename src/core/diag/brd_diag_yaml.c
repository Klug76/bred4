#include "brd_diag_internal.h"

#include <string.h>

/*
 * brd_diag_yaml.c — structural YAML diagnostics: tab indentation, flow
 * bracket balance and quoted scalars. Block scalar bodies are skipped;
 * duplicate keys and indentation depth are not checked.
 */

#define YAML_FLOW_MAX 128
#define YAML_CKPT_OPEN_MAX 16

typedef struct {
    uint32_t row;
    uint32_t off;
    uint8_t  close;
    uint8_t  pad[3];
} YamlFlow;

typedef struct {
    uint8_t  block;
    uint8_t  block_indent;
    uint8_t  quote;
    uint8_t  esc;
    uint32_t quote_row;
    uint32_t quote_off;
    int      flow_depth;
    YamlFlow flow[YAML_FLOW_MAX];
} YamlState;

static YamlState *yaml_state(BrdDiag *d)
{
    return (YamlState *)d->state;
}

static bool is_space(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'
        || c == '\v';
}

static void yaml_init(BrdDiag *d)
{
    memset(d->state, 0, sizeof(YamlState));
}

static void yaml_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                      uint32_t len, bool emit)
{
    (void)d;
    (void)row;
    (void)off;
    (void)p;
    (void)len;
    (void)emit;
}

static bool yaml_block_start(const uint8_t *p, uint32_t start, uint32_t len)
{
    uint32_t e = len;
    while (e > start && is_space(p[e - 1])) e--;
    while (e > start && p[e - 1] >= '0' && p[e - 1] <= '9') e--;
    if (e > start && (p[e - 1] == '+' || p[e - 1] == '-')) e--;
    if (e <= start || (p[e - 1] != '|' && p[e - 1] != '>')) return false;
    if (e >= 2 && !is_space(p[e - 2]) && p[e - 2] != ':'
        && p[e - 2] != '-')
        return false;
    return true;
}

static void yaml_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    (void)len;
    YamlState *s = yaml_state(d);
    BrdLineBytes lb = brd_doc_line_bytes(d->doc, row);
    const uint8_t *p = lb.ptr;
    uint32_t n = lb.len;

    uint32_t indent = 0;
    bool tab_indent = false;
    uint32_t tab_at = 0;
    while (indent < n && (p[indent] == ' ' || p[indent] == '\t')) {
        if (p[indent] == '\t' && !tab_indent) {
            tab_indent = true;
            tab_at = indent;
        }
        indent++;
    }

    if (s->block) {
        bool blank = indent >= n;
        if (blank) return;
        if (indent <= s->block_indent) {
            s->block = 0;
        } else {
            return;
        }
    }

    if (tab_indent && emit)
        brd_diag_add(d, (uint32_t)row, tab_at, tab_at + 1,
                     BRD_DIAG_YAML_TAB_INDENT);
    if (indent >= n || p[indent] == '#') return;

    if (yaml_block_start(p, indent, n)) {
        s->block = 1;
        uint8_t bi = indent > 255 ? 255 : (uint8_t)indent;
        s->block_indent = bi;
        return;
    }

    bool value_pos = true;
    uint32_t i = 0;
    while (i < n) {
        uint8_t c = p[i];
        if (s->quote) {
            if (s->quote == '"') {
                if (s->esc) {
                    s->esc = 0;
                } else if (c == '\\') {
                    s->esc = 1;
                } else if (c == '"') {
                    s->quote = 0;
                    value_pos = false;
                }
            } else {
                if (c == '\'') {
                    if (i + 1 < n && p[i + 1] == '\'') {
                        i++;
                    } else {
                        s->quote = 0;
                        value_pos = false;
                    }
                }
            }
            i++;
            continue;
        }
        if (c == '#' && (i == 0 || is_space(p[i - 1]))) break;
        if (c == '"' || c == '\'') {
            if (s->flow_depth > 0 || value_pos) {
                s->quote = c;
                s->quote_row = (uint32_t)row;
                s->quote_off = i;
                s->esc = 0;
                i++;
                continue;
            }
        }
        if (c == '[' || c == '{') {
            if (s->flow_depth > 0 || value_pos) {
                if (s->flow_depth < YAML_FLOW_MAX) {
                    YamlFlow *f = &s->flow[s->flow_depth++];
                    f->row = (uint32_t)row;
                    f->off = i;
                    f->close = c == '[' ? ']' : '}';
                }
                value_pos = true;
                i++;
                continue;
            }
        }
        if (c == ']' || c == '}') {
            if (s->flow_depth > 0) {
                YamlFlow *f = &s->flow[s->flow_depth - 1];
                if (f->close != c && emit)
                    brd_diag_add(d, (uint32_t)row, i, i + 1,
                                 BRD_DIAG_YAML_MISMATCHED_FLOW);
                s->flow_depth--;
                value_pos = false;
                i++;
                continue;
            }
        }
        if (c == ':' && (i + 1 >= n || is_space(p[i + 1]))) {
            value_pos = true;
            i++;
            continue;
        }
        if (c == '-' && (i + 1 >= n || is_space(p[i + 1]))) {
            value_pos = true;
            i++;
            continue;
        }
        if (c == ',' && s->flow_depth > 0) {
            value_pos = true;
            i++;
            continue;
        }
        if (!is_space(c)) value_pos = false;
        i++;
    }
}

static void yaml_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    (void)row;
    (void)col;
    YamlState *s = yaml_state(d);
    if (!emit) return;
    if (s->quote)
        brd_diag_add_ex(d, s->quote_row, s->quote_off, s->quote_off + 1,
                        BRD_DIAG_YAML_UNTERMINATED_STRING,
                        BRD_DIAG_SPAN_EOF);
    for (int i = 0; i < s->flow_depth; i++) {
        const YamlFlow *f = &s->flow[i];
        brd_diag_add_ex(d, f->row, f->off, f->off + 1,
                        BRD_DIAG_YAML_UNCLOSED_FLOW,
                        BRD_DIAG_SPAN_EOF);
    }
}

static bool yaml_state_clean(const BrdDiag *d)
{
    const YamlState *s = (const YamlState *)d->state;
    return s->flow_depth <= YAML_CKPT_OPEN_MAX;
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t yaml_state_save(const BrdDiag *d, uint8_t *out)
{
    const YamlState *s = (const YamlState *)d->state;
    if (s->flow_depth > YAML_CKPT_OPEN_MAX) return 0;
    out[0] = s->block;
    out[1] = s->block_indent;
    out[2] = s->quote;
    out[3] = s->esc;
    out[4] = (uint8_t)s->flow_depth;
    wr32(out + 8, s->quote_row);
    wr32(out + 12, s->quote_off);
    uint32_t n = 16;
    for (int i = 0; i < s->flow_depth; i++) {
        if (n + 12 > BRD_DIAG_CKPT_BLOB_MAX) return 0;
        wr32(out + n, s->flow[i].row);
        wr32(out + n + 4, s->flow[i].off);
        out[n + 8] = s->flow[i].close;
        out[n + 9] = out[n + 10] = out[n + 11] = 0;
        n += 12;
    }
    return (uint16_t)n;
}

static void yaml_state_restore(BrdDiag *d, const uint8_t *blob, uint16_t len,
                               int row, uint32_t off)
{
    (void)row;
    (void)off;
    YamlState *s = yaml_state(d);
    yaml_init(d);
    if (!blob || len < 16) return;
    s->block = blob[0];
    s->block_indent = blob[1];
    s->quote = blob[2];
    s->esc = blob[3];
    s->flow_depth = blob[4];
    s->quote_row = rd32(blob + 8);
    s->quote_off = rd32(blob + 12);
    if (s->flow_depth > YAML_FLOW_MAX) s->flow_depth = YAML_FLOW_MAX;
    uint16_t p = 16;
    for (int i = 0; i < s->flow_depth; i++) {
        if (p + 12 <= len) {
            s->flow[i].row = rd32(blob + p);
            s->flow[i].off = rd32(blob + p + 4);
            s->flow[i].close = blob[p + 8];
            p += 12;
        } else {
            s->flow[i].row = 0;
            s->flow[i].off = 0;
            s->flow[i].close = ']';
        }
    }
}

static const BrdDiagImpl k_yaml_impl = {
    .state_size = sizeof(YamlState),
    .init = yaml_init,
    .scan = yaml_scan,
    .row_end = yaml_row_end,
    .eof = yaml_eof,
    .state_clean = yaml_state_clean,
    .state_save = yaml_state_save,
    .state_restore = yaml_state_restore,
};

const BrdDiagImpl *brd_diag_yaml_impl(void)
{
    return &k_yaml_impl;
}
