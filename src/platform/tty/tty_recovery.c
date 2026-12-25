#include "tty_recovery.h"
#include "tty_diag.h"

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
#include "platform/tty/tty_render.h"
#include "platform/tty/tty_scan.h"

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

/* Serialises claim/cleanup/source-claim metadata changes in the store. The
 * lock file is persistent; it never takes the recovery.lock name check. */
static bool rec_dir_lock(const char *dir, TtyFileLock *lock)
{
    lock->fd = -1;
    char path[1400];
    int n = snprintf(path, sizeof path, "%s/recovery.lock", dir);
    if (n <= 0 || (size_t)n >= sizeof path) return false;
    return tty_file_lock_path(path, lock, true, true, NULL);
}

bool tty_recovery_claim(TtyRecoveryClaim *c, uint64_t now_unix)
{
    memset(c, 0, sizeof *c);
    c->lock.fd = -1;
    if (!tty_file_state_dir(c->dir, sizeof c->dir)) return false;
    if (!tty_file_make_dirs(c->dir, 0700)) return false;
    TtyFileLock dl;
    if (!rec_dir_lock(c->dir, &dl)) return false;

    long pid = (long)getpid();
    bool ok = false;
    for (int n = 1; n <= 100; n++) {
        int len;
        if (n == 1)
            len = snprintf(c->path, sizeof c->path, "%s/rec-%ld-%llu.tcr",
                           c->dir, pid, (unsigned long long)now_unix);
        else
            len = snprintf(c->path, sizeof c->path,
                           "%s/rec-%ld-%llu-%d.tcr", c->dir, pid,
                           (unsigned long long)now_unix, n);
        if (len <= 0 || (size_t)len >= sizeof c->path) break;

        TtyFileStat st;
        if (!tty_file_stat_ex(c->path, &st)) break;
        if (st.exists) continue;   /* an older crash keeps its name */

        snprintf(c->lock_path, sizeof c->lock_path, "%s.lock", c->path);
        bool exists = false;
        if (tty_file_lock_path(c->lock_path, &c->lock, false, true,
                               &exists)) {
            c->have_lock = true;
            c->session_start = now_unix;
            ok = true;
            break;
        }
        if (!exists) break;   /* not writable, or a broken path */
        /* the name is held by someone; try the next one */
    }
    tty_file_lock_release(&dl);
    return ok;
}

void tty_recovery_release(TtyRecoveryClaim *c)
{
    if (!c) return;
    if (c->have_lock) tty_file_lock_release(&c->lock);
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
    TtyRecStatus status = parse_header(buf, len, len, h);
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

/* Our containers are rec-<pid>-<unix>[-<n>].tcr plus the .lock/.bad/
 * .done/.tmp suffixes; cleanup never touches other names in the store. */
static bool rec_name_match(const char *name, const char **suffix)
{
    const char *p = name;
    if (strncmp(p, "rec-", 4) != 0) return false;
    p += 4;
    if (*p < '0' || *p > '9') return false;
    while (*p >= '0' && *p <= '9') p++;
    if (*p != '-') return false;
    p++;
    if (*p < '0' || *p > '9') return false;
    while (*p >= '0' && *p <= '9') p++;
    if (*p == '-') {
        p++;
        if (*p < '0' || *p > '9') return false;
        while (*p >= '0' && *p <= '9') p++;
    }
    if (*p != '.') return false;
    if (suffix) *suffix = p;
    return true;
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
    const TtyRecoveryItem *xi = (const TtyRecoveryItem *)a;
    const TtyRecoveryItem *yi = (const TtyRecoveryItem *)b;
    const TtyRecoveryHeader *x = &xi->hdr;
    const TtyRecoveryHeader *y = &yi->hdr;
    if (x->timestamp != y->timestamp)
        return x->timestamp > y->timestamp ? -1 : 1;
    if (x->session_start != y->session_start)
        return x->session_start > y->session_start ? -1 : 1;
    return strcmp(y->path, x->path);
}

TtyRecoveryItem *tty_recovery_scan(int *out_count, int *out_seen)
{
    if (out_count) *out_count = 0;
    if (out_seen) *out_seen = 0;

    char dir[1024];
    if (!tty_file_state_dir(dir, sizeof dir)) return NULL;
    char **names = NULL;
    int count = 0;
    if (!tty_file_list_dir(dir, &names, &count)) return NULL;

    TtyRecoveryItem *items = NULL;
    int used = 0, cap = 0, seen = 0;
    for (int i = 0; i < count; i++) {
        const char *suf = NULL;
        if (!rec_name_match(names[i], &suf) || strcmp(suf, ".tcr") != 0)
            continue;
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
            TtyRecoveryItem *grown = (TtyRecoveryItem *)realloc(
                items, (size_t)ncap * sizeof *grown);
            if (!grown) break;
            items = grown;
            cap = ncap;
        }
        items[used].hdr = h;
        size_t plen = strlen(path);
        if (plen >= sizeof items[used].container)
            plen = sizeof items[used].container - 1;
        memcpy(items[used].container, path, plen);
        items[used].container[plen] = '\0';
        used++;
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

void tty_recovery_scan_free(TtyRecoveryItem *items)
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
    TtyFileLock dl;
    if (!rec_dir_lock(dir, &dl)) return;
    char **names = NULL;
    int count = 0;
    if (!tty_file_list_dir(dir, &names, &count)) {
        tty_file_lock_release(&dl);
        return;
    }

    for (int i = 0; i < count; i++) {
        const char *name = names[i];
        const char *suf = NULL;
        if (!rec_name_match(name, &suf)) continue;
        char path[1400];
        int n = snprintf(path, sizeof path, "%s/%s", dir, name);
        if (n <= 0 || (size_t)n >= sizeof path) continue;

        if (strcmp(suf, ".tcr.done") == 0) {
            tty_file_remove(path);
            continue;
        }
        if (strcmp(suf, ".tcr.bad") == 0) {
            TtyFileStat st;
            if (tty_file_stat_ex(path, &st)
                && older_than(&st, now_unix, REC_BAD_MAX_AGE_S))
                tty_file_remove(path);
            continue;
        }
        if (strcmp(suf, ".tcr.lock") == 0) {
            char base[1400];
            size_t blen = strlen(name) - strlen(".lock");
            if (blen >= sizeof base) continue;
            memcpy(base, name, blen);
            base[blen] = 0;
            char base_path[1400];
            n = snprintf(base_path, sizeof base_path, "%s/%s", dir, base);
            if (n <= 0 || (size_t)n >= sizeof base_path) continue;
            TtyFileStat st;
            if (!tty_file_stat_ex(base_path, &st) || st.exists) continue;
            /* a lock held by a live instance (which may not have written
             * its container yet) is not an orphan */
            TtyFileLock lock;
            lock.fd = -1;
            if (tty_file_lock_path(path, &lock, false, false, NULL)) {
                tty_file_lock_release(&lock);
                tty_file_remove(path);
            }
            continue;
        }
        if (strncmp(suf, ".tcr.tmp.", 9) == 0) {
            TtyFileStat st;
            if (tty_file_stat_ex(path, &st)
                && older_than(&st, now_unix, REC_TMP_MAX_AGE_S))
                tty_file_remove(path);
            continue;
        }
        if (strcmp(suf, ".tcr") != 0) continue;
        if (container_is_live(path)) continue;

        TtyRecoveryHeader h;
        TtyRecStatus status = tty_recovery_peek(path, &h);
        if (status == TTY_REC_INVALID)
            tty_recovery_retire(path, "bad");
        else if (status == TTY_REC_UNSUPPORTED)
            tty_recovery_retire(path, "unsupported");
    }
    tty_file_list_free(names, count);
    tty_file_lock_release(&dl);
}

bool tty_recovery_claim_source(const char *container, TtyFileLock *lock)
{
    if (!container || !container[0] || !lock) return false;
    char lock_path[1400];
    int n = snprintf(lock_path, sizeof lock_path, "%s.lock", container);
    if (n <= 0 || (size_t)n >= sizeof lock_path) return false;
    char dir[1400];
    const char *slash = strrchr(container, '/');
    if (!slash || slash == container) {
        snprintf(dir, sizeof dir, ".");
    } else {
        size_t dlen = (size_t)(slash - container);
        if (dlen >= sizeof dir) return false;
        memcpy(dir, container, dlen);
        dir[dlen] = 0;
    }
    TtyFileLock dl;
    if (!rec_dir_lock(dir, &dl)) return false;
    lock->fd = -1;
    bool ok = tty_file_lock_path(lock_path, lock, false, true, NULL);
    tty_file_lock_release(&dl);
    return ok;
}

/* ── app layer: scheduling, flush, drop ─────────────────────────────── */

#define REC_PERIODIC_US   3000000ull
#define REC_CONTINUOUS_US 15000000ull

static size_t g_rec_periodic_max = 16u << 20;
static size_t g_rec_suspend_max = 64u << 20;
static uint64_t g_rec_timestamp;

void tty_recovery_debug_set_limits(size_t periodic, size_t suspend)
{
    if (periodic) g_rec_periodic_max = periodic;
    if (suspend) g_rec_suspend_max = suspend;
}

void tty_recovery_debug_set_timestamp(uint64_t timestamp)
{
    g_rec_timestamp = timestamp;
}

bool tty_recovery_begin(BrdTtyApp *a)
{
    if (!a) return false;
    a->rec_enabled = false;
    a->rec_drop_pending = false;
    uint64_t now = (uint64_t)time(NULL);
    char dir[1024];
    if (!tty_file_state_dir(dir, sizeof dir)) return false;
    if (!tty_file_make_dirs(dir, 0700)) {
        tty_app_notice(a, "recovery disabled: private directory required");
        return false;
    }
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
    a->rec_drop_pending = false;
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

static bool rec_drop_try(BrdTtyApp *a)
{
    if (!a->rec_enabled || !a->rec.have_lock) return true;
    if (tty_file_remove(a->rec.path)) return true;
    return tty_recovery_retire(a->rec.path, "done");
}

void tty_recovery_drop(BrdTtyApp *a)
{
    if (!a) return;
    a->rec_dirty = false;
    a->rec_due_us = 0;
    a->rec_deadline_us = 0;
    a->rec_paused16 = false;
    a->rec_write_failed = false;
    a->rec_drop_pending = !rec_drop_try(a);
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
    uint64_t stamp = g_rec_timestamp ? g_rec_timestamp : (uint64_t)time(NULL);
    bool ok = tty_recovery_write(&a->rec, a->sess.doc, &h, stamp, &err,
                                 &payload);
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
        a->rec_drop_pending = false;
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
        if (a->rec_drop_pending) {
            if (rec_drop_try(a)) a->rec_drop_pending = false;
        } else if (a->rec_dirty || a->rec_due_us || a->rec_deadline_us) {
            tty_recovery_drop(a);
        }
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
        tty_diag_eprintf("recovery: write failed (%s)\n", text);
    else
        tty_diag_eprintf("recovery: write failed (system error %u)\n",
                         (unsigned)a->rec_signal_errno);
    a->rec_signal_failed = false;
}

/* ── restore ────────────────────────────────────────────────────────── */

/* Canonical form of a requested path even when the file is already gone:
 * realpath of the file first, then of its directory plus the leaf. Header
 * paths are always canonical; a missing file must still match. */
static bool rec_request_canon(const char *requested, char *out, size_t cap)
{
    if (tty_file_canonical(requested, out, cap)) return true;
    const char *slash = strrchr(requested, '/');
    const char *leaf = slash ? slash + 1 : requested;
    if (!leaf[0]) return false;
    char dir[4096];
    if (slash) {
        size_t dlen = (size_t)(slash - requested);
        if (dlen >= sizeof dir) return false;
        memcpy(dir, requested, dlen);
        dir[dlen] = 0;
        if (!dlen) snprintf(dir, sizeof dir, "/");
    } else {
        snprintf(dir, sizeof dir, ".");
    }
    char canon_dir[4096];
    if (!tty_file_canonical(dir, canon_dir, sizeof canon_dir)) return false;
    int n = snprintf(out, cap, "%s/%s", canon_dir, leaf);
    return n > 0 && (size_t)n < cap;
}

static bool rec_path_matches(const char *requested,
                             const TtyRecoveryHeader *h)
{
    if (!h->has_path || !requested || !requested[0]) return false;
    char canon[4096];
    if (rec_request_canon(requested, canon, sizeof canon))
        return strcmp(canon, h->path) == 0;
    return strcmp(requested, h->path) == 0;
}

static void rec_time_str(uint64_t ts, char *out, size_t cap)
{
    time_t t = (time_t)ts;
    struct tm tm;
    if (localtime_r(&t, &tm))
        strftime(out, cap, "%Y-%m-%d %H:%M:%S", &tm);
    else
        snprintf(out, cap, "%llu", (unsigned long long)ts);
}

static void rec_size_str(uint64_t n, char *out, size_t cap)
{
    if (n >= (1u << 20))
        snprintf(out, cap, "%.1f MiB", (double)n / 1048576.0);
    else if (n >= 1024)
        snprintf(out, cap, "%.1f KiB", (double)n / 1024.0);
    else
        snprintf(out, cap, "%llu B", (unsigned long long)n);
}

static void rec_apply_language(BrdTtyApp *a, const TtyRecoveryHeader *h)
{
    BrdDoc *doc = a->sess.doc;
    uint8_t head[BRD_LANG_HEAD_BYTES];
    size_t n = 0;
    for (int row = 0; row < 8 && row < doc->line_count && n < sizeof head;
         row++) {
        BrdLineBytes lb = brd_doc_line_bytes(doc, row);
        size_t take = lb.len < sizeof head - n ? lb.len : sizeof head - n;
        if (take) memcpy(head + n, lb.ptr, take);
        n += take;
        if (n >= sizeof head || take < lb.len) break;
        head[n++] = '\n';
    }
    BrdLang auto_lang = a->sess.file && a->sess.file->is_binary
                            ? BRD_LANG_NONE
                            : brd_lang_detect(a->sess.has_path ? a->sess.path
                                                              : NULL,
                                              (const char *)head, n);
    a->sess.auto_lang = auto_lang;
    if (h->lang_manual && h->lang < BRD_LANG_COUNT) {
        a->sess.lang = (BrdLang)h->lang;
        a->sess.lang_manual = true;
    } else {
        a->sess.lang = auto_lang;
        a->sess.lang_manual = false;
    }
    tty_session_apply_policy(a);
}

/* A temporary claim on a foreign container; the lock file is left for
 * cleanup to reap once the container is gone. */
static void rec_source_release(const char *container, TtyFileLock *lock)
{
    (void)container;
    tty_file_lock_release(lock);
}

static bool rec_restore(BrdTtyApp *a, const char *container)
{
    TtyFileLock src;
    src.fd = -1;
    if (!tty_recovery_claim_source(container, &src)) {
        tty_app_notice(a, "recovery: container is in use");
        return false;
    }

    TtyRecoveryHeader h;
    BrdDoc *doc = NULL;
    TtyRecStatus st = tty_recovery_load(container, a->pool, &h, &doc);
    if (st != TTY_REC_OK) {
        if (st == TTY_REC_INVALID) tty_recovery_retire(container, "bad");
        else if (st == TTY_REC_UNSUPPORTED)
            tty_recovery_retire(container, "unsupported");
        else
            tty_app_notice(a, "recovery: cannot load the snapshot");
        rec_source_release(container, &src);
        return false;
    }
    brd_cells_max_prime(doc);
    tty_app_install(a, doc->file, doc, h.has_path ? h.path : NULL);

    TtySession *s = &a->sess;
    s->encoding = brd_enc_is_valid((int)h.encoding)
                      ? (BrdEncoding)h.encoding
                      : (s->file ? s->file->encoding : BRD_ENC_UTF8);
    s->bom = h.bom;
    s->eol_policy = h.eol_policy <= BRD_EOL_CRLF ? (BrdEol)h.eol_policy
                                                 : BRD_EOL_NONE;
    if (s->eol_policy != BRD_EOL_NONE && s->doc)
        (void)brd_doc_set_paste_eol(s->doc, s->eol_policy);
    s->disk = h.baseline;
    s->saved_once = false;
    s->recovered = true;
    rec_apply_language(a, &h);
    brd_edit_restore_persist(&a->edit[a->pane], &h.view,
                             &a->vp_reveal[a->pane]);
    tty_scan_prime(a);

    a->rec_dirty = true;
    bool adopted = tty_recovery_flush(a, TTY_REC_FLUSH_RESTORE);
    if (adopted) {
        if (strcmp(container, a->rec.path) != 0) {
            if (!tty_recovery_delete(container))
                tty_recovery_retire(container, "done");
        }
    } else {
        tty_app_notice(a, "recovery: restored buffer is not snapshotted");
    }
    rec_source_release(container, &src);
    a->needs_paint = true;
    return true;
}

/* Open the requested file from disk; the recovery container is deleted
 * only after the read succeeded (a failed open never loses the buffer). */
static void rec_open_disk(BrdTtyApp *a, const char *path, int encoding,
                          const char *container)
{
    TtyFileLock src;
    src.fd = -1;
    bool have_src = false;
    if (container && container[0]) {
        have_src = tty_recovery_claim_source(container, &src);
        if (!have_src) {
            tty_app_notice(a, "recovery: container is in use");
            return;
        }
    }
    bool ok = tty_session_open_file_enc(a, path, encoding);
    if (ok && have_src && strcmp(container, a->rec.path) != 0) {
        if (!tty_recovery_delete(container))
            tty_recovery_retire(container, "done");
    }
    if (have_src) rec_source_release(container, &src);
}

static bool rec_delete_container(const char *container)
{
    TtyFileLock src;
    src.fd = -1;
    if (!tty_recovery_claim_source(container, &src)) return false;
    bool ok = tty_recovery_delete(container);
    if (!ok) ok = tty_recovery_retire(container, "done");
    rec_source_release(container, &src);
    return ok;
}

static void rec_prompt_fill(BrdTtyApp *a, const TtyRecoveryItem *item,
                            const char *requested, int encoding,
                            bool from_startup)
{
    TtyRecoveryPrompt *p = &a->rec_prompt;
    memset(p, 0, sizeof *p);
    p->active = true;
    p->hdr = item->hdr;
    snprintf(p->container, sizeof p->container, "%s", item->container);
    if (requested) snprintf(p->requested, sizeof p->requested, "%s",
                            requested);
    p->encoding = encoding;
    p->from_startup = from_startup;
    p->in_app = !from_startup;

    TtyFileStat cur;
    bool stat_ok = requested && requested[0]
                && tty_file_stat_ex(requested, &cur);
    p->disk_exists = stat_ok && cur.exists;
    bool same = stat_ok && tty_file_stat_equal(&item->hdr.baseline, &cur);
    if (from_startup && !(requested && requested[0]))
        p->kind = TTY_REC_PROMPT_SINGLE;
    else
        p->kind = same ? TTY_REC_PROMPT_MATCH : TTY_REC_PROMPT_DIVERGED;
    p->button_count =
        (p->kind == TTY_REC_PROMPT_DIVERGED && !p->disk_exists) ? 2 : 3;
    p->focus = 0;
}

static TtyRecoveryItem *rec_find_match(TtyRecoveryItem *items, int count,
                                       const char *path)
{
    for (int i = 0; i < count; i++)
        if (rec_path_matches(path, &items[i].hdr)) return &items[i];
    return NULL;
}

TtyRecStartup tty_recovery_startup_prepare(BrdTtyApp *a, const char *requested)
{
    if (!a) return TTY_REC_START_NONE;
    memset(&a->rec_prompt, 0, sizeof a->rec_prompt);
    tty_recovery_list_free(a);
    if (!a->rec_enabled) return TTY_REC_START_NONE;

    int count = 0, seen = 0;
    TtyRecoveryItem *items = tty_recovery_scan(&count, &seen);
    if (!items) return TTY_REC_START_NONE;

    if (requested && requested[0]) {
        TtyRecoveryItem *hit = rec_find_match(items, count, requested);
        if (!hit) {
            tty_recovery_scan_free(items);
            return TTY_REC_START_NONE;
        }
        rec_prompt_fill(a, hit, requested, BRD_ENC_AUTO, true);
        tty_recovery_scan_free(items);
        return TTY_REC_START_PROMPT;
    }
    if (count == 1) {
        rec_prompt_fill(a, &items[0], NULL, BRD_ENC_AUTO, true);
        tty_recovery_scan_free(items);
        return TTY_REC_START_PROMPT;
    }
    a->rec_list.items = items;
    a->rec_list.count = count;
    a->rec_list.sel = 0;
    a->rec_list.top = 0;
    a->rec_list.from_startup = true;
    return TTY_REC_START_LIST;
}

void tty_recovery_startup_begin(BrdTtyApp *a)
{
    if (!a) return;
    if (a->rec_prompt.active) {
        a->mode = TTY_MODE_REC_PROMPT;
        a->needs_paint = true;
    } else if (a->rec_list.items) {
        a->mode = TTY_MODE_REC_LIST;
        a->needs_paint = true;
    }
}

void tty_recovery_open_request(BrdTtyApp *a, const char *path, int encoding)
{
    if (!a || !path) return;
    if (a->rec_enabled) {
        int count = 0, seen = 0;
        TtyRecoveryItem *items = tty_recovery_scan(&count, &seen);
        TtyRecoveryItem *hit = items ? rec_find_match(items, count, path)
                                     : NULL;
        if (hit) {
            rec_prompt_fill(a, hit, path, encoding, false);
            tty_recovery_scan_free(items);
            a->mode = TTY_MODE_REC_PROMPT;
            a->needs_paint = true;
            return;
        }
        tty_recovery_scan_free(items);
    }
    (void)tty_session_open_file_enc(a, path, encoding);
}

/* ── the 3-button prompt ────────────────────────────────────────────── */

static void rec_prompt_geom(BrdTtyApp *a, int32_t *x, int32_t *y,
                            int32_t *w, int32_t *h)
{
    *w = a->cur.cols - 4;
    if (*w > 64) *w = 64;
    if (*w < 20) *w = a->cur.cols < 4 ? 4 : a->cur.cols;
    *h = 9;
    *x = (a->cur.cols - *w) / 2;
    if (*x < 0) *x = 0;
    *y = 2;
    if (*y + *h > a->cur.rows) *y = a->cur.rows - *h;
    if (*y < 1) *y = 1;
}

static int rec_prompt_labels(const TtyRecoveryPrompt *p, const char *out[3])
{
    if (p->kind == TTY_REC_PROMPT_SINGLE) {
        out[0] = "Restore";
        out[1] = "Discard";
        out[2] = "Not now";
        return 3;
    }
    if (p->kind == TTY_REC_PROMPT_MATCH) {
        out[0] = "Restore";
        out[1] = "Discard";
        out[2] = "Cancel";
        return 3;
    }
    out[0] = "Restore Buffer";
    out[1] = "Open from Disk";
    out[2] = "Cancel";
    if (!p->disk_exists) {
        out[1] = "Cancel";
        return 2;
    }
    return 3;
}

static void rec_prompt_activate(BrdTtyApp *a, int idx)
{
    TtyRecoveryPrompt *p = &a->rec_prompt;
    if (!p->active) return;
    int last = p->button_count - 1;
    if (idx < 0 || idx > last) idx = last;

    if (idx == 0) {
        if (rec_restore(a, p->container)) {
            p->active = false;
            a->mode = TTY_MODE_NONE;
            a->needs_paint = true;
        }
        return;
    }

    bool open_disk = p->kind == TTY_REC_PROMPT_MATCH
                  || (p->kind == TTY_REC_PROMPT_DIVERGED && p->disk_exists);
    char requested[sizeof p->requested];
    char container[sizeof p->container];
    int encoding = p->encoding;
    snprintf(requested, sizeof requested, "%s", p->requested);
    snprintf(container, sizeof container, "%s", p->container);

    if (open_disk && idx == 1) {
        p->active = false;
        a->mode = TTY_MODE_NONE;
        rec_open_disk(a, requested, encoding, container);
        a->needs_paint = true;
        return;
    }
    if (p->kind == TTY_REC_PROMPT_SINGLE && idx == 1) {
        if (!rec_delete_container(container))
            tty_app_notice(a, "recovery: container is in use");
        p->active = false;
        a->mode = TTY_MODE_NONE;
        a->needs_paint = true;
        return;
    }
    /* Cancel / Not now: the container stays for a later run */
    p->active = false;
    a->mode = TTY_MODE_NONE;
    a->needs_paint = true;
}

void tty_recovery_prompt_key(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    if (!a->rec_prompt.active) return;
    if (ev->kind == BRD_TTY_EV_TEXT) {
        if (!ev->mods && ev->len == 1 && ev->bytes[0] == ' ')
            rec_prompt_activate(a, a->rec_prompt.focus);
        return;
    }
    if (ev->kind != BRD_TTY_EV_KEY) return;
    switch (ev->key) {
    case BRD_TTY_KEY_ESC:
        rec_prompt_activate(a, -1);
        return;
    case BRD_TTY_KEY_LEFT:
        a->rec_prompt.focus =
            (a->rec_prompt.focus + a->rec_prompt.button_count - 1)
            % a->rec_prompt.button_count;
        a->needs_paint = true;
        return;
    case BRD_TTY_KEY_RIGHT:
        a->rec_prompt.focus =
            (a->rec_prompt.focus + 1) % a->rec_prompt.button_count;
        a->needs_paint = true;
        return;
    case BRD_TTY_KEY_TAB:
        if (ev->mods & ~BRD_TTY_MOD_SHIFT) return;
        a->rec_prompt.focus =
            (a->rec_prompt.focus
             + (ev->mods & BRD_TTY_MOD_SHIFT
                    ? a->rec_prompt.button_count - 1
                    : 1))
            % a->rec_prompt.button_count;
        a->needs_paint = true;
        return;
    case BRD_TTY_KEY_ENTER:
        rec_prompt_activate(a, a->rec_prompt.focus);
        return;
    default:
        return;
    }
}

void tty_recovery_prompt_click(BrdTtyApp *a, int32_t row, int32_t col)
{
    if (!a->rec_prompt.active) return;
    int32_t x, y, w, h;
    rec_prompt_geom(a, &x, &y, &w, &h);
    if (row != y + 6) {
        rec_prompt_activate(a, -1);
        return;
    }
    const char *labels[3];
    int count = rec_prompt_labels(&a->rec_prompt, labels);
    int32_t at = x + 2;
    for (int i = 0; i < count; i++) {
        int32_t bw = (int32_t)strlen(labels[i]) + 4;
        if (col >= at && col < at + bw) {
            rec_prompt_activate(a, i);
            return;
        }
        at += bw + 1;
    }
    rec_prompt_activate(a, -1);
}

void tty_recovery_prompt_render(BrdTtyApp *a)
{
    TtyRecoveryPrompt *p = &a->rec_prompt;
    int32_t x, y, w, h;
    rec_prompt_geom(a, &x, &y, &w, &h);
    tty_render_fill_rect(a, y, x, h, w, BRD_TTY_COLOR_DEFAULT,
                         BRD_TTY_CF_REVERSE);
    tty_render_text_out(a, y, x + 2, "Recovery", BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_BOLD));

    char text[256];
    const char *path = p->hdr.has_path ? p->hdr.path : "untitled";
    char brief[256];
    tty_render_path_brief(path, w - 4, brief, sizeof brief);
    tty_render_text_utf8(a, y + 2, x + 2, brief, (uint32_t)strlen(brief),
                         BRD_TTY_COLOR_DEFAULT, BRD_TTY_CF_REVERSE);

    char when[32], size[32];
    rec_time_str(p->hdr.timestamp, when, sizeof when);
    rec_size_str(p->hdr.snapshot_len, size, sizeof size);
    snprintf(text, sizeof text, "%s   %s   %s", when, size,
             brd_enc_name((BrdEncoding)p->hdr.encoding));
    tty_render_text_out(a, y + 3, x + 2, text, BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_DIM));

    const char *disk = p->kind == TTY_REC_PROMPT_SINGLE
                           ? "Startup: one recovery container"
                       : p->disk_exists
                           ? (p->kind == TTY_REC_PROMPT_MATCH
                                  ? "Disk: unchanged since the snapshot"
                                  : "Disk: changed since the snapshot")
                           : "Disk: file is gone";
    tty_render_text_out(a, y + 4, x + 2, disk, BRD_TTY_COLOR_DEFAULT,
                        BRD_TTY_CF_REVERSE);

    const char *labels[3];
    int count = rec_prompt_labels(p, labels);
    int32_t at = x + 2;
    for (int i = 0; i < count; i++) {
        char label[96];
        snprintf(label, sizeof label, "[ %s ]", labels[i]);
        uint8_t flags = (uint8_t)(BRD_TTY_CF_REVERSE
                                  | (i == p->focus
                                         ? (BRD_TTY_CF_BOLD
                                            | BRD_TTY_CF_UNDERLINE)
                                         : 0));
        tty_render_text_out(a, y + 6, at, label, BRD_TTY_COLOR_DEFAULT,
                            flags);
        at += (int32_t)strlen(label) + 1;
    }
    const char *hint = p->kind == TTY_REC_PROMPT_SINGLE
                           ? "Enter: restore   Esc: not now"
                           : "Enter: restore   Esc: cancel   Tab: choose";
    tty_render_text_out(a, y + h - 1, x + 2, hint, BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_DIM));
}

