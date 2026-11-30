#include "brd_lang.h"
#include "brd_lang_table.h"
#include <string.h>

static int lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

static int ci_eq(const char *a, const char *b)
{
    while (*a && *b) {
        if (lower((unsigned char)*a) != lower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

static int ci_prefix(const char *text, size_t len, const char *prefix)
{
    size_t i = 0;
    for (; prefix[i]; i++) {
        if (i >= len) return 0;
        if (lower((unsigned char)text[i]) != lower((unsigned char)prefix[i]))
            return 0;
    }
    return 1;
}

static const char *base_name(const char *path)
{
    const char *base = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    return base;
}

static int path_char_eq(char a, char b)
{
    if (a == '\\') a = '/';
    if (b == '\\') b = '/';
    return lower((unsigned char)a) == lower((unsigned char)b);
}

/* A fragment that does not start with a separator must start a path
 * component, so "nginx/" does not match "mynginx/"; a leading separator
 * anchors the fragment by itself, which keeps "/.ssh/" usable. */
static int path_fragment_match(const char *path, const char *frag)
{
    size_t flen = strlen(frag);
    if (flen == 0) return 0;
    int anchored = frag[0] == '/' || frag[0] == '\\';
    for (const char *p = path; *p; p++) {
        if (!anchored && p != path && p[-1] != '/' && p[-1] != '\\')
            continue;
        size_t i = 0;
        for (; i < flen; i++)
            if (p[i] == 0 || !path_char_eq(p[i], frag[i])) break;
        if (i == flen) return 1;
    }
    return 0;
}

static BrdLang path_hint(const char *path)
{
    for (size_t i = 0; i < brd_lang_entry_count; i++) {
        const BrdLangEntry *e = &brd_lang_entries[i];
        for (const char *const *f = e->paths; f && *f; f++)
            if (path_fragment_match(path, *f)) return (BrdLang)e->lang;
    }
    return BRD_LANG_NONE;
}

BrdLang brd_lang_from_path(const char *utf8_path)
{
    if (!utf8_path) return BRD_LANG_NONE;
    const char *base = base_name(utf8_path);

    for (size_t i = 0; i < brd_lang_entry_count; i++) {
        const BrdLangEntry *e = &brd_lang_entries[i];
        for (const char *const *f = e->files; f && *f; f++) {
            if (ci_eq(base, *f)) return (BrdLang)e->lang;
        }
    }

    BrdLang ext_lang = BRD_LANG_NONE;
    const char *dot = NULL;
    for (const char *p = base; *p; p++)
        if (*p == '.') dot = p;
    if (dot && dot[1]) {
        const char *ext = dot + 1;
        for (size_t i = 0; i < brd_lang_entry_count; i++) {
            const BrdLangEntry *e = &brd_lang_entries[i];
            for (const char *const *x = e->exts; x && *x; x++) {
                if (ci_eq(ext, *x)) {
                    ext_lang = (BrdLang)e->lang;
                    break;
                }
            }
            if (ext_lang != BRD_LANG_NONE) break;
        }
    }

    /* Directory hints beat only a neutral extension result: the generic
     * config mapping (ini) and an unknown extension. */
    if (ext_lang == BRD_LANG_NONE || ext_lang == BRD_LANG_INI) {
        BrdLang hint = path_hint(utf8_path);
        if (hint != BRD_LANG_NONE) return hint;
    }
    return ext_lang;
}

static size_t line_length(const char *text, size_t len)
{
    size_t n = 0;
    while (n < len && text[n] != '\n' && text[n] != '\r') n++;
    return n;
}

static int head_prefix(const char *line, size_t len, const char *prefix)
{
    size_t off = 0;
    while (off < len && (line[off] == ' ' || line[off] == '\t')) off++;
    return ci_prefix(line + off, len - off, prefix);
}

BrdLang brd_lang_sniff(const char *head, size_t len)
{
    if (!head) return BRD_LANG_NONE;
    if (len > BRD_LANG_HEAD_BYTES) len = BRD_LANG_HEAD_BYTES;

    size_t pos = 0;
    for (unsigned line = 0; line < BRD_LANG_HEAD_LINES && pos < len; line++) {
        size_t n = line_length(head + pos, len - pos);
        for (size_t i = 0; i < brd_lang_entry_count; i++) {
            const BrdLangEntry *e = &brd_lang_entries[i];
            for (const char *const *f = e->head; f && *f; f++)
                if (head_prefix(head + pos, n, *f))
                    return (BrdLang)e->lang;
        }
        pos += n;
        if (pos < len && head[pos] == '\r') pos++;
        if (pos < len && head[pos] == '\n') pos++;
    }

    size_t first = line_length(head, len);
    for (size_t i = 0; i < brd_lang_entry_count; i++) {
        const BrdLangEntry *e = &brd_lang_entries[i];
        for (const char *const *f = e->first; f && *f; f++)
            if (head_prefix(head, first, *f))
                return (BrdLang)e->lang;
    }
    return BRD_LANG_NONE;
}

BrdLang brd_lang_detect(const char *utf8_path, const char *head,
                        size_t head_len)
{
    BrdLang lang = brd_lang_from_path(utf8_path);
    if (lang == BRD_LANG_CSV) {
        size_t first = line_length(head, head_len);
        size_t comma = 0, semi = 0, tab = 0;
        int quoted = 0;
        for (size_t i = 0; head && i < first; i++) {
            char c = head[i];
            if (c == '"') {
                quoted = !quoted;
            } else if (!quoted) {
                if (c == ',') comma++;
                else if (c == ';') semi++;
                else if (c == '\t') tab++;
            }
        }
        if (semi > comma && semi > tab) return BRD_LANG_SCSV;
        if (tab > comma && tab > semi) return BRD_LANG_TSV;
        return BRD_LANG_CSV;
    }
    if (lang != BRD_LANG_NONE) return lang;
    return brd_lang_sniff(head, head_len);
}

const char *brd_lang_name(BrdLang lang)
{
    for (size_t i = 0; i < brd_lang_entry_count; i++)
        if (brd_lang_entries[i].lang == (uint8_t)lang)
            return brd_lang_entries[i].name;
    return "none";
}

BrdLang brd_lang_from_name(const char *name)
{
    if (!name || !name[0] || ci_eq(name, "none")) return BRD_LANG_NONE;
    for (size_t i = 0; i < brd_lang_entry_count; i++)
        if (ci_eq(name, brd_lang_entries[i].name))
            return (BrdLang)brd_lang_entries[i].lang;
    return BRD_LANG_NONE;
}

const char *brd_lang_display_name(BrdLang lang)
{
    for (size_t i = 0; i < brd_lang_entry_count; i++)
        if (brd_lang_entries[i].lang == (uint8_t)lang)
            return brd_lang_entries[i].display;
    return "Plain Text";
}

const char *const *brd_lang_exts(BrdLang lang)
{
    for (size_t i = 0; i < brd_lang_entry_count; i++)
        if (brd_lang_entries[i].lang == (uint8_t)lang)
            return brd_lang_entries[i].exts;
    return NULL;
}

size_t brd_lang_group_count(void)
{
    return brd_lang_groups_count;
}

const BrdLangGroupEntry *brd_lang_group_at(size_t index)
{
    return index < brd_lang_groups_count ? &brd_lang_groups[index] : NULL;
}

const BrdLangBracketPair *brd_lang_brackets(BrdLang lang, int *count)
{
    if (count) *count = 0;
    for (size_t i = 0; i < brd_lang_entry_count; i++) {
        const BrdLangEntry *e = &brd_lang_entries[i];
        if (e->lang != (uint8_t)lang) continue;
        if (count) *count = e->bracket_count;
        return e->brackets;
    }
    return NULL;
}

const BrdLangAutoPair *brd_lang_auto_pairs(BrdLang lang, int *count)
{
    if (count) *count = 0;
    for (size_t i = 0; i < brd_lang_entry_count; i++) {
        const BrdLangEntry *e = &brd_lang_entries[i];
        if (e->lang != (uint8_t)lang) continue;
        if (count) *count = e->auto_pair_count;
        return e->auto_pairs;
    }
    return NULL;
}
