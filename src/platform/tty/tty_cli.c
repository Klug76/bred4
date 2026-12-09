#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/brd_detect.h"
#include "core/brd_doc.h"
#include "core/flo_pool.h"
#include "core/lex/brd_lang.h"
#include "core/lex/brd_lex.h"
#include "platform/tty/tty_cli.h"
#include "platform/tty/tty_file_io.h"
#include "platform/tty/tty_print.h"
#include "platform/tty/tty_vmem.h"

#define CLI_POOL_MB 512   /* win_main.c / tty_app parity */

static bool parse_u32(const char *s, uint32_t lo, uint32_t hi, uint32_t *out)
{
    uint32_t v = 0;
    bool any = false;
    while (*s >= '0' && *s <= '9') {
        if (v > 1000000u)
            return false;
        v = v * 10 + (uint32_t)(*s - '0');
        s++;
        any = true;
    }
    if (!any || *s || v < lo || v > hi)
        return false;
    *out = v;
    return true;
}

static int enc_from_name(const char *s)
{
    if (!strcmp(s, "auto")) return BRD_ENC_AUTO;
    if (!strcmp(s, "utf-8") || !strcmp(s, "utf8")) return BRD_ENC_UTF8;
    if (!strcmp(s, "utf-16le")) return BRD_ENC_UTF16_LE;
    if (!strcmp(s, "utf-16be")) return BRD_ENC_UTF16_BE;
    if (!strcmp(s, "windows-1251") || !strcmp(s, "cp1251"))
        return BRD_ENC_CP1251;
    if (!strcmp(s, "cp866")) return BRD_ENC_CP866;
    if (!strcmp(s, "koi8-r") || !strcmp(s, "koi8r")) return BRD_ENC_KOI8_R;
    return -2;
}

static BrdEncHint hint_for_path(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot)
        return BRD_HINT_NONE;
    if (!strcmp(dot, ".bat") || !strcmp(dot, ".cmd"))
        return BRD_HINT_CP866;
    if (!strcmp(dot, ".md") || !strcmp(dot, ".json") || !strcmp(dot, ".yml")
        || !strcmp(dot, ".yaml"))
        return BRD_HINT_UTF8;
    return BRD_HINT_NONE;
}

static void set_err(char *err, size_t cap, const char *text, const char *arg)
{
    if (arg)
        snprintf(err, cap, "%s: %s", text, arg);
    else
        snprintf(err, cap, "%s", text);
}

bool tty_cli_parse(int argc, char **argv, TtyCliPrint *out, char *err,
                   size_t err_cap)
{
    memset(out, 0, sizeof *out);
    tty_print_options_default(&out->options);
    out->encoding = BRD_ENC_AUTO;
    if (argc < 2 || strcmp(argv[1], "--print") != 0) {
        set_err(err, err_cap, "print options require --print", NULL);
        return false;
    }
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-') {
            if (out->file) {
                set_err(err, err_cap, "unexpected argument", a);
                return false;
            }
            out->file = a;
            continue;
        }
        const char *val = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--printer") || !strcmp(a, "--out")
            || !strcmp(a, "--pages") || !strcmp(a, "--encoding")
            || !strcmp(a, "--paper") || !strcmp(a, "--orientation")
            || !strcmp(a, "--font-pt") || !strcmp(a, "--margin-x-mm")
            || !strcmp(a, "--margin-y-mm")) {
            if (!val || val[0] == '-') {
                set_err(err, err_cap, "missing value for", a);
                return false;
            }
        }
        if (!strcmp(a, "--printer")) {
            out->printer = val;
            i++;
        } else if (!strcmp(a, "--out")) {
            out->out = val;
            i++;
        } else if (!strcmp(a, "--pages")) {
            uint32_t first = 0, last = 0;
            if (!tty_print_parse_pages(val, (uint32_t)strlen(val), &first,
                                       &last)) {
                set_err(err, err_cap, "bad page range", val);
                return false;
            }
            out->options.first_page = first;
            out->options.last_page = last;
            out->pages_set = true;
            i++;
        } else if (!strcmp(a, "--encoding")) {
            int enc = enc_from_name(val);
            if (enc == -2) {
                set_err(err, err_cap, "unknown encoding", val);
                return false;
            }
            out->encoding = enc;
            i++;
        } else if (!strcmp(a, "--paper")) {
            if (!tty_print_paper_from_name(val, (uint32_t)strlen(val),
                                           &out->options.paper)) {
                set_err(err, err_cap, "unknown paper", val);
                return false;
            }
            i++;
        } else if (!strcmp(a, "--orientation")) {
            if (!strcmp(val, "portrait")) {
                out->options.landscape = false;
            } else if (!strcmp(val, "landscape")) {
                out->options.landscape = true;
            } else {
                set_err(err, err_cap, "bad orientation", val);
                return false;
            }
            i++;
        } else if (!strcmp(a, "--font-pt")) {
            uint32_t v = 0;
            if (!parse_u32(val, 6, 24, &v)) {
                set_err(err, err_cap, "bad font size", val);
                return false;
            }
            out->options.font_pt = v;
            i++;
        } else if (!strcmp(a, "--margin-x-mm")
                   || !strcmp(a, "--margin-y-mm")) {
            uint32_t v = 0;
            if (!parse_u32(val, 0, TTY_PRINT_MARGIN_MAX_MM, &v)) {
                set_err(err, err_cap, "bad margin", val);
                return false;
            }
            if (!strcmp(a, "--margin-x-mm"))
                out->options.margin_x_mm = v;
            else
                out->options.margin_y_mm = v;
            i++;
        } else if (!strcmp(a, "--syntax-colors")) {
            out->options.syntax_colors = true;
        } else if (!strcmp(a, "--no-syntax-colors")) {
            out->options.syntax_colors = false;
        } else if (!strcmp(a, "--page-numbers")) {
            out->options.page_numbers = true;
        } else if (!strcmp(a, "--no-page-numbers")) {
            out->options.page_numbers = false;
        } else {
            set_err(err, err_cap, "unknown option", a);
            return false;
        }
    }
    if (!out->file) {
        set_err(err, err_cap, "missing input file", NULL);
        return false;
    }
    return true;
}

