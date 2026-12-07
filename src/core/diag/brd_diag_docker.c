#include "brd_diag_internal.h"
#include "brd_json_dom.h"

#include <stdlib.h>
#include <string.h>

/*
 * brd_diag_docker.c — structural Dockerfile diagnostics: instruction
 * names, FROM ordering, JSON array forms, line continuations and
 * heredocs. Shell payloads are not interpreted.
 */

#define DOCKER_LINE_MAX 16384u
#define DOCKER_DELIM_MAX 64

typedef struct {
    uint8_t  buf[DOCKER_LINE_MAX];
    uint32_t len;
    uint8_t  overflow;
    uint8_t  cont;
    uint8_t  heredoc;
    uint8_t  heredoc_tabs;
    uint8_t  seen_instruction;
    uint8_t  seen_from;
    char     delim[DOCKER_DELIM_MAX];
    uint8_t  delim_len;
    uint32_t heredoc_row, heredoc_off;
    uint32_t first_row, first_off;
} DockerState;

static DockerState *docker_state(BrdDiag *d)
{
    return (DockerState *)d->state;
}

static bool is_space(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'
        || c == '\v';
}

static uint8_t lower(uint8_t c)
{
    return c >= 'A' && c <= 'Z' ? (uint8_t)(c + 32) : c;
}

static void docker_init(BrdDiag *d)
{
    memset(d->state, 0, sizeof(DockerState));
}

static void docker_scan(BrdDiag *d, int row, uint32_t off, const uint8_t *p,
                        uint32_t len, bool emit)
{
    (void)row;
    (void)off;
    (void)emit;
    DockerState *s = docker_state(d);
    if (s->overflow || len == 0) return;
    if (s->len + len > DOCKER_LINE_MAX) {
        s->overflow = 1;
        return;
    }
    memcpy(s->buf + s->len, p, len);
    s->len += len;
}

static bool word_is(const uint8_t *p, uint32_t start, uint32_t end,
                    const char *lit)
{
    size_t n = strlen(lit);
    if (end - start != n) return false;
    for (size_t i = 0; i < n; i++)
        if (lower(p[start + i]) != (uint8_t)lit[i]) return false;
    return true;
}

