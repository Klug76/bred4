#pragma once
#include <windows.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "core/brd_file.h"
#include "core/brd_file_error.h"
#include "core/brd_update.h"

/*
 * win_file_io.h — file reads, faithful writes and staleness checks.
 *
 * Document saves go through win_file_write_atomic(): the bytes land in
 * "<path>.tmp" beside the target, are flushed, and ReplaceFileW swaps the
 * file object in. The temp carries the target's DACL from creation, and
 * ReplaceFileW merges the remaining attributes, streams and timestamps
 * (on Windows 7 SACL/SACL resource attributes are not merged). A failed save
 * leaves the original intact. A target with several hard links, a reparse
 * point, no room for a temp name or a directory that denies siblings is
 * written in place instead: replacing it would break the other names or is
 * impossible. An in-place write first copies the target to "<path>.bk<8hex>"
 * and restores it when the write fails; when no safety copy can be created
 * (no room for a name or the directory denies it) the write proceeds and
 * logs a warning.
 */

/* Stat snapshot for "file changed on disk". The first three fields are the
 * persisted baseline; volume/index are captured from a handle on fixed or
 * ramdisk media and compared only when both sides know them, so a recovery
 * baseline read from a container stays on the soft path. An in-place rewrite
 * of the same size with a restored mtime is indistinguishable without
 * reading the file; FILE_BASIC_INFO.ChangeTime was measured not to change on
 * such a write and is not used. */
typedef struct {
    bool        exists;
    size_t      size;
    FILETIME    mtime;
    uint32_t    volume;     /* volume serial number */
    uint64_t    index;      /* file index */
    bool        identity;   /* volume/index captured from a handle */
    bool        strict_ok;  /* captured on fixed/ramdisk media */
} WinFileStat;

/* Handle-derived identity used by the elevated-save handoff. */
typedef struct {
    bool     exists;
    uint64_t size;
    uint64_t mtime;      /* FILETIME as u64 */
    uint32_t volume;
    uint64_t index;      /* nFileIndexHigh << 32 | nFileIndexLow */
    DWORD    attrs;
} WinFileIdentity;

bool win_file_identity_get(const WCHAR *path, WinFileIdentity *out,
                           DWORD *out_err);
bool win_file_identity_equal(const WinFileIdentity *a,
                             const WinFileIdentity *b);

typedef enum {
    WIN_FILE_WRITE_OK = 0,
    WIN_FILE_WRITE_CHANGED,
    WIN_FILE_WRITE_READ_ONLY,
    WIN_FILE_WRITE_FAILED,
} WinFileVerifiedWriteResult;

/* Child-side write: verify the baseline through one handle, write through
 * that handle (or ReplaceFileW with it held open for single-link files),
 * and report the resulting identity. Target/ACL checks are the caller's. */
WinFileVerifiedWriteResult win_file_write_verified(
    const WCHAR *path, const uint8_t *bytes, size_t len,
    bool target_existed, const WinFileIdentity *baseline,
    DWORD *out_err, WinFileIdentity *out_final);

/* Reads the whole file; *out is malloc'd with 2 null-pad bytes. Returns
 * false on any error, including BRD_MAX_FILE_SIZE overflow. out_stat (may
 * be NULL) receives the stat captured from the same handle, so the
 * baseline describes the bytes actually read. out_err (may be NULL)
 * receives the Win32 error that caused a failure. */
bool win_file_read_bytes(const WCHAR *path, uint8_t **out, size_t *out_len,
                         WinFileStat *out_stat, DWORD *out_err);

/* Same, but a file larger than max_len is refused before the buffer is
 * allocated: *out stays NULL and out_err becomes ERROR_FILE_TOO_LARGE. */
bool win_file_read_bytes_capped(const WCHAR *path, size_t max_len,
                                uint8_t **out, size_t *out_len,
                                WinFileStat *out_stat, DWORD *out_err);

/* Atomic replace of `path`. On any failure the original file is untouched
 * and the temp file is removed. Targets that cannot be replaced (hard
 * links, reparse points) and directories that refuse a temp file fall back
 * to a direct write: the save still happens, atomicity does not. The direct
 * fallback is also used when neither the long nor the compact temp name fits
 * under MAX_PATH, and when the directory denies creating a sibling (ACL).
 * The write is flushed before the temp is installed.
 * out_err (may be NULL) receives the Win32 error that prevented the
 * operation; 0 on success. A failed direct fallback reports its own error,
 * not the temp-stage error that triggered the fallback. */
bool win_file_write_atomic(const WCHAR *path, const uint8_t *bytes,
                           size_t len, DWORD *out_err);

/* Reserves a sibling temp name for a producer that writes the file itself
 * (a print driver): "<path>.<pid>.<tick>.<n>.tmp" is created empty with
 * CREATE_NEW and closed, so the producer cannot overwrite a user file.
 * The caller commits or discards it after the producer finishes. */
bool win_file_temp_reserve(const WCHAR *path, WCHAR out[MAX_PATH],
                           DWORD *out_err);