static void job_title(const char *path, char *out, size_t cap)
{
    const char *base = strrchr(path, '/');
    snprintf(out, cap, "%s", base ? base + 1 : path);
}

int tty_cli_run(const TtyCliPrint *cl)
{
    FloPool *pool = flo_pool_create(CLI_POOL_MB, tty_vmem_ops());
    if (!pool) {
        fprintf(stderr, "br4: print: out of memory\n");
        return 1;
    }
    uint8_t *raw = NULL;
    size_t raw_len = 0;
    uint32_t rerr = 0;
    if (!tty_file_read_bytes(cl->file, &raw, &raw_len, NULL, &rerr)) {
        fprintf(stderr, "br4: print: cannot open %s (errno %u)\n", cl->file,
                rerr);
        flo_pool_destroy(pool);
        return 1;
    }
    BrdFile *file;
    if (cl->encoding == BRD_ENC_AUTO) {
        size_t slice = raw_len < BRD_DETECT_SLICE ? raw_len : BRD_DETECT_SLICE;
        BrdEncoding pick = brd_detect_no_bom(raw, slice,
                                             hint_for_path(cl->file));
        file = brd_file_from_mem_enc(raw, raw_len, pick);
    } else {
        file = brd_file_from_mem_force(raw, raw_len, (BrdEncoding)cl->encoding);
    }
    if (!file) {
        fprintf(stderr, "br4: print: cannot decode %s\n", cl->file);
        flo_pool_destroy(pool);
        return 1;
    }
    BrdDoc *doc = brd_doc_from_file(file, pool);
    if (!doc) {
        brd_file_close(file);
        fprintf(stderr, "br4: print: document does not fit the pool\n");
        flo_pool_destroy(pool);
        return 1;
    }
    /* The print layout carries the source lexer, so the language has to
     * be attached before the snapshot: --syntax-colors needs spans. */
    if (!file->is_binary) {
        size_t head_len = file->text_len < BRD_LANG_HEAD_BYTES
                              ? file->text_len
                              : BRD_LANG_HEAD_BYTES;
        BrdLang lang = brd_lang_detect(cl->file,
                                       (const char *)file->text_buf,
                                       head_len);
        if (lang != BRD_LANG_NONE)
            (void)brd_lex_attach(doc, lang);
    }
    brd_cells_max_prime(doc);

    char msg[256];
    int rc = 0;
    if (cl->out) {
        if (tty_print_to_file(doc, &cl->options, cl->out, msg,
                              sizeof msg) != TTY_PRINT_OK) {
            fprintf(stderr, "br4: %s\n", msg);
            rc = 1;
        } else {
            fprintf(stdout, "%s\n", msg);
        }
    }
    if (rc == 0 && (cl->printer || !cl->out)) {
        char title[256];
        job_title(cl->file, title, sizeof title);
        if (tty_print_to_printer(doc, &cl->options, cl->printer, title, msg,
                                 sizeof msg) != TTY_PRINT_OK) {
            fprintf(stderr, "br4: %s\n", msg);
            rc = 1;
        } else {
            fprintf(stdout, "%s\n", msg);
        }
    }

    brd_file_close(doc->file);
    doc->file = NULL;
    brd_doc_close(doc);
    flo_pool_destroy(pool);
    return rc;
}