static bool instruction_known(const uint8_t *p, uint32_t start, uint32_t end)
{
    static const char *const names[] = {
        "add", "arg", "cmd", "copy", "entrypoint", "env", "expose", "from",
        "healthcheck", "label", "maintainer", "onbuild", "run", "shell",
        "stopsignal", "user", "volume", "workdir",
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (word_is(p, start, end, names[i])) return true;
    return false;
}

static bool json_instruction(const uint8_t *p, uint32_t start, uint32_t end)
{
    return word_is(p, start, end, "run") || word_is(p, start, end, "cmd")
        || word_is(p, start, end, "entrypoint")
        || word_is(p, start, end, "volume")
        || word_is(p, start, end, "shell");
}

static void docker_add(BrdDiag *d, int row, uint32_t row_len, uint32_t start,
                       uint32_t end, uint16_t code)
{
    if (start > row_len) start = row_len;
    if (end > row_len) end = row_len;
    if (end < start) end = start;
    brd_diag_add(d, (uint32_t)row, start, end, code);
}

/* Finds "<<" outside single/double quotes and fills the delimiter. */
static bool heredoc_open(const uint8_t *p, uint32_t len, char *delim,
                         uint8_t *delim_len, bool *tabs, uint32_t *at)
{
    uint8_t quote = 0;
    for (uint32_t i = 0; i + 1 < len; i++) {
        uint8_t c = p[i];
        if (quote) {
            if (c == quote) quote = 0;
            continue;
        }
        if (c == '\'' || c == '"') {
            quote = c;
            continue;
        }
        if (c != '<' || p[i + 1] != '<') continue;
        uint32_t j = i + 2;
        bool dash = false;
        if (j < len && p[j] == '-') {
            dash = true;
            j++;
        }
        while (j < len && is_space(p[j])) j++;
        if (j >= len) return false;
        uint8_t q = 0;
        if (p[j] == '\'' || p[j] == '"') q = p[j++];
        uint32_t k = j;
        while (k < len && !is_space(p[k]) && (q == 0 || p[k] != q)) k++;
        if (k == j || k - j >= DOCKER_DELIM_MAX) return false;
        memcpy(delim, p + j, k - j);
        delim[k - j] = 0;
        *delim_len = (uint8_t)(k - j);
        *tabs = dash;
        *at = i;
        return true;
    }
    return false;
}

static void docker_parse(BrdDiag *d, int row, uint32_t row_len,
                         const uint8_t *p, uint32_t len, bool emit)
{
    DockerState *s = docker_state(d);
    uint32_t i = 0;
    while (i < len && is_space(p[i])) i++;
    if (i >= len || p[i] == '#') return;

    uint32_t word_end = i;
    while (word_end < len && !is_space(p[word_end])) word_end++;
    bool known = instruction_known(p, i, word_end);
    if (!known) {
        if (emit) docker_add(d, row, row_len, i, word_end,
                             BRD_DIAG_DOCKER_UNKNOWN_INSTRUCTION);
        return;
    }

    uint32_t arg = word_end;
    while (arg < len && is_space(p[arg])) arg++;
    uint32_t arg_end = len;
    while (arg_end > arg && is_space(p[arg_end - 1])) arg_end--;

    bool from = word_is(p, i, word_end, "from");
    if (!s->seen_instruction) {
        s->first_row = (uint32_t)row;
        s->first_off = i;
    }
    if (!from && !word_is(p, i, word_end, "arg") && !s->seen_from) {
        if (emit) docker_add(d, row, row_len, i, word_end,
                             BRD_DIAG_DOCKER_FROM_NOT_FIRST);
    }
    if (from) {
        s->seen_from = 1;
        if (arg >= arg_end) {
            if (emit) docker_add(d, row, row_len, i, word_end,
                                 BRD_DIAG_DOCKER_MISSING_ARGUMENT);
        }
    }
    s->seen_instruction = 1;

    if (json_instruction(p, i, word_end) && arg < arg_end
        && p[arg] == '[') {
        BrdJsonDom *dom = NULL;
        bool ok = brd_json_dom_parse((const char *)p + arg, arg_end - arg,
                                     &dom);
        if (ok && dom && brd_json_type(dom, 0) != BRD_JSON_ARRAY)
            ok = false;
        if (!ok && emit)
            docker_add(d, row, row_len, arg, arg_end,
                       BRD_DIAG_DOCKER_INVALID_JSON);
        brd_json_dom_free(dom);
    }

    char delim[DOCKER_DELIM_MAX];
    uint8_t delim_len = 0;
    bool tabs = false;
    uint32_t at = 0;
    if (heredoc_open(p, len, delim, &delim_len, &tabs, &at)) {
        uint32_t k = at < row_len ? at : row_len;
        s->heredoc = 1;
        s->heredoc_tabs = tabs;
        s->delim_len = delim_len;
        memcpy(s->delim, delim, (size_t)delim_len + 1);
        s->heredoc_row = (uint32_t)row;
        s->heredoc_off = k;
    }
}

static bool docker_heredoc_end(const DockerState *s, const uint8_t *p,
                               uint32_t len)
{
    uint32_t i = 0;
    if (s->heredoc_tabs)
        while (i < len && p[i] == '\t') i++;
    while (len > i && (p[len - 1] == '\r' || p[len - 1] == ' '))
        len--;
    return len - i == s->delim_len
        && memcmp(p + i, s->delim, s->delim_len) == 0;
}

static void docker_strip_cont(DockerState *s)
{
    s->cont = 0;
    uint32_t e = s->len;
    while (e > 0 && is_space(s->buf[e - 1])) e--;
    if (e > 0 && s->buf[e - 1] == '\\') {
        s->len = e - 1;
        s->cont = 1;
    }
}

static void docker_row_end(BrdDiag *d, int row, uint32_t len, bool emit)
{
    DockerState *s = docker_state(d);
    if (s->overflow) {
        s->overflow = 0;
        s->len = 0;
        s->cont = 0;
        return;
    }
    if (s->heredoc) {
        BrdLineBytes lb = brd_doc_line_bytes(d->doc, row);
        if (docker_heredoc_end(s, lb.ptr, lb.len))
            s->heredoc = 0;
        s->len = 0;
        return;
    }
    if (s->len == 0) return;
    if (len == 0 && s->cont) return;

    docker_strip_cont(s);
    if (s->cont) return;

    docker_parse(d, row, len, s->buf, s->len, emit);
    s->len = 0;
}

static void docker_eof(BrdDiag *d, int row, uint32_t col, bool emit)
{
    DockerState *s = docker_state(d);
    if (!emit) return;
    if (s->cont)
        brd_diag_add_ex(d, row >= 0 ? (uint32_t)row : s->first_row,
                        col > 0 ? col - 1 : 0, col,
                        BRD_DIAG_DOCKER_CONTINUATION_EOF,
                        BRD_DIAG_SPAN_EOF);
    if (s->heredoc)
        brd_diag_add_ex(d, s->heredoc_row, s->heredoc_off,
                        s->heredoc_off + 1,
                        BRD_DIAG_DOCKER_UNCLOSED_HEREDOC,
                        BRD_DIAG_SPAN_EOF);
    if (s->seen_instruction && !s->seen_from)
        brd_diag_add_ex(d, s->first_row, s->first_off,
                        s->first_off + 1,
                        BRD_DIAG_DOCKER_NO_FROM,
                        BRD_DIAG_SPAN_EOF);
}

static bool docker_state_clean(const BrdDiag *d)
{
    const DockerState *s = (const DockerState *)d->state;
    return s->len == 0 && !s->overflow;
}

static uint16_t docker_state_save(const BrdDiag *d, uint8_t *out)
{
    const DockerState *s = (const DockerState *)d->state;
    if (s->len != 0) return 0;
    out[0] = s->cont;
    out[1] = s->heredoc;
    out[2] = s->heredoc_tabs;
    out[3] = s->seen_instruction;
    out[4] = s->seen_from;
    out[5] = s->delim_len;
    memcpy(out + 6, s->delim, s->delim_len);
    uint32_t n = 6u + s->delim_len;
    out[n++] = (uint8_t)(s->heredoc_row & 0xFF);
    out[n++] = (uint8_t)((s->heredoc_row >> 8) & 0xFF);
    out[n++] = (uint8_t)(s->heredoc_off & 0xFF);
    out[n++] = (uint8_t)((s->heredoc_off >> 8) & 0xFF);
    out[n++] = (uint8_t)(s->first_row & 0xFF);
    out[n++] = (uint8_t)((s->first_row >> 8) & 0xFF);
    out[n++] = (uint8_t)(s->first_off & 0xFF);
    out[n++] = (uint8_t)((s->first_off >> 8) & 0xFF);
    return (uint16_t)n;
}

static void docker_state_restore(BrdDiag *d, const uint8_t *blob,
                                 uint16_t len, int row, uint32_t off)
{
    (void)row;
    (void)off;
    DockerState *s = docker_state(d);
    docker_init(d);
    if (!blob || len < 6) return;
    s->cont = blob[0];
    s->heredoc = blob[1];
    s->heredoc_tabs = blob[2];
    s->seen_instruction = blob[3];
    s->seen_from = blob[4];
    s->delim_len = blob[5];
    if (s->delim_len >= DOCKER_DELIM_MAX) s->delim_len = 0;
    if (6u + s->delim_len + 8u > len) return;
    memcpy(s->delim, blob + 6, s->delim_len);
    s->delim[s->delim_len] = 0;
    uint16_t p = (uint16_t)(6u + s->delim_len);
    s->heredoc_row = (uint32_t)blob[p] | ((uint32_t)blob[p + 1] << 8);
    s->heredoc_off = (uint32_t)blob[p + 2] | ((uint32_t)blob[p + 3] << 8);
    s->first_row = (uint32_t)blob[p + 4] | ((uint32_t)blob[p + 5] << 8);
    s->first_off = (uint32_t)blob[p + 6] | ((uint32_t)blob[p + 7] << 8);
}

static const BrdDiagImpl k_docker_impl = {
    .state_size = sizeof(DockerState),
    .init = docker_init,
    .scan = docker_scan,
    .row_end = docker_row_end,
    .eof = docker_eof,
    .state_clean = docker_state_clean,
    .state_save = docker_state_save,
    .state_restore = docker_state_restore,
};

const BrdDiagImpl *brd_diag_docker_impl(void)
{
    return &k_docker_impl;
}
