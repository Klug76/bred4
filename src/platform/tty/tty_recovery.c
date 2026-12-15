#include "tty_recovery.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "core/brd_file.h"
#include "core/brd_save.h"
#include "core/brd_snapshot.h"
#include "core/lex/brd_lang.h"
#include "platform/tty/tty_app.h"
#include "platform/tty/tty_file_error.h"

/*
 * TCR4 v1: a fixed 132-byte header followed by the UTF-8 path, then the
 * core BDR4 snapshot. Field order is explicit (little-endian, one field
 * at a time); the header CRC covers [0, header_size) with its own field
 * zeroed. The payload is validated only by brd_doc_from_snapshot_ex.
 */

#define TCR4_FIXED 132u

#define REC_TMP_MAX_AGE_S (24ull * 3600ull)
#define REC_BAD_MAX_AGE_S (30ull * 86400ull)

static uint8_t *put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v);
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
    return p + 4;
}

static uint8_t *put_u64(uint8_t *p, uint64_t v)
{
    p = put_u32(p, (uint32_t)v);
    return put_u32(p, (uint32_t)(v >> 32));
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static uint64_t get_u64(const uint8_t *p)
{
    return (uint64_t)get_u32(p) | ((uint64_t)get_u32(p + 4) << 32);
}

/* ── header ─────────────────────────────────────────────────────────── */

static uint32_t header_crc(const uint8_t *buf, size_t header_size)
{
    static const uint8_t zero[4] = { 0, 0, 0, 0 };
    uint32_t crc = BRD_CRC32_INIT;
    crc = brd_crc32_update(crc, buf, 12);            /* up to the crc field */
    crc = brd_crc32_update(crc, zero, sizeof zero);  /* the field itself */
    crc = brd_crc32_update(crc, buf + 16, header_size - 16);
    return brd_crc32_final(crc);
}

static size_t build_header(uint8_t *buf, const TtyRecoveryClaim *c,
                           const TtyRecoveryHeader *h, uint64_t timestamp)
{
    size_t path_len = h->has_path ? strlen(h->path) : 0;
    size_t header_size = TCR4_FIXED + path_len;
    uint32_t flags = 0;
    if (h->has_path) flags |= TTY_REC_FLAG_PATH_ABS;
    if (h->bom) flags |= TTY_REC_FLAG_BOM;
    if (h->lang_manual) flags |= TTY_REC_FLAG_LANG_MANUAL;
    if (h->baseline.exists) flags |= TTY_REC_FLAG_BASELINE;

    uint8_t *p = buf;
    p = put_u32(p, TTY_REC_MAGIC);
    p = put_u32(p, TTY_REC_VERSION);
    p = put_u32(p, (uint32_t)header_size);
    p = put_u32(p, 0);                       /* crc placeholder */
    p = put_u64(p, timestamp);
    p = put_u32(p, (uint32_t)getpid());
    p = put_u32(p, flags);
    p = put_u64(p, c->session_start);
    p = put_u32(p, h->encoding);
    p = put_u32(p, h->lang);
    *p++ = h->eol_policy;
    *p++ = 0;
    *p++ = 0;
    *p++ = 0;
    p = put_u32(p, (uint32_t)path_len);
    p = put_u32(p, h->view.flags);
    p = put_u32(p, (uint32_t)h->view.caret_row);
    p = put_u32(p, (uint32_t)h->view.caret_col);
    p = put_u32(p, (uint32_t)h->view.caret_cell);
    p = put_u64(p, h->view.src_off);
    p = put_u64(p, h->view.src_line_off);
    *p++ = h->view.src_at_eol;
    *p++ = h->view.caret_affinity;
    *p++ = 0;
    *p++ = 0;
    p = put_u32(p, (uint32_t)h->view.h_scroll);
    p = put_u32(p, (uint32_t)h->view.v_scroll);
    *p++ = h->baseline.exists ? 1 : 0;
    for (int i = 0; i < 7; i++) *p++ = 0;
    p = put_u64(p, h->baseline.size);
    p = put_u64(p, h->baseline.mtime_ns);
    p = put_u64(p, h->snapshot_len);
    if (path_len) memcpy(p, h->path, path_len);

    uint32_t crc = header_crc(buf, header_size);
    buf[12] = (uint8_t)crc;
    buf[13] = (uint8_t)(crc >> 8);
    buf[14] = (uint8_t)(crc >> 16);
    buf[15] = (uint8_t)(crc >> 24);
    return header_size;
}

static bool header_fields_valid(const TtyRecoveryHeader *h)
{
    if (!brd_enc_is_valid((int)h->encoding)) return false;
    if ((int)h->lang < 0 || h->lang >= BRD_LANG_COUNT) return false;
    if (h->eol_policy > BRD_EOL_CRLF) return false;
    if (h->view.flags & ~BRD_VIEW_KNOWN_FLAGS) return false;
    if ((h->view.flags & BRD_VIEW_HAS_CELL) && h->view.caret_cell < 0)
        return false;
    if (h->has_path
        && (h->path[0] != '/' || strlen(h->path) > 4095))
        return false;
    return true;
}

/* Parses and validates a header already sitting in `buf` (at least
 * header_size bytes). file_size comes from the fstat of the whole file. */
static TtyRecStatus parse_header(const uint8_t *buf, size_t len,
                                 uint64_t file_size, TtyRecoveryHeader *h)
{
    if (len < 16) return TTY_REC_INVALID;
    if (get_u32(buf) != TTY_REC_MAGIC) return TTY_REC_INVALID;
    if (get_u32(buf + 4) != TTY_REC_VERSION) return TTY_REC_UNSUPPORTED;
    if (len < TCR4_FIXED) return TTY_REC_INVALID;

    uint32_t header_size = get_u32(buf + 8);
    uint32_t crc = get_u32(buf + 12);
    if (header_size < TCR4_FIXED || header_size > TTY_REC_HEADER_MAX)
        return TTY_REC_INVALID;
    if (header_size > len) return TTY_REC_INVALID;
    if (header_crc(buf, header_size) != crc) return TTY_REC_INVALID;

    uint32_t path_len = get_u32(buf + 52);
    if (path_len > 4095 || TCR4_FIXED + path_len != header_size)
        return TTY_REC_INVALID;
    if (file_size < header_size) return TTY_REC_INVALID;
    uint64_t snapshot_len = get_u64(buf + 124);
    if (snapshot_len != file_size - header_size) return TTY_REC_INVALID;
    if (snapshot_len > TTY_REC_MAX_CONTAINER) return TTY_REC_INVALID;

    memset(h, 0, sizeof *h);
    h->timestamp      = get_u64(buf + 16);
    h->pid            = get_u32(buf + 24);
    h->flags          = get_u32(buf + 28);
    h->session_start  = get_u64(buf + 32);
    h->encoding       = get_u32(buf + 40);
    h->lang           = get_u32(buf + 44);
    h->eol_policy     = buf[48];
    h->view.flags     = get_u32(buf + 56);
    h->view.caret_row = (int32_t)get_u32(buf + 60);
    h->view.caret_col = (int32_t)get_u32(buf + 64);
    h->view.caret_cell = (int32_t)get_u32(buf + 68);
    h->view.src_off   = get_u64(buf + 72);
    h->view.src_line_off = get_u64(buf + 80);
    h->view.src_at_eol = buf[88];
    h->view.caret_affinity = buf[89];
    h->view.h_scroll  = (int32_t)get_u32(buf + 92);
    h->view.v_scroll  = (int32_t)get_u32(buf + 96);
    h->baseline.exists = (buf[100] != 0);
    h->baseline.size   = get_u64(buf + 108);
    h->baseline.mtime_ns = get_u64(buf + 116);
    h->snapshot_len    = snapshot_len;
    h->bom         = (h->flags & TTY_REC_FLAG_BOM) != 0;
    h->lang_manual = (h->flags & TTY_REC_FLAG_LANG_MANUAL) != 0;

    if (path_len) {
        if (buf[TCR4_FIXED + path_len - 1] == 0) return TTY_REC_INVALID;
        memcpy(h->path, buf + TCR4_FIXED, path_len);
        h->path[path_len] = 0;
        h->has_path = h->path[0] == '/';
    } else {
        h->path[0] = 0;
    }
    if (!header_fields_valid(h)) return TTY_REC_INVALID;
    return TTY_REC_OK;
}

/* ── claim ──────────────────────────────────────────────────────────── */

bool tty_recovery_claim(TtyRecoveryClaim *c, uint64_t now_unix)
{
    memset(c, 0, sizeof *c);
    c->lock.fd = -1;
    if (!tty_file_state_dir(c->dir, sizeof c->dir)) return false;
    if (!tty_file_make_dirs(c->dir, 0700)) return false;

    long pid = (long)getpid();
    for (int n = 1; n <= 100; n++) {
        int len;
        if (n == 1)
            len = snprintf(c->path, sizeof c->path, "%s/rec-%ld-%llu.tcr",
                           c->dir, pid, (unsigned long long)now_unix);
        else
            len = snprintf(c->path, sizeof c->path,
                           "%s/rec-%ld-%llu-%d.tcr", c->dir, pid,
                           (unsigned long long)now_unix, n);
        if (len <= 0 || (size_t)len >= sizeof c->path) return false;

        TtyFileStat st;
        if (!tty_file_stat_ex(c->path, &st)) return false;
        if (st.exists) continue;   /* an older crash keeps its name */

        snprintf(c->lock_path, sizeof c->lock_path, "%s.lock", c->path);
        bool exists = false;
        if (tty_file_lock_path(c->lock_path, &c->lock, false, true,
                               &exists)) {
            c->have_lock = true;
            c->session_start = now_unix;
            return true;
        }
        if (!exists) return false;   /* not writable, or a broken path */
        /* the name is held by someone; try the next one */
    }
    return false;
}

void tty_recovery_release(TtyRecoveryClaim *c)
{
    if (!c) return;
    if (c->have_lock) {
        tty_file_lock_release(&c->lock);
        tty_file_remove(c->lock_path);
    }
    memset(c, 0, sizeof *c);
    c->lock.fd = -1;
}

/* ── write / peek / load ────────────────────────────────────────────── */

bool tty_recovery_write(const TtyRecoveryClaim *c, BrdDoc *doc,
                        const TtyRecoveryHeader *h, uint64_t timestamp,
                        uint32_t *out_errno, size_t *out_len)
{
    if (out_errno) *out_errno = 0;
    if (out_len) *out_len = 0;
    if (!c || !c->have_lock || !doc || !h) {
        if (out_errno) *out_errno = (uint32_t)EINVAL;
        return false;
    }
    TtyRecoveryHeader hh = *h;
    if (!hh.has_path) hh.path[0] = 0;
    if (!header_fields_valid(&hh)) {
        if (out_errno) *out_errno = (uint32_t)EINVAL;
        return false;
    }

    size_t snap_len = 0;
    uint8_t *snap = brd_doc_snapshot(doc, &snap_len);
    if (!snap) {
        if (out_errno) *out_errno = (uint32_t)ENOMEM;
        return false;
    }
    if ((uint64_t)snap_len > TTY_REC_MAX_CONTAINER - TTY_REC_HEADER_MAX) {
        free(snap);
        if (out_errno) *out_errno = (uint32_t)EFBIG;
        return false;
    }
    hh.snapshot_len = snap_len;
    if (out_len) *out_len = snap_len;

    uint8_t hdr[TTY_REC_HEADER_MAX];
    size_t hdr_len = build_header(hdr, c, &hh, timestamp);
    uint32_t err = 0;
    bool ok = tty_file_write_atomic_private(c->path, hdr, hdr_len, snap,
                                             snap_len, &err);
    free(snap);
    if (out_errno) *out_errno = err;
    return ok;
}

TtyRecStatus tty_recovery_peek(const char *container, TtyRecoveryHeader *h)
{
    if (!container || !container[0] || !h) return TTY_REC_IO;
    uint8_t buf[TTY_REC_HEADER_MAX];
    size_t len = 0;
    TtyFileStat st;
    if (!tty_file_read_prefix(container, sizeof buf, buf, &len, &st))
        return TTY_REC_IO;
    return parse_header(buf, len, st.size, h);
}

TtyRecStatus tty_recovery_load(const char *container, FloPool *pool,
                               TtyRecoveryHeader *h, BrdDoc **out_doc)
{
    if (out_doc) *out_doc = NULL;
    if (!container || !container[0] || !pool || !h) return TTY_REC_IO;

    uint8_t *buf = NULL;
    size_t len = 0;
    TtyFileStat st;
    uint32_t err = 0;
    if (!tty_file_read_limited(container, TTY_REC_HEADER_MAX
                                            + TTY_REC_MAX_CONTAINER,
                               &buf, &len, &st, &err))
        return TTY_REC_IO;
    TtyRecStatus status = parse_header(buf, len, st.size, h);
    if (status != TTY_REC_OK) {
        free(buf);
        return status;
    }
    uint32_t header_size = get_u32(buf + 8);
    BrdDocLoadStatus ls = BRD_DOC_LOAD_INVALID;
    BrdDoc *doc = brd_doc_from_snapshot_ex(buf + header_size, h->snapshot_len,
                                           pool, &ls);
    free(buf);
    if (!doc) {
        if (ls == BRD_DOC_LOAD_POOL) return TTY_REC_NO_POOL;
        if (ls == BRD_DOC_LOAD_OOM) return TTY_REC_OOM;
        return TTY_REC_INVALID;
    }
    if (out_doc) *out_doc = doc;
    else brd_doc_close(doc);
    return TTY_REC_OK;
}

bool tty_recovery_delete(const char *container)
{
    return tty_file_remove(container);
}

bool tty_recovery_retire(const char *container, const char *tag)
{
    if (!container || !container[0] || !tag || !tag[0]) return false;
    char to[1400];
    int n = snprintf(to, sizeof to, "%s.%s", container, tag);
    if (n > 0 && (size_t)n < sizeof to && tty_file_move(container, to))
        return true;
    for (int i = 2; i <= 100; i++) {
        n = snprintf(to, sizeof to, "%s.%s.%d", container, tag, i);
        if (n <= 0 || (size_t)n >= sizeof to) return false;
        if (tty_file_move(container, to)) return true;
    }
    return false;
}

/* ── scan ───────────────────────────────────────────────────────────── */

static bool name_has_suffix(const char *name, const char *suffix)
{
    size_t n = strlen(name), s = strlen(suffix);
    return n > s && strcmp(name + n - s, suffix) == 0;
}

static bool container_is_live(const char *container)
{
    char lock_path[1400];
    int n = snprintf(lock_path, sizeof lock_path, "%s.lock", container);
    if (n <= 0 || (size_t)n >= sizeof lock_path) return true;
    TtyFileLock lock;
    lock.fd = -1;
    bool exists = false;
    if (tty_file_lock_path(lock_path, &lock, false, false, &exists)) {
        tty_file_lock_release(&lock);
        return false;   /* unlocked: the owner is gone */
    }
    return exists;      /* held by a live process, or not openable */
}

static int header_cmp(const void *a, const void *b)
{
    const TtyRecoveryHeader *x = (const TtyRecoveryHeader *)a;
    const TtyRecoveryHeader *y = (const TtyRecoveryHeader *)b;
    if (x->timestamp != y->timestamp)
        return x->timestamp > y->timestamp ? -1 : 1;
    if (x->session_start != y->session_start)
        return x->session_start > y->session_start ? -1 : 1;
    return strcmp(y->path, x->path);
}

TtyRecoveryHeader *tty_recovery_scan(int *out_count, int *out_seen)
{
    if (out_count) *out_count = 0;
    if (out_seen) *out_seen = 0;

    char dir[1024];
    if (!tty_file_state_dir(dir, sizeof dir)) return NULL;
    char **names = NULL;
    int count = 0;
    if (!tty_file_list_dir(dir, &names, &count)) return NULL;

    TtyRecoveryHeader *items = NULL;
    int used = 0, cap = 0, seen = 0;
    for (int i = 0; i < count; i++) {
        if (!name_has_suffix(names[i], ".tcr")) continue;
        char path[1400];
        int n = snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        if (n <= 0 || (size_t)n >= sizeof path) continue;
        if (container_is_live(path)) continue;

        TtyRecoveryHeader h;
        if (tty_recovery_peek(path, &h) != TTY_REC_OK) continue;
        seen++;
        if (used >= TTY_REC_MAX_LIST) continue;
        if (used == cap) {
            int ncap = cap ? cap * 2 : 8;
            if (ncap > TTY_REC_MAX_LIST) ncap = TTY_REC_MAX_LIST;
            TtyRecoveryHeader *grown = (TtyRecoveryHeader *)realloc(
                items, (size_t)ncap * sizeof *grown);
            if (!grown) break;
            items = grown;
            cap = ncap;
        }
        items[used++] = h;
    }
    tty_file_list_free(names, count);
    if (used > 1) qsort(items, (size_t)used, sizeof *items, header_cmp);
    if (out_count) *out_count = used;
    if (out_seen) *out_seen = seen;
    if (!used) {
        free(items);
        return NULL;
    }
    return items;
}

void tty_recovery_scan_free(TtyRecoveryHeader *items)
{
    free(items);
}

/* ── cleanup ────────────────────────────────────────────────────────── */

static bool older_than(const TtyFileStat *st, uint64_t now_unix,
                       uint64_t age_s)
{
    if (!st->exists) return false;
    uint64_t now_ns = now_unix * 1000000000ull;
    uint64_t age_ns = age_s * 1000000000ull;
    return st->mtime_ns < now_ns && now_ns - st->mtime_ns > age_ns;
}

void tty_recovery_cleanup(uint64_t now_unix)
{
    char dir[1024];
    if (!tty_file_state_dir(dir, sizeof dir)) return;
    char **names = NULL;
    int count = 0;
    if (!tty_file_list_dir(dir, &names, &count)) return;

    for (int i = 0; i < count; i++) {
        const char *name = names[i];
        char path[1400];
        int n = snprintf(path, sizeof path, "%s/%s", dir, name);
        if (n <= 0 || (size_t)n >= sizeof path) continue;

        if (name_has_suffix(name, ".done")) {
            tty_file_remove(path);
            continue;
        }
        if (name_has_suffix(name, ".bad")) {
            TtyFileStat st;
            if (tty_file_stat_ex(path, &st)
                && older_than(&st, now_unix, REC_BAD_MAX_AGE_S))
                tty_file_remove(path);
            continue;
        }
        if (name_has_suffix(name, ".lock")) {
            char base[1400];
            size_t blen = strlen(name) - strlen(".lock");
            if (blen >= sizeof base) continue;
            memcpy(base, name, blen);
            base[blen] = 0;
            char base_path[1400];
            n = snprintf(base_path, sizeof base_path, "%s/%s", dir, base);
            if (n <= 0 || (size_t)n >= sizeof base_path) continue;
            TtyFileStat st;
            if (tty_file_stat_ex(base_path, &st) && !st.exists)
                tty_file_remove(path);
            continue;
        }
        if (strstr(name, ".tcr.tmp.")) {
            TtyFileStat st;
            if (tty_file_stat_ex(path, &st)
                && older_than(&st, now_unix, REC_TMP_MAX_AGE_S))
                tty_file_remove(path);
            continue;
        }
        if (!name_has_suffix(name, ".tcr")) continue;

        TtyRecoveryHeader h;
        TtyRecStatus status = tty_recovery_peek(path, &h);
        if (status == TTY_REC_INVALID)
            tty_recovery_retire(path, "bad");
        else if (status == TTY_REC_UNSUPPORTED)
            tty_recovery_retire(path, "unsupported");
    }
    tty_file_list_free(names, count);
}

bool tty_recovery_claim_source(const char *container, TtyFileLock *lock)
{
    if (!container || !container[0] || !lock) return false;
    char lock_path[1400];
    int n = snprintf(lock_path, sizeof lock_path, "%s.lock", container);
    if (n <= 0 || (size_t)n >= sizeof lock_path) return false;
    lock->fd = -1;
    return tty_file_lock_path(lock_path, lock, false, true, NULL);
}

/* ── app layer: scheduling, flush, drop ─────────────────────────────── */

#define REC_PERIODIC_US   3000000ull
#define REC_CONTINUOUS_US 15000000ull

static size_t g_rec_periodic_max = 16u << 20;
static size_t g_rec_suspend_max = 64u << 20;

void tty_recovery_debug_set_limits(size_t periodic, size_t suspend)
{
    if (periodic) g_rec_periodic_max = periodic;
    if (suspend) g_rec_suspend_max = suspend;
}

bool tty_recovery_begin(BrdTtyApp *a)
{
    if (!a) return false;
    a->rec_enabled = false;
    uint64_t now = (uint64_t)time(NULL);
    char dir[1024];
    if (!tty_file_state_dir(dir, sizeof dir)) return false;
    if (!tty_file_make_dirs(dir, 0700)) return false;
    /* cleanup before the claim: its orphan-lock rule must never see the
     * lock of this very process (which has no container yet) */
    tty_recovery_cleanup(now);
    if (!tty_recovery_claim(&a->rec, now)) return false;
    a->rec_enabled = true;
    return true;
}

void tty_recovery_end(BrdTtyApp *a)
{
    if (!a) return;
    if (a->rec_enabled) tty_recovery_release(&a->rec);
    a->rec_enabled = false;
    a->rec_dirty = false;
    a->rec_due_us = 0;
    a->rec_deadline_us = 0;
}

void tty_recovery_note_edit(BrdTtyApp *a)
{
    if (!a || !a->rec_enabled) return;
    if (!a->rec_dirty) {
        a->rec_dirty = true;
        a->rec_deadline_us = a->now_us + REC_CONTINUOUS_US;
    }
    a->rec_due_us = a->now_us + REC_PERIODIC_US;
}

static void rec_fill_header(BrdTtyApp *a, TtyRecoveryHeader *h)
{
    memset(h, 0, sizeof *h);
    brd_view_persist_init(&h->view);
    TtySession *s = &a->sess;
    h->has_path = s->has_path && s->path[0] == '/';
    if (h->has_path) snprintf(h->path, sizeof h->path, "%s", s->path);
    h->encoding = s->encoding;
    h->bom = s->bom;
    h->eol_policy = s->eol_policy;
    h->lang = s->lang;
    h->lang_manual = s->lang_manual;
    h->baseline = s->disk;
    BrdSaveOpts opts = { s->encoding, BRD_EOL_NONE, s->bom };
    (void)brd_edit_capture_persist(&a->edit[a->pane], &opts, &h->view);
}

void tty_recovery_drop(BrdTtyApp *a)
{
    if (!a) return;
    a->rec_dirty = false;
    a->rec_due_us = 0;
    a->rec_deadline_us = 0;
    a->rec_paused16 = false;
    a->rec_write_failed = false;
    if (!a->rec_enabled || !a->rec.have_lock) return;
    if (tty_file_remove(a->rec.path)) return;
    (void)tty_recovery_retire(a->rec.path, "done");
}

static void rec_pause_notice(BrdTtyApp *a)
{
    if (a->rec_paused16) return;
    a->rec_paused16 = true;
    tty_app_notice(a, "recovery paused: document >16 MiB");
}

bool tty_recovery_flush(BrdTtyApp *a, TtyRecFlushReason reason)
{
    if (!a || !a->rec_enabled || !a->sess.doc) return false;
    if (!tty_session_dirty(a)) {
        tty_recovery_drop(a);
        return true;
    }

    size_t cap = 0;
    if (reason == TTY_REC_FLUSH_PERIODIC) cap = g_rec_periodic_max;
    else if (reason == TTY_REC_FLUSH_SUSPEND) cap = g_rec_suspend_max;
    if (cap && brd_doc_text_bytes(a->sess.doc) > (uint64_t)cap) {
        if (reason == TTY_REC_FLUSH_PERIODIC) {
            rec_pause_notice(a);
            a->rec_due_us = 0;
        } else if (reason == TTY_REC_FLUSH_SUSPEND) {
            a->rec_suspend_failed = true;
        }
        return false;
    }

    TtyRecoveryHeader h;
    rec_fill_header(a, &h);
    uint32_t err = 0;
    size_t payload = 0;
    bool ok = tty_recovery_write(&a->rec, a->sess.doc, &h,
                                 (uint64_t)time(NULL), &err, &payload);
    if (cap && payload > cap) {
        /* the line index can push the blob past the text pre-check: drop
         * the oversized container and stay quiet until the next edit */
        if (ok) (void)tty_file_remove(a->rec.path);
        if (reason == TTY_REC_FLUSH_PERIODIC) {
            rec_pause_notice(a);
            a->rec_due_us = 0;
        } else if (reason == TTY_REC_FLUSH_SUSPEND) {
            a->rec_suspend_failed = true;
        }
        return false;
    }
    if (ok) {
        a->rec_dirty = false;
        a->rec_due_us = 0;
        a->rec_deadline_us = 0;
        a->rec_paused16 = false;
        a->rec_write_failed = false;
        return true;
    }

    a->rec_dirty = true;
    if (a->rec_deadline_us == 0)
        a->rec_deadline_us = a->now_us + REC_CONTINUOUS_US;
    a->rec_due_us = a->now_us + REC_PERIODIC_US;
    if (reason == TTY_REC_FLUSH_SIGNAL || reason == TTY_REC_FLUSH_EOF) {
        a->rec_signal_failed = true;
        a->rec_signal_errno = err;
    } else if (reason == TTY_REC_FLUSH_SUSPEND) {
        a->rec_suspend_failed = true;
    } else if (!a->rec_write_failed) {
        a->rec_write_failed = true;
        tty_app_notice(a, "recovery: write failed");
    }
    return false;
}

void tty_recovery_tick(BrdTtyApp *a)
{
    if (!a || !a->rec_enabled || !a->sess.doc) return;
    if (!tty_session_dirty(a)) {
        if (a->rec_dirty || a->rec_due_us || a->rec_deadline_us)
            tty_recovery_drop(a);
        return;
    }
    if (!a->rec_dirty) return;
    uint64_t due = a->rec_due_us;
    if (a->rec_deadline_us && (!due || a->rec_deadline_us < due))
        due = a->rec_deadline_us;
    if (!due || a->now_us < due) return;
    (void)tty_recovery_flush(a, TTY_REC_FLUSH_PERIODIC);
}

void tty_recovery_after_resume(BrdTtyApp *a)
{
    if (!a || !a->rec_suspend_failed) return;
    a->rec_suspend_failed = false;
    tty_app_notice(a, "recovery: write failed");
}

void tty_recovery_print_signal_error(BrdTtyApp *a)
{
    if (!a || !a->rec_signal_failed) return;
    const char *text = tty_file_error_text(
        tty_file_error_kind(a->rec_signal_errno, true));
    if (text)
        fprintf(stderr, "recovery: write failed (%s)\n", text);
    else
        fprintf(stderr, "recovery: write failed (system error %u)\n",
                (unsigned)a->rec_signal_errno);
    a->rec_signal_failed = false;
}

