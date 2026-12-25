#include "utest.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/brd_doc.h"
#include "core/brd_save.h"
#include "core/brd_wrap.h"
#include "core/flo_pool.h"
#include "platform/tty/tty_file_io.h"
#include "platform/tty/tty_recovery.h"
#include "test_vmem.h"

/*
 * TCR4 store alone: header round trip, corruption classes, claim/liveness,
 * scan ordering and cleanup. No BrdTtyApp, no terminal — the scheduling and
 * restore UI are covered by test_tty_app.
 */

typedef struct {
    char dir[256];
} TempDir;

static bool td_make(TempDir *td)
{
    const char *base = getenv("TMPDIR");
    if (!base || !*base) base = "/tmp";
    snprintf(td->dir, sizeof td->dir, "%s/bred4-tty-rec-XXXXXX", base);
    return mkdtemp(td->dir) != NULL;
}

static const char *td_path(TempDir *td, const char *name, char *buf,
                           size_t cap)
{
    snprintf(buf, cap, "%s/%s", td->dir, name);
    return buf;
}

static void use_dir(TempDir *td)
{
    setenv("BRED4_RECOVERY_DIR", td->dir, 1);
}

static BrdDoc *make_doc(FloPool *pool)
{
    BrdDoc *doc = brd_doc_new(pool);
    if (!doc) return NULL;
    BrdEditInfo ei;
    int row = 0, col = 0;
    static const uint8_t text[] = "hello\nworld";
    if (!brd_doc_insert_bytes(doc, 0, 0, text, sizeof text - 1, &ei, &row,
                              &col)) {
        brd_doc_close(doc);
        return NULL;
    }
    return doc;
}

static void close_doc(BrdDoc *doc)
{
    if (!doc) return;
    brd_file_close(doc->file);
    brd_doc_close(doc);
}

static void fill_header(TtyRecoveryHeader *h, const char *path)
{
    memset(h, 0, sizeof *h);
    brd_view_persist_init(&h->view);
    h->has_path = path != NULL;
    if (path) snprintf(h->path, sizeof h->path, "%s", path);
    h->encoding = BRD_ENC_CP1251;
    h->bom = false;
    h->eol_policy = BRD_EOL_LF;
    h->lang = BRD_LANG_CPP;
    h->lang_manual = true;
    h->view.flags = BRD_VIEW_HAS_CARET | BRD_VIEW_HAS_CELL
                  | BRD_VIEW_HAS_SOURCE | BRD_VIEW_HAS_SCROLL;
    h->view.caret_row = 1;
    h->view.caret_col = 2;
    h->view.caret_cell = 2;
    h->view.src_off = 7;
    h->view.src_line_off = 6;
    h->view.caret_affinity = BRD_WRAP_AFFINITY_START;
    h->view.h_scroll = 3;
    h->view.v_scroll = 1;
    h->baseline.exists = true;
    h->baseline.size = 42;
    h->baseline.mtime_ns = 1234567890123ull;
}

static bool same_header(const TtyRecoveryHeader *a, const TtyRecoveryHeader *b)
{
    return a->timestamp == b->timestamp
        && a->session_start == b->session_start
        && a->encoding == b->encoding
        && a->lang == b->lang
        && a->eol_policy == b->eol_policy
        && a->bom == b->bom
        && a->lang_manual == b->lang_manual
        && a->has_path == b->has_path
        && strcmp(a->path, b->path) == 0
        && a->view.flags == b->view.flags
        && a->view.caret_row == b->view.caret_row
        && a->view.caret_col == b->view.caret_col
        && a->view.caret_cell == b->view.caret_cell
        && a->view.src_off == b->view.src_off
        && a->view.src_line_off == b->view.src_line_off
        && a->view.src_at_eol == b->view.src_at_eol
        && a->view.caret_affinity == b->view.caret_affinity
        && a->view.h_scroll == b->view.h_scroll
        && a->view.v_scroll == b->view.v_scroll
        && a->baseline.exists == b->baseline.exists
        && a->baseline.size == b->baseline.size
        && a->baseline.mtime_ns == b->baseline.mtime_ns
        && a->snapshot_len == b->snapshot_len;
}

static uint8_t *serialize_doc(BrdDoc *doc, size_t *out_len)
{
    BrdSaveOpts opts = { BRD_ENC_UTF8, BRD_EOL_NONE, false };
    BrdSaveStats stats;
    return brd_doc_serialize(doc, &opts, out_len, &stats);
}