/* ── the container list ─────────────────────────────────────────────── */

static void rec_list_geom(BrdTtyApp *a, int32_t *x, int32_t *y, int32_t *w,
                          int32_t *h)
{
    *w = a->cur.cols - 4;
    if (*w > 78) *w = 78;
    if (*w < 20) *w = a->cur.cols < 4 ? 4 : a->cur.cols;
    *h = a->rec_list.count + 4;
    if (*h > a->cur.rows - 4) *h = a->cur.rows - 4;
    if (*h < 6) *h = 6;
    *x = (a->cur.cols - *w) / 2;
    if (*x < 0) *x = 0;
    *y = 2;
    if (*y + *h > a->cur.rows) *y = a->cur.rows - *h;
    if (*y < 1) *y = 1;
}

void tty_recovery_list_free(BrdTtyApp *a)
{
    if (!a) return;
    tty_recovery_scan_free(a->rec_list.items);
    a->rec_list.items = NULL;
    a->rec_list.count = 0;
    a->rec_list.sel = 0;
    a->rec_list.top = 0;
    a->rec_list.from_startup = false;
}

void tty_recovery_menu_probe(BrdTtyApp *a)
{
    if (!a) return;
    a->rec_avail = false;
    if (!a->rec_enabled) return;
    int count = 0, seen = 0;
    TtyRecoveryItem *items = tty_recovery_scan(&count, &seen);
    a->rec_avail = items != NULL && count > 0;
    tty_recovery_scan_free(items);
}

void tty_recovery_list_begin(BrdTtyApp *a, bool from_startup)
{
    if (!a) return;
    tty_recovery_list_free(a);
    int count = 0, seen = 0;
    a->rec_list.items = tty_recovery_scan(&count, &seen);
    a->rec_list.count = count;
    a->rec_list.sel = 0;
    a->rec_list.top = 0;
    a->rec_list.from_startup = from_startup;
    if (!count) {
        tty_app_notice(a, "recovery: no recovery files");
        a->mode = TTY_MODE_NONE;
        a->needs_paint = true;
        return;
    }
    a->mode = TTY_MODE_REC_LIST;
    a->needs_paint = true;
}

static void rec_list_close(BrdTtyApp *a)
{
    tty_recovery_list_free(a);
    a->mode = TTY_MODE_NONE;
    a->needs_paint = true;
}

static void rec_list_restore_selected(BrdTtyApp *a)
{
    TtyRecoveryList *l = &a->rec_list;
    if (!l->items || l->sel < 0 || l->sel >= l->count) return;
    TtyRecoveryItem item = l->items[l->sel];
    if (rec_restore(a, item.container)) {
        tty_recovery_list_free(a);
        a->mode = TTY_MODE_NONE;
        a->needs_paint = true;
    }
}

void tty_recovery_list_delete_begin(BrdTtyApp *a)
{
    if (!a->rec_list.items || a->rec_list.count <= 0) return;
    a->confirm_goal = TTY_CONFIRM_RECOVERY_DELETE;
    a->mode = TTY_MODE_CONFIRM;
    a->needs_paint = true;
}

