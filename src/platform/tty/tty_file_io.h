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

/* Atomic replace of `path`: the bytes land in a temp file beside the
 * target (mkstemp), are fsynced, and rename(2) swaps the name in. An
 * existing file keeps its mode; a symlink stays a symlink (the write
 * goes to its target); the directory is fsynced. On any failure the
 * original file is untouched, the temp file removed, and *out_errno
 * (may be NULL) receives the OS error. */
bool tty_file_write_atomic(const char *path, const uint8_t *bytes,
                           size_t len, uint32_t *out_errno);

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
 * is <dir>/state.lock; acquire creates the directory and blocks. Not
 * reentrant: one lock per commit, no nested acquire. */
typedef struct {
    int fd;
} TtyFileLock;

bool tty_file_lock_acquire(const char *dir, TtyFileLock *lock);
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