/* Installs a finished temp at `path`: ReplaceFileW when the target exists
 * (metadata merge), MoveFileExW otherwise. A failed install removes the
 * temp and reports the error. */
bool win_file_temp_commit(const WCHAR *tmp, const WCHAR *path,
                          DWORD *out_err);

/* Shared install path used by win_file_write_atomic() and
 * win_file_temp_commit(): ReplaceFileW first, then a plain
 * MoveFileExW(REPLACE_EXISTING|WRITE_THROUGH) fallback for shares and file
 * systems that do not support ReplaceFileW (metadata is lost). Exposed for
 * the fake-ops fallback test. */
typedef struct {
    BOOL (*replace)(const WCHAR *target, const WCHAR *temp, DWORD flags);
    BOOL (*move)(const WCHAR *temp, const WCHAR *target, DWORD flags);
} WinFileCommitOps;

/* prefer_replace_err chooses the error reported when both steps fail: the
 * atomic save keeps the ReplaceFileW code (sharing/access semantics), the
 * temp-commit caller keeps the fallback move code. */
bool win_file_commit_temp(const WCHAR *tmp, const WCHAR *path,
                          const WinFileCommitOps *ops, bool prefer_replace_err,
                          DWORD *out_err);

/* Removes a temp file; a missing file is not an error. */
void win_file_temp_discard(const WCHAR *tmp);

/* Direct single-buffer write into the path's own file object
 * (TRUNCATE_EXISTING, share read-only). NOT atomic: for callers that write
 * their own temp and rename it (recovery, MRU settings). out_err as above. */
bool win_file_write_bytes_direct(const WCHAR *path, const uint8_t *bytes,
                                 size_t len, DWORD *out_err);

/* Same, but the payload is a sequence of buffers — recovery writes its
 * header and the document blob without joining them in memory. */
typedef struct {
    const uint8_t *bytes;
    size_t         len;
} WinFilePart;

bool win_file_write_parts_direct(const WCHAR *path, const WinFilePart *parts,
                                 size_t count, DWORD *out_err);

/* ── user-facing error taxonomy ─────────────────────────────────────── */

/* Native Win32 code -> portable kind. The enum lives in the core so TTY
 * and mac can map their errno/NSError to the same categories. */
BrdFileErrorKind win_file_error_kind(DWORD err);

/* Fixed English reason for the toast, e.g. "the file is in use by another
 * program". Unmapped codes become "system error <N>". No FormatMessageW:
 * the text must not depend on the OS UI language. */
void win_file_error_text(DWORD err, WCHAR *out, size_t cap);

/* Short ASCII token for logs; NULL for an unmapped code. */
const char *win_file_error_tag(DWORD err);

/* "lead (reason): brief-path" for a toast. The reason goes before the path
 * so a long path cannot hide it; the path is shortened by win_path_brief. */
void win_file_error_message(const WCHAR *lead, const WCHAR *path,
                            DWORD err, WCHAR *out, size_t cap);

WinFileStat win_file_stat(const WCHAR *path);

/* Stat that tells a missing file apart from a failed stat: returns false
 * when the file exists but could not be queried (sharing violation,
 * access denied); *out then keeps the "not present" baseline. */
bool win_file_stat_ex(const WCHAR *path, WinFileStat *out);

bool win_file_stat_equal(const WinFileStat *a, const WinFileStat *b);

/* True when the path exists and is a directory. One attribute query;
 * callers gate it on the media class so remote/removable media is not
 * touched from the UI thread. */
bool win_path_is_directory(const WCHAR *path);

/* Creates the directory and any missing parents. An existing directory
 * is success; a non-directory at the path is failure. */
bool win_file_dir_ensure(const WCHAR *dir);

/* Canonical absolute path: GetFullPathNameW, then the final name through
 * the open handle (8.3 names, symlinks, junctions); the \\?\ prefix is
 * stripped. A missing file falls back to the lexical path. Empty input
 * yields an empty canonical string (NoName). */
bool win_path_canonical(const WCHAR *path, WCHAR out[MAX_PATH]);

/* Absolute path with slashes normalized and the \\?\ prefix stripped.
 * Purely lexical: does not open the file, so it is safe on sleeping or
 * disconnected media. Empty input yields an empty string. */
bool win_path_lexical(const WCHAR *path, WCHAR out[MAX_PATH]);

/* True for a drive-absolute (C:\dir) or UNC (\\server\share\...) path.
 * Rejects drive-relative (C:dir), root-relative (\dir) and device paths
 * (\\.\, \\?\). Purely lexical. */
bool win_path_is_absolute_lexical(const WCHAR *path);

/* Display form for menus and the window title. Paths up to max_chars are
 * returned unchanged; longer ones keep the head and the tail with the
 * middle replaced by "...", e.g. "e:\work\WebGLTem...\site\index.html":
 * the tail starts at a component boundary and always contains the leaf,
 * the head ends inside a dropped directory when the budget allows. */