void tty_recovery_list_delete_apply(BrdTtyApp *a)
{
    TtyRecoveryList *l = &a->rec_list;
    if (!l->items || l->sel < 0 || l->sel >= l->count) {
        a->mode = TTY_MODE_NONE;
        return;
    }
    if (!rec_delete_container(l->items[l->sel].container)) {
        tty_app_notice(a, "recovery: container is in use");
        a->mode = TTY_MODE_REC_LIST;
        a->needs_paint = true;
        return;
    }
    for (int i = l->sel; i + 1 < l->count; i++)
        l->items[i] = l->items[i + 1];
    l->count--;
    if (l->sel >= l->count) l->sel = l->count > 0 ? l->count - 1 : 0;
    if (!l->count) {
        tty_recovery_list_free(a);
        a->mode = TTY_MODE_NONE;
    } else {
        a->mode = TTY_MODE_REC_LIST;
    }
    a->needs_paint = true;
}

void tty_recovery_list_key(BrdTtyApp *a, const BrdTtyEvent *ev)
{
    TtyRecoveryList *l = &a->rec_list;
    if (!l->items || !l->count) return;

    if (ev->kind == BRD_TTY_EV_TEXT) {
        if (!ev->mods && ev->len == 1 && ev->bytes[0] == 'd') {
            tty_recovery_list_delete_begin(a);
        }
        return;
    }
    if (ev->kind != BRD_TTY_EV_KEY) return;

    int32_t x, y, w, h;
    rec_list_geom(a, &x, &y, &w, &h);
    int visible = h - 3;
    switch (ev->key) {
    case BRD_TTY_KEY_ESC:
        rec_list_close(a);
        return;
    case BRD_TTY_KEY_UP:
        l->sel = (l->sel + l->count - 1) % l->count;
        a->needs_paint = true;
        return;
    case BRD_TTY_KEY_DOWN:
        l->sel = (l->sel + 1) % l->count;
        a->needs_paint = true;
        return;
    case BRD_TTY_KEY_PAGE_UP:
        l->sel -= visible;
        if (l->sel < 0) l->sel = 0;
        a->needs_paint = true;
        return;
    case BRD_TTY_KEY_PAGE_DOWN:
        l->sel += visible;
        if (l->sel >= l->count) l->sel = l->count - 1;
        a->needs_paint = true;
        return;
    case BRD_TTY_KEY_HOME:
        l->sel = 0;
        a->needs_paint = true;
        return;
    case BRD_TTY_KEY_END:
        l->sel = l->count - 1;
        a->needs_paint = true;
        return;
    case BRD_TTY_KEY_ENTER:
        rec_list_restore_selected(a);
        return;
    default:
        return;
    }
}

void tty_recovery_list_click(BrdTtyApp *a, int32_t row, int32_t col)
{
    TtyRecoveryList *l = &a->rec_list;
    if (!l->items || !l->count) return;
    int32_t x, y, w, h;
    rec_list_geom(a, &x, &y, &w, &h);
    if (col < x || col >= x + w || row < y || row >= y + h) {
        rec_list_close(a);
        return;
    }
    int idx = l->top + (row - (y + 2));
    if (row < y + 2 || idx < 0 || idx >= l->count) return;
    l->sel = idx;
    rec_list_restore_selected(a);
}

void tty_recovery_list_render(BrdTtyApp *a)
{
    TtyRecoveryList *l = &a->rec_list;
    int32_t x, y, w, h;
    rec_list_geom(a, &x, &y, &w, &h);
    tty_render_fill_rect(a, y, x, h, w, BRD_TTY_COLOR_DEFAULT,
                         BRD_TTY_CF_REVERSE);
    tty_render_text_out(a, y, x + 2, "Recovery", BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_BOLD));

    const char *right_head = "Modified             Size";
    tty_render_text_out(a, y + 1, x + 2, "Path", BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_DIM));
    tty_render_text_out(a, y + 1,
                        x + w - 2 - (int32_t)strlen(right_head), right_head,
                        BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_DIM));

    int visible = h - 3;
    if (l->sel < l->top) l->top = l->sel;
    if (l->sel >= l->top + visible) l->top = l->sel - visible + 1;
    if (l->top < 0) l->top = 0;

    for (int i = l->top; i < l->count && i < l->top + visible; i++) {
        const TtyRecoveryItem *it = &l->items[i];
        int32_t row = y + 2 + (i - l->top);
        bool sel = i == l->sel;
        uint8_t flags = (uint8_t)(BRD_TTY_CF_REVERSE
                                  | (sel ? (BRD_TTY_CF_BOLD
                                            | BRD_TTY_CF_UNDERLINE)
                                         : 0));
        char when[32], size[32];
        rec_time_str(it->hdr.timestamp, when, sizeof when);
        rec_size_str(it->hdr.snapshot_len, size, sizeof size);
        char right[80];
        snprintf(right, sizeof right, "%s  %s", when, size);
        int32_t right_cells = (int32_t)strlen(right);
        int32_t room = w - 4 - right_cells - 2;
        if (room < 8) room = 8;
        char brief[256];
        tty_render_path_brief(it->hdr.has_path ? it->hdr.path : "untitled",
                              room, brief, sizeof brief);
        tty_render_text_utf8(a, row, x + 2, brief,
                             (uint32_t)strlen(brief), BRD_TTY_COLOR_DEFAULT,
                             flags);
        tty_render_text_out(a, row, x + w - 2 - right_cells, right,
                            BRD_TTY_COLOR_DEFAULT, flags);
    }

    const char *hint = "Enter: restore   d: discard   Esc: not now   Up/Down: select";
    tty_render_text_out(a, y + h - 1, x + 2, hint, BRD_TTY_COLOR_DEFAULT,
                        (uint8_t)(BRD_TTY_CF_REVERSE | BRD_TTY_CF_DIM));
}