UTEST(TtyRecovery, HeaderAndPayloadRoundTrip)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    use_dir(&td);
    FloPool *pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = make_doc(pool);
    ASSERT_TRUE(doc != NULL);

    TtyRecoveryClaim claim;
    ASSERT_TRUE(tty_recovery_claim(&claim, 1000000));
    ASSERT_TRUE(claim.have_lock);

    TtyRecoveryHeader h;
    fill_header(&h, "/tmp/note.txt");
    uint32_t err = 0;
    ASSERT_TRUE(tty_recovery_write(&claim, doc, &h, 1100000, &err, NULL));
    ASSERT_EQ(0u, err);

    TtyRecoveryHeader got;
    ASSERT_EQ(TTY_REC_OK, tty_recovery_peek(claim.path, &got));
    h.timestamp = 1100000;
    h.session_start = 1000000;
    h.pid = got.pid;
    h.snapshot_len = got.snapshot_len;
    ASSERT_TRUE(same_header(&h, &got));

    BrdDoc *back = NULL;
    ASSERT_EQ(TTY_REC_OK, tty_recovery_load(claim.path, pool, &got, &back));
    ASSERT_TRUE(back != NULL);
    size_t a_len = 0, b_len = 0;
    uint8_t *a = serialize_doc(doc, &a_len);
    uint8_t *b = serialize_doc(back, &b_len);
    ASSERT_TRUE(a != NULL && b != NULL);
    ASSERT_EQ(a_len, b_len);
    ASSERT_EQ(0, memcmp(a, b, a_len));
    free(a);
    free(b);
    close_doc(back);

    tty_recovery_release(&claim);
    close_doc(doc);
    flo_pool_destroy(pool);
}

UTEST(TtyRecovery, HeaderCorruptionAndVersion)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    use_dir(&td);
    FloPool *pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = make_doc(pool);
    ASSERT_TRUE(doc != NULL);

    TtyRecoveryClaim claim;
    ASSERT_TRUE(tty_recovery_claim(&claim, 1000000));
    TtyRecoveryHeader h;
    fill_header(&h, NULL);
    ASSERT_TRUE(tty_recovery_write(&claim, doc, &h, 1100000, NULL, NULL));

    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_limited(claim.path, 1u << 20, &bytes, &len,
                                      NULL, NULL));
    ASSERT_TRUE(len > 140);

    /* an unknown version is reported before the CRC so a newer container
     * is quarantined as .unsupported, not .bad */
    uint8_t *copy = (uint8_t *)malloc(len);
    ASSERT_TRUE(copy != NULL);
    memcpy(copy, bytes, len);
    copy[4] = 2;
    ASSERT_TRUE(tty_file_write_direct(claim.path, copy, len));
    TtyRecoveryHeader got;
    ASSERT_EQ(TTY_REC_UNSUPPORTED, tty_recovery_peek(claim.path, &got));

    /* a flipped header byte fails the CRC */
    memcpy(copy, bytes, len);
    copy[20] ^= 0x40;
    ASSERT_TRUE(tty_file_write_direct(claim.path, copy, len));
    ASSERT_EQ(TTY_REC_INVALID, tty_recovery_peek(claim.path, &got));

    /* a truncated payload no longer matches snapshot_len */
    ASSERT_TRUE(tty_file_write_direct(claim.path, bytes, len - 1));
    ASSERT_EQ(TTY_REC_INVALID, tty_recovery_peek(claim.path, &got));

    free(copy);
    free(bytes);
    tty_recovery_release(&claim);
    close_doc(doc);
    flo_pool_destroy(pool);
}

UTEST(TtyRecovery, ScanSkipsLiveAndOrders)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    use_dir(&td);
    FloPool *pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = make_doc(pool);
    ASSERT_TRUE(doc != NULL);

    TtyRecoveryClaim a, b;
    ASSERT_TRUE(tty_recovery_claim(&a, 1000));
    ASSERT_TRUE(tty_recovery_claim(&b, 1000));
    ASSERT_TRUE(strcmp(a.path, b.path) != 0);
    TtyRecoveryHeader h;
    fill_header(&h, "/tmp/a.txt");
    ASSERT_TRUE(tty_recovery_write(&a, doc, &h, 3000, NULL, NULL));
    fill_header(&h, "/tmp/b.txt");
    ASSERT_TRUE(tty_recovery_write(&b, doc, &h, 2000, NULL, NULL));

    int count = 0, seen = 0;
    ASSERT_TRUE(tty_recovery_scan(&count, &seen) == NULL);
    ASSERT_EQ(0, count);

    tty_recovery_release(&a);
    tty_recovery_release(&b);
    TtyRecoveryItem *items = tty_recovery_scan(&count, &seen);
    ASSERT_TRUE(items != NULL);
    ASSERT_EQ(2, count);
    ASSERT_EQ(2, seen);
    ASSERT_EQ(3000ull, items[0].hdr.timestamp);   /* newest first */
    ASSERT_EQ(2000ull, items[1].hdr.timestamp);
    ASSERT_EQ(0, strcmp(items[0].hdr.path, "/tmp/a.txt"));
    tty_recovery_scan_free(items);

    close_doc(doc);
    flo_pool_destroy(pool);
}

UTEST(TtyRecovery, ClaimSourceRejectsLiveOwner)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    use_dir(&td);
    TtyRecoveryClaim live;
    ASSERT_TRUE(tty_recovery_claim(&live, 1000));

    TtyFileLock lock;
    lock.fd = -1;
    ASSERT_FALSE(tty_recovery_claim_source(live.path, &lock));
    ASSERT_EQ(-1, lock.fd);

    TtyFileLock free_lock;
    free_lock.fd = -1;
    char other[1200];
    snprintf(other, sizeof other, "%s/rec-777-1000.tcr", td.dir);
    ASSERT_TRUE(tty_recovery_claim_source(other, &free_lock));
    ASSERT_TRUE(free_lock.fd >= 0);
    tty_file_lock_release(&free_lock);
    tty_recovery_release(&live);
}

UTEST(TtyRecovery, CleanupQuarantinesAndSweeps)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    use_dir(&td);
    FloPool *pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = make_doc(pool);
    ASSERT_TRUE(doc != NULL);
    TtyRecoveryClaim claim;
    ASSERT_TRUE(tty_recovery_claim(&claim, 1000));
    TtyRecoveryHeader h;
    fill_header(&h, "/tmp/keep.txt");
    ASSERT_TRUE(tty_recovery_write(&claim, doc, &h, 1000, NULL, NULL));
    tty_recovery_release(&claim);

    char p[400];
    ASSERT_TRUE(tty_file_write_direct(td_path(&td, "rec-10-1000.tcr.tmp.ABC",
                                              p, sizeof p),
                                      (const uint8_t *)"tmp", 3));
    ASSERT_TRUE(tty_file_write_direct(td_path(&td, "rec-11-1000.tcr.bad", p,
                                              sizeof p),
                                      (const uint8_t *)"bad", 3));
    ASSERT_TRUE(tty_file_write_direct(td_path(&td, "rec-12-1000.tcr.done", p,
                                              sizeof p),
                                      (const uint8_t *)"done", 4));
    ASSERT_TRUE(tty_file_write_direct(td_path(&td, "rec-13-1000.tcr", p,
                                              sizeof p),
                                      (const uint8_t *)"not a container", 15));
    /* foreign names in the directory must never be touched */
    ASSERT_TRUE(tty_file_write_direct(td_path(&td, "x.tcr.tmp.ABC", p,
                                              sizeof p),
                                      (const uint8_t *)"tmp", 3));
    ASSERT_TRUE(tty_file_write_direct(td_path(&td, "y.tcr.bad", p,
                                              sizeof p),
                                      (const uint8_t *)"bad", 3));
    ASSERT_TRUE(tty_file_write_direct(td_path(&td, "z.tcr.done", p,
                                              sizeof p),
                                      (const uint8_t *)"done", 4));

    TtyFileStat tmp_st;
    ASSERT_TRUE(tty_file_stat_ex(td_path(&td, "rec-10-1000.tcr.tmp.ABC", p,
                                         sizeof p), &tmp_st));
    ASSERT_TRUE(tmp_st.exists);
    uint64_t base = tmp_st.mtime_ns / 1000000000ull;
    tty_recovery_cleanup(base + 25ull * 3600ull);

    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(td_path(&td, "rec-10-1000.tcr.tmp.ABC", p,
                                         sizeof p), &st));
    ASSERT_FALSE(st.exists);
    ASSERT_TRUE(tty_file_stat_ex(td_path(&td, "rec-12-1000.tcr.done", p,
                                         sizeof p), &st));
    ASSERT_FALSE(st.exists);
    ASSERT_TRUE(tty_file_stat_ex(td_path(&td, "rec-11-1000.tcr.bad", p,
                                         sizeof p), &st));
    ASSERT_TRUE(st.exists);
    ASSERT_TRUE(tty_file_stat_ex(td_path(&td, "rec-13-1000.tcr.bad", p,
                                         sizeof p), &st));
    ASSERT_TRUE(st.exists);
    ASSERT_TRUE(tty_file_stat_ex(td_path(&td, "rec-13-1000.tcr", p, sizeof p),
                                 &st));
    ASSERT_FALSE(st.exists);
    ASSERT_TRUE(tty_file_stat_ex(td_path(&td, "x.tcr.tmp.ABC", p, sizeof p),
                                 &st));
    ASSERT_TRUE(st.exists);
    ASSERT_TRUE(tty_file_stat_ex(td_path(&td, "y.tcr.bad", p, sizeof p),
                                 &st));
    ASSERT_TRUE(st.exists);
    ASSERT_TRUE(tty_file_stat_ex(td_path(&td, "z.tcr.done", p, sizeof p),
                                 &st));
    ASSERT_TRUE(st.exists);

    /* the valid container survived both sweeps */
    int count = 0;
    TtyRecoveryItem *items = tty_recovery_scan(&count, NULL);
    ASSERT_TRUE(items != NULL);
    ASSERT_EQ(1, count);
    ASSERT_EQ(0, strcmp(items[0].hdr.path, "/tmp/keep.txt"));
    tty_recovery_scan_free(items);

    tty_recovery_cleanup(base + 31ull * 86400ull);
    ASSERT_TRUE(tty_file_stat_ex(td_path(&td, "rec-11-1000.tcr.bad", p,
                                         sizeof p), &st));
    ASSERT_FALSE(st.exists);
    ASSERT_TRUE(tty_file_stat_ex(td_path(&td, "y.tcr.bad", p, sizeof p), &st));
    ASSERT_TRUE(st.exists);

    close_doc(doc);
    flo_pool_destroy(pool);
}