void win_path_brief(const WCHAR *path, size_t max_chars, WCHAR out[MAX_PATH]);

/* Media class of an absolute lexical path. UNC paths (both slash forms)
 * are recognized without touching the network; drive letters go through
 * GetDriveTypeW, which reads the mount manager, not the media. Safe for
 * a pre-open policy decision on a path normalized by win_path_lexical;
 * the class never reads the media itself. */
typedef enum {
    WIN_PATH_MEDIA_FIXED = 0,
    WIN_PATH_MEDIA_REMOVABLE,
    WIN_PATH_MEDIA_REMOTE,
    WIN_PATH_MEDIA_RAMDISK,
    WIN_PATH_MEDIA_OTHER,
} WinPathMedia;

WinPathMedia win_path_media_class(const WCHAR *path);

/* True for media where an MRU entry is allowed (fixed/ramdisk). */
bool win_path_media_store_allowed(const WCHAR *path);

/* False for remote paths (UNC and mapped network drives) and for empty
 * paths: the activation stat would block on a dead redirector. Extended
 * local paths (\\?\C:\...) stay checkable; only \\?\UNC\ is remote. */
bool win_file_stat_worth_checking(const WCHAR *path);

/* Opens a plain https:// URL in the default browser. Rejects other schemes,
 * control characters, empty and overly long input; this is the only place
 * where the shell is asked to launch anything. */
bool win_open_url(const WCHAR *url);

/* Replaces the executable at `path` with `bytes`: writes a unique ".new"
 * sibling, flushes it, checks its VERSIONINFO against `expected`, re-checks
 * under the install lock that the target is older than `expected` (and has a
 * readable version), then renames the old file to a unique ".old" and the new
 * one into place, rolling back when the second rename fails. A lock file in
 * the same directory serializes concurrent installs; stale ".old-*" and
 * ".new-*" siblings are swept under that lock, only while the target exists.
 * When the rollback fails the verified ".new-*" copy is kept. If deleting
 * the displaced ".old-*" fails (the running image stays mapped), the deletion
 * is best-effort scheduled for reboot when elevated; a write-protected
 * directory keeps the file until the next elevated update sweeps it. The
 * caller verifies the bytes before calling. `out_err` may be
 * WIN_FILE_E_NOT_NEWER or WIN_FILE_E_ROLLBACK_KEPT. */
bool win_file_replace_exe(const WCHAR *path, const uint8_t *bytes, size_t len,
                          const BrdUpdateVersion *expected, DWORD *out_err);

/* Private error codes of the updater file operations. */
#define WIN_FILE_E_NOT_NEWER     ((DWORD)0x20000010u)
#define WIN_FILE_E_ROLLBACK_KEPT ((DWORD)0x20000011u)

/* Numeric VERSIONINFO of a PE file; false when the file has none. */
bool win_file_version(const WCHAR *path, BrdUpdateVersion *out);

/* Sweeps "<path>.old-*" (mtime is the old image's, so no age gate) and
 * "<path>.new-*" older than an hour, under the install lock; only while
 * `path` exists. Startup entry: one non-blocking lock attempt, no wait.
 * Failures are ignored: a running image or a read-only folder keeps them. */
void win_file_cleanup_update_files(const WCHAR *path);

/* Test seams for the updater replacement: override VERSIONINFO lookup (used
 * by both the new-file and the target check) and the three renames. */
typedef bool (*WinFileVersionHook)(const WCHAR *path, BrdUpdateVersion *out);
void win_file_debug_set_version_hook(WinFileVersionHook hook);
typedef BOOL (*WinFileMoveHook)(const WCHAR *from, const WCHAR *to,
                                DWORD *err);
void win_file_debug_set_move_hook(WinFileMoveHook hook);
typedef BOOL (*WinFileRebootDeleteHook)(const WCHAR *path, DWORD flags,
                                        DWORD *err);
void win_file_debug_set_reboot_delete_hook(WinFileRebootDeleteHook hook);
void win_file_debug_set_old_delete_fail(DWORD err);

/* Test seam: the Nth WriteFile of a direct write fails (-1 = never). */
void win_file_debug_set_write_fail_after(int writes);

/* Deletes stale temp siblings left by a crashed save or print job: names of
 * the exact generated shape ("<path>.<digits>.<digits>.<digits>.tmp", or
 * "<dir>\\.b4<leaf>.tmp" for this path) older than a day, on fixed or ramdisk
 * media only. User files that merely end in ".tmp" are not matched; failures
 * are ignored. Runs at most once per document per process, from the UI
 * thread. */
void win_file_cleanup_temps(const WCHAR *path);

/* Test seam: the temp name chosen for `path` on `attempt`. *out_fixed is true
 * when the deterministic compact sibling name was used; false when neither
 * form fits under MAX_PATH. */
bool win_file_temp_name_debug(const WCHAR *path, unsigned attempt,
                              WCHAR out[MAX_PATH], bool *out_fixed);