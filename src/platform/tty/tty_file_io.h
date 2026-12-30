#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/*
 * tty_file_io.h — the file-system owner of the TTY target: reading a
 * document the user asked for, faithful atomic saves and staleness
 * snapshots. Every direct FS call of src/platform/tty lives here
 * (tests/check_fs_policy_tty.cmake enforces it). Paths are UTF-8 bytes.
 */

typedef struct {
    bool     exists;
    uint64_t size;
    uint64_t mtime_ns;
} TtyFileStat;

/* Reads the whole file; *out is malloc'd with 2 null-pad bytes (the
 * brd_file_from_mem contract). Fails on BRD_MAX_FILE_SIZE overflow.
 * out_stat (may be NULL) receives the fstat captured from the same
 * handle, so the baseline describes the bytes actually read. out_errno
 * (may be NULL) receives errno. */
bool tty_file_read_bytes(const char *path, uint8_t **out, size_t *out_len,
                         TtyFileStat *out_stat, uint32_t *out_errno);

typedef enum {
    TTY_FILE_WRITE_OK = 0,
    TTY_FILE_WRITE_NOT_DURABLE,   /* renamed, directory fsync failed */
    TTY_FILE_WRITE_FAILED
} TtyFileWriteResult;

typedef enum {
    TTY_FILE_REFUSE_NONE = 0,
    TTY_FILE_REFUSE_OWNER,
    TTY_FILE_REFUSE_GROUP,
    TTY_FILE_REFUSE_MODE,
    TTY_FILE_REFUSE_ACL,
    TTY_FILE_REFUSE_XATTR,
    TTY_FILE_REFUSE_HARDLINK,
    TTY_FILE_REFUSE_SPECIAL,
    TTY_FILE_REFUSE_SECURITY,
    TTY_FILE_REFUSE_UNREADABLE,
    TTY_FILE_REFUSE_CHANGED
} TtyFileRefuseReason;

/* Atomic replace of `path`: the bytes land in a temp file beside the
 * target (mkstemp), are fsynced, and rename(2) swaps the name in. An
 * existing regular file keeps its owner, group, mode, ACLs and xattrs:
 * the temp file is compared with the original after applying them and
 * the original is rechecked before rename; any mismatch refuses the
 * write. A symlink stays a symlink (the write goes to its target); the
 * directory is fsynced. Hard links and special/security attributes are
 * refused. NOT_DURABLE means the rename happened but the directory sync
 * failed (the new file may not survive a crash). On failure the original
 * file is untouched, the temp file removed, and *out_errno (may be NULL)
 * receives the OS error. */
TtyFileWriteResult tty_file_write_atomic_ex(const char *path,
                                            const uint8_t *bytes, size_t len,
                                            uint32_t *out_errno);
TtyFileWriteResult tty_file_write_atomic_reason(const char *path,
                                                const uint8_t *bytes,
                                                size_t len,
                                                uint32_t *out_errno,
                                                TtyFileRefuseReason *out_refuse);
bool tty_file_write_atomic(const char *path, const uint8_t *bytes,
                           size_t len, uint32_t *out_errno);

/* Test seams: fail the directory fsync / mkstemp / remove / rename. */
void tty_file_debug_set_dir_sync_fail(int err);
void tty_file_debug_set_mkstemp_fail(int err);
void tty_file_debug_set_read_cap(size_t bytes);
void tty_file_debug_set_remove_fail(int err);
void tty_file_debug_set_move_fail(int err);
void tty_file_debug_set_meta_mismatch(bool on);
void tty_file_debug_set_meta_change_before_rename(bool on);

/* Direct single-buffer truncate-and-write into the path's own file
 * object. NOT atomic: for callers that write their own temp file and
 * rename it (recovery, MRU settings). */
bool tty_file_write_direct(const char *path, const uint8_t *bytes,
                           size_t len);

/* One private temp file for a job (print spooling): mkstemp under
 * TMPDIR, mode 0600, closed. `path` receives the name for the child
 * process; false + *out_errno on failure (path emptied). */
bool tty_file_temp_write(const uint8_t *bytes, size_t len, char *path,
                         size_t cap, uint32_t *out_errno);

/* Best-effort unlink of a temp file created above. */
void tty_file_temp_cleanup(const char *path);

/* Stat that tells a missing file apart from a failed stat: returns
 * false when the file exists but could not be queried (permission
 * denied); *out then keeps the "not present" baseline. */
bool tty_file_stat_ex(const char *path, TtyFileStat *out);

bool tty_file_stat_equal(const TtyFileStat *a, const TtyFileStat *b);

/* Resolve the first usable helper candidate: absolute path, regular file,
 * executable via access(2), not group/other writable. Missing candidates
 * are skipped; a present but untrusted or unreadable one fails closed. */
bool tty_file_find_helper(const char *const *candidates, char *out,
                          size_t cap, uint32_t *out_errno);

/* Canonical absolute path (realpath): symlinks, "."/".." and the volume's
 * stored name case. Call it only for a file that is being opened or
 * saved; MRU entries are compared as stored strings and never resolved. */
bool tty_file_canonical(const char *path, char *out, size_t cap);

/* True when the host compares file names case-insensitively by default
 * (macOS APFS/HFS+); false on Linux. No filesystem access. */
bool tty_file_names_fold_case(void);

/* true when the path names a directory (completion appends '/'). */
bool tty_file_is_dir(const char *path);

/* Sorted entry names of a directory (no "." and ".."): a malloc'd array
 * of malloc'd strings; free with tty_file_list_free. false = opendir
 * failed. */
bool tty_file_list_dir(const char *path, char ***out_names, int *out_count);
void tty_file_list_free(char **names, int count);

/* ${XDG_CONFIG_HOME:-$HOME/.config}/bred4 into out. false = neither
 * variable is set. */
bool tty_file_config_dir(char *out, uint32_t cap);

/* Recovery store directory: BRED4_RECOVERY_DIR when set and non-empty,
 * otherwise ${XDG_STATE_HOME:-$HOME/.local/state}/bred4/recovery. */
bool tty_file_state_dir(char *out, uint32_t cap);

/* mkdir -p: missing parents 0755, the final component with final_mode.
 * true also when the whole path already exists. */
bool tty_file_make_dirs(const char *path, uint32_t final_mode);

/* Private two-part atomic write for the recovery store: a temp file
 * beside the target (mkstemp, mode 0600 via fchmod), header then payload,
 * fsync, and rename(2) over the name. A symlink at the target is replaced
 * as a link, never followed; the target's old mode is not preserved. */
bool tty_file_write_atomic_private(const char *path, const uint8_t *hdr,
                                   size_t hdr_len, const uint8_t *body,
                                   size_t body_len, uint32_t *out_errno);

/* Whole-file read for the recovery store: refuses non-regular files and
 * symlinks (O_NOFOLLOW), and any file above max bytes (EFBIG) before
 * allocating. Same 2-NUL padding as tty_file_read_bytes. */
bool tty_file_read_limited(const char *path, size_t max, uint8_t **out,
                           size_t *out_len, TtyFileStat *out_stat,
                           uint32_t *out_errno);

/* First min(size, cap) bytes into a caller buffer, for recovery headers.
 * Same non-regular/symlink refusal as tty_file_read_limited. */
bool tty_file_read_prefix(const char *path, size_t cap, uint8_t *out,
                          size_t *out_len, TtyFileStat *out_stat);

/* unlink(2); a missing file counts as success. */
bool tty_file_remove(const char *path);

/* rename(2); an existing target is replaced, the error is left in errno. */
bool tty_file_move(const char *from, const char *to);

/* mkdir(0755); true also when it already exists. */
bool tty_file_make_dir(const char *path);

/* Cross-process lock for the read-merge-write state files. The lock file
 * is <dir>/state.lock; acquire creates the directory and waits up to one
 * second. Not reentrant: one lock per commit, no nested acquire. */
typedef struct {
    int fd;
} TtyFileLock;

bool tty_file_lock_acquire(const char *dir, TtyFileLock *lock);
bool tty_file_lock_acquire_timeout(const char *dir, TtyFileLock *lock,
                                   int wait_ms);
/* Non-blocking variant for contention tests; false when already held. */
bool tty_file_lock_try_acquire(const char *dir, TtyFileLock *lock);
void tty_file_lock_release(TtyFileLock *lock);

/* flock(2) on an arbitrary file (the recovery claim). create=false only
 * probes an existing lock file. out_exists (may be NULL) tells a missing
 * lock file apart from one that is present but held/not openable. */
bool tty_file_lock_path(const char *path, TtyFileLock *lock, bool wait,
                        bool create, bool *out_exists);

/* "~" and "~/..." expand from $HOME; other input copies verbatim
 * (false = the "~user" form or a too-small buffer). */
bool tty_file_expand_path(const char *in, char *out, uint32_t cap);

/* ── elevated-save filesystem primitives (Linux; stubs elsewhere) ───── */

/* Full identity of a regular file: the elevated baseline and the final
 * state after temp+rename. Times are nanoseconds since the epoch. */
typedef struct {
    uint64_t dev;
    uint64_t ino;
    uint64_t size;
    int64_t  mtime_ns;
    int64_t  ctime_ns;
    uint32_t mode;   /* full st_mode */
    uint32_t uid;
    uint32_t gid;
    uint32_t nlink;
} TtyFileIdent;

bool tty_file_ident_equal(const TtyFileIdent *a, const TtyFileIdent *b);

typedef enum {
    TTY_ELEV_GUARD_OK = 0,
    TTY_ELEV_GUARD_NOT_ELIGIBLE,  /* missing, unreadable target, euid==0 */
    TTY_ELEV_GUARD_NOT_REGULAR,
    TTY_ELEV_GUARD_HARDLINK,
    TTY_ELEV_GUARD_SPECIAL,       /* 07000 or capability/ima/evm xattrs */
    TTY_ELEV_GUARD_READONLY_MODE,
    TTY_ELEV_GUARD_READONLY_FS,
    TTY_ELEV_GUARD_IMMUTABLE,
    TTY_ELEV_GUARD_UNTRUSTED_DIR, /* ancestor not root-owned or g/o-writable */
    TTY_ELEV_GUARD_ERROR
} TtyElevGuard;

/* Resolve to the canonical path (realpath), walk the canonical ancestors
 * through openat(O_PATH|O_DIRECTORY|O_NOFOLLOW) requiring root ownership
 * and no group/other write, stat the target, then apply the target guard
 * (regular, single link, no special bits/security xattrs, writable mode,
 * writable FS, not immutable). Immutable/xattr checks run when the file
 * can be opened read-only; otherwise the child repeats them. */
TtyElevGuard tty_file_elev_preflight(const char *path, char *out_canon,
                                     size_t canon_cap,
                                     TtyFileIdent *out_ident,
                                     uint32_t *out_errno);

/* Same trusted walk and guard on an already canonical path (fresh
 * baseline immediately before spawning sudo). */
TtyElevGuard tty_file_elev_check_path(const char *canon,
                                      TtyFileIdent *out_ident,
                                      uint32_t *out_errno);

/* Child side: trusted walk on the canonical path, opens the parent
 * directory fd and the target (O_NOFOLLOW|O_NONBLOCK, no O_CREAT), returns
 * dirfd/basefd/leaf/identity. The caller compares the baseline and then
 * runs tty_file_elev_guard_target on the open fd. */
TtyElevGuard tty_file_elev_open_target(const char *canon, int *out_dirfd,
                                       int *out_basefd, char *out_leaf,
                                       size_t leaf_cap,
                                       TtyFileIdent *out_ident,
                                       uint32_t *out_errno);

/* Target guard on an open fd: regular, single link, no special bits or
 * security xattrs, writable mode, writable FS, not immutable. */
TtyElevGuard tty_file_elev_guard_target(int base_fd, const TtyFileIdent *id,
                                        uint32_t *out_errno);

/* Revalidate the leaf and the open base fd against the baseline. False +
 * *out_errno = ESTALE on any mismatch/missing target, otherwise the
 * syscall errno. */
bool tty_file_elev_revalidate(int dir_fd, int base_fd, const char *leaf,
                              const TtyFileIdent *baseline,
                              uint32_t *out_errno);

typedef enum {
    TTY_ELEV_WRITE_OK = 0,
    TTY_ELEV_WRITE_CHANGED,
    TTY_ELEV_WRITE_VERIFY_FAILED,
    TTY_ELEV_WRITE_FAILED,
    TTY_ELEV_WRITE_NOT_DURABLE
} TtyElevWriteResult;