UTEST(TtyRecovery, SymlinkNeverFollowed)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    use_dir(&td);
    char victim[300], link[300];
    td_path(&td, "victim.txt", victim, sizeof victim);
    td_path(&td, "rec-evil.tcr", link, sizeof link);
    ASSERT_TRUE(tty_file_write_direct(victim, (const uint8_t *)"original", 8));
    ASSERT_EQ(0, symlink(victim, link));

    TtyRecoveryHeader h;
    ASSERT_EQ(TTY_REC_IO, tty_recovery_peek(link, &h));

    uint32_t err = 0;
    ASSERT_TRUE(tty_file_write_atomic_private(link, (const uint8_t *)"h", 1,
                                               (const uint8_t *)"body", 4,
                                               &err));
    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_limited(victim, 1024, &bytes, &len, NULL,
                                      NULL));
    ASSERT_EQ(8u, len);
    ASSERT_EQ(0, memcmp(bytes, "original", 8));
    free(bytes);

    /* the write replaced the link itself with a regular file */
    ASSERT_EQ(TTY_REC_INVALID, tty_recovery_peek(link, &h));
}

UTEST(TtyRecovery, CleanupSweepsOrphanLocks)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    use_dir(&td);
    FloPool *pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = make_doc(pool);
    ASSERT_TRUE(doc != NULL);
    TtyRecoveryClaim claim;
    ASSERT_TRUE(tty_recovery_claim(&claim, 5000));
    TtyRecoveryHeader h;
    fill_header(&h, "/tmp/keep.txt");
    ASSERT_TRUE(tty_recovery_write(&claim, doc, &h, 5000, NULL, NULL));
    char container_lock[1300];
    snprintf(container_lock, sizeof container_lock, "%s.lock", claim.path);
    tty_recovery_release(&claim);

    /* a lock file whose container still exists survives the sweep */
    TtyFileLock lock;
    ASSERT_TRUE(tty_file_lock_path(container_lock, &lock, false, true, NULL));
    tty_file_lock_release(&lock);

    /* an orphan lock (no container) is removed */
    char orphan[1300];
    snprintf(orphan, sizeof orphan, "%s/rec-4242-4242.tcr.lock", td.dir);
    ASSERT_TRUE(tty_file_lock_path(orphan, &lock, false, true, NULL));
    tty_file_lock_release(&lock);

    tty_recovery_cleanup(5000 + 30ull * 86400ull);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(container_lock, &st));
    ASSERT_TRUE(st.exists);
    ASSERT_TRUE(tty_file_stat_ex(orphan, &st));
    ASSERT_FALSE(st.exists);

    close_doc(doc);
    flo_pool_destroy(pool);
}

UTEST(TtyRecovery, CleanupKeepsLiveLockWithoutContainer)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    use_dir(&td);
    FloPool *pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = make_doc(pool);
    ASSERT_TRUE(doc != NULL);

    TtyRecoveryClaim claim;
    ASSERT_TRUE(tty_recovery_claim(&claim, 5000));
    /* no container yet: cleanup must still see the held lock */
    tty_recovery_cleanup(5000 + 365ull * 86400ull);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(claim.lock_path, &st));
    ASSERT_TRUE(st.exists);

    TtyRecoveryHeader h;
    fill_header(&h, "/tmp/live.txt");
    ASSERT_TRUE(tty_recovery_write(&claim, doc, &h, 5000, NULL, NULL));
    int count = 0;
    ASSERT_TRUE(tty_recovery_scan(&count, NULL) == NULL);
    ASSERT_EQ(0, count);
    tty_recovery_release(&claim);

    close_doc(doc);
    flo_pool_destroy(pool);
}

UTEST(TtyRecovery, ReleaseLeavesLockForCleanup)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    use_dir(&td);
    TtyRecoveryClaim claim;
    ASSERT_TRUE(tty_recovery_claim(&claim, 1234));
    char lock_path[1400];
    snprintf(lock_path, sizeof lock_path, "%s", claim.lock_path);
    tty_recovery_release(&claim);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(lock_path, &st));
    ASSERT_TRUE(st.exists);
    tty_recovery_cleanup(1234);
    ASSERT_TRUE(tty_file_stat_ex(lock_path, &st));
    ASSERT_FALSE(st.exists);
}

UTEST(TtyRecovery, LoadRejectsTruncatedBody)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    use_dir(&td);
    FloPool *pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = make_doc(pool);
    ASSERT_TRUE(doc != NULL);
    TtyRecoveryClaim claim;
    ASSERT_TRUE(tty_recovery_claim(&claim, 1000));
    TtyRecoveryHeader h;
    fill_header(&h, "/tmp/trunc.txt");
    ASSERT_TRUE(tty_recovery_write(&claim, doc, &h, 1100, NULL, NULL));

    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(claim.path, &st));
    ASSERT_TRUE(st.size > 140);
    tty_file_debug_set_read_cap((size_t)st.size - 2);
    TtyRecoveryHeader got;
    BrdDoc *back = NULL;
    ASSERT_NE(TTY_REC_OK, tty_recovery_load(claim.path, pool, &got, &back));
    ASSERT_TRUE(back == NULL);
    tty_file_debug_set_read_cap(0);
    ASSERT_EQ(TTY_REC_OK, tty_recovery_load(claim.path, pool, &got, &back));
    ASSERT_TRUE(back != NULL);
    if (back) close_doc(back);
    tty_recovery_release(&claim);
    close_doc(doc);
    flo_pool_destroy(pool);
}

UTEST(TtyRecovery, LiveUnsupportedContainerNotRetired)
{
    TempDir td;
    ASSERT_TRUE(td_make(&td));
    use_dir(&td);
    FloPool *pool = flo_pool_create(8, test_vmem_ops());
    ASSERT_TRUE(pool != NULL);
    BrdDoc *doc = make_doc(pool);
    ASSERT_TRUE(doc != NULL);
    TtyRecoveryClaim claim;
    ASSERT_TRUE(tty_recovery_claim(&claim, 1000));
    TtyRecoveryHeader h;
    fill_header(&h, "/tmp/live-ver.txt");
    ASSERT_TRUE(tty_recovery_write(&claim, doc, &h, 1100, NULL, NULL));

    uint8_t *bytes = NULL;
    size_t len = 0;
    ASSERT_TRUE(tty_file_read_limited(claim.path, 1u << 20, &bytes, &len,
                                      NULL, NULL));
    ASSERT_TRUE(len > 8);
    bytes[4] = 2;   /* an unsupported container version */
    ASSERT_TRUE(tty_file_write_direct(claim.path, bytes, len));
    free(bytes);

    tty_recovery_cleanup(1200);
    TtyFileStat st;
    ASSERT_TRUE(tty_file_stat_ex(claim.path, &st));
    ASSERT_TRUE(st.exists);
    char unsup[1400];
    snprintf(unsup, sizeof unsup, "%s.unsupported", claim.path);
    ASSERT_TRUE(tty_file_stat_ex(unsup, &st));
    ASSERT_FALSE(st.exists);

    tty_recovery_release(&claim);
    tty_recovery_cleanup(1200);
    ASSERT_TRUE(tty_file_stat_ex(claim.path, &st));
    ASSERT_FALSE(st.exists);
    ASSERT_TRUE(tty_file_stat_ex(unsup, &st));
    ASSERT_TRUE(st.exists);

    close_doc(doc);
    flo_pool_destroy(pool);
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
    return utest_main(argc, argv);
}