/* Copy base_fd's exact xattr set onto temp_fd, remove extras and verify
 * the refreshed sets and values (Linux; stub elsewhere). */
bool tty_file_elev_copy_xattrs(int base_fd, int temp_fd,
                               uint32_t *out_errno);

/* Write `bytes` to a temp file beside the baseline inode, copy metadata
 * (uid/gid from baseline, mode & 0777, exact xattr set), verify the temp
 * SHA, revalidate the target, renameat and fsync the directory. On every
 * failure before rename the temp file is unlinked and the target is
 * untouched. `out_sha` is the SHA-256 of the final content through the
 * open fd; `out_final` is the final identity (after rename when OK or
 * NOT_DURABLE). */
TtyElevWriteResult tty_file_elev_write(int dir_fd, int base_fd,
                                       const char *leaf,
                                       const TtyFileIdent *baseline,
                                       const uint8_t *bytes, size_t len,
                                       const uint8_t sha[32],
                                       TtyFileIdent *out_final,
                                       uint8_t out_sha[32],
                                       uint32_t *out_errno);

typedef enum {
    TTY_ELEV_RB_MATCH = 0,
    TTY_ELEV_RB_UNVERIFIED_STAT,     /* open denied, stat matched final */
    TTY_ELEV_RB_UNVERIFIED_NO_STAT,  /* open and stat denied */
    TTY_ELEV_RB_MISMATCH,
    TTY_ELEV_RB_ERROR
} TtyElevReadback;

/* Parent read-back after a child commit: open the canonical target with
 * O_NOFOLLOW, compare identity with the child's final stat and content
 * with the payload. When the parent cannot open the file but the stat
 * matches it returns UNVERIFIED_STAT; when even the stat is denied it
 * returns UNVERIFIED_NO_STAT. */
TtyElevReadback tty_file_elev_readback(const char *canon,
                                       const uint8_t *bytes, size_t len,
                                       const TtyFileIdent *final_ident,
                                       uint32_t *out_errno);

/* Private runtime socket directory (0700) and socket path (<=107 bytes).
 * Prefers a mkdtemp subdirectory under $XDG_RUNTIME_DIR when that is
 * owned by euid and mode 0700, otherwise /tmp/bred4-elevate.XXXXXX. */
bool tty_file_elev_socket_create(char *out_dir, size_t dir_cap,
                                 char *out_sock, size_t sock_cap,
                                 uint32_t *out_errno);
bool tty_file_elev_socket_chmod(const char *sock, uint32_t *out_errno);
/* Child-side check: sock sits in a real directory (not a symlink) owned by
 * one uid, mode 0700, as a socket of the same owner, mode 0600. *out_owner
 * receives the directory/socket owner for the peer-credential check. */
bool tty_file_elev_socket_verify(const char *sock, uint32_t *out_owner,
                                 uint32_t *out_errno);
void tty_file_elev_socket_cleanup(const char *dir, const char *sock);

/* /dev/tty for the elevated child prompt. */
int  tty_file_open_tty(uint32_t *out_errno);
bool tty_file_tty_available(void);

/* Absolute path of the running binary; false when /proc/self/exe cannot
 * be resolved or ends with " (deleted)". */
bool tty_file_self_exe(char *out, size_t cap, uint32_t *out_errno);

/* The running binary must be root-owned with a root-owned, non-writable
 * chain of real directories and no ACL write grant for another principal. */
bool tty_file_self_exe_trusted(char *out, size_t cap, uint32_t *out_errno);

/* Same trust check for an arbitrary canonicalized executable path. */
bool tty_file_exec_path_trusted(const char *path, char *out, size_t cap,
                                uint32_t *out_errno);

/* Test seam: true when a POSIX ACL blob grants write or is malformed. */
bool tty_file_acl_has_write(const uint8_t *acl, size_t len);

/* Validate a fixed sudo candidate: regular file, st_uid == 0, S_ISUID,
 * no group/other write (symlinks are followed by stat). */
bool tty_file_validate_sudo(const char *path, uint32_t *out_errno);
