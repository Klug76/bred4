#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * brd_update.h — update-check logic: version ordering, release selection from
 * the GitHub releases JSON, signed manifest validation and release-note
 * rendering. Pure logic: no I/O, no platform headers.
 */

#define BRD_UPDATE_TAG_MAX 64
#define BRD_UPDATE_ASSET_MAX 96
#define BRD_UPDATE_NOTES_MAX 4096
#define BRD_UPDATE_MAX_CANDIDATES 8

/* Numeric X.Y.Z. A pre-release suffix (X.Y.Z-suffix) is parsed so such tags
 * and manifests can be recognized and rejected; only strict X.Y.Z releases
 * are offered for update and installed. */
typedef struct {
    uint32_t major;
    uint32_t minor;
    uint32_t patch;
    bool     suffix;
} BrdUpdateVersion;

bool brd_update_version_parse(const char *text, size_t len,
                              BrdUpdateVersion *out);
int  brd_update_version_compare(BrdUpdateVersion a, BrdUpdateVersion b);

typedef struct {
    BrdUpdateVersion version;
    char tag[BRD_UPDATE_TAG_MAX];
} BrdUpdateCandidate;

typedef struct {
    BrdUpdateCandidate items[BRD_UPDATE_MAX_CANDIDATES];
    uint32_t count;
} BrdUpdateCandidates;

/* Parses the /releases array and keeps non-draft entries whose tag is
 * strictly newer than `current_version`, newest first. Tags with a
 * pre-release suffix are skipped. Returns false on malformed JSON or an
 * unparsable current version. */
bool brd_update_releases_select(const char *json, size_t len,
                                const char *current_version,
                                BrdUpdateCandidates *out);

/* Release body of the entry with `tag`, rendered by
 * brd_update_notes_sanitize. False when the tag is absent, the body is empty
 * or the notes marker section is missing. */
bool brd_update_notes_for_tag(const char *json, size_t len, const char *tag,
                              char *out, size_t cap);

/* True when the release with `tag` carries both `bred4-win64.manifest` and
 * `bred4-win64.manifest.sig`; other releases are skipped by the updater. */
bool brd_update_release_signed(const char *json, size_t len, const char *tag);

/* Copies the `browser_download_url` of `asset_name` inside the release with
 * `tag`. Only https URLs without control characters are accepted; false when
 * the release, the asset or the URL is absent, the URL is not https, does not
 * fit into `cap`, or the JSON is invalid. */
bool brd_update_asset_url(const char *json, size_t len, const char *tag,
                          const char *asset_name, char *out, size_t cap);

/* Extracts the <!-- bred4:update-notes --> section of a release body and
 * renders it as plain text with CRLF line ends: headings stripped, bullets
 * become U+2022, backticks and emphasis markers removed, links turned into
 * "text (url)", blank lines collapsed. Truncates at a line boundary when the
 * result exceeds `cap`; `out` is always NUL-terminated. */
bool brd_update_notes_sanitize(const char *body, size_t len,
                               char *out, size_t cap);

typedef enum {
    BRD_UPDATE_MANIFEST_OK = 0,
    BRD_UPDATE_MANIFEST_MALFORMED,
    BRD_UPDATE_MANIFEST_UNSUPPORTED,
    BRD_UPDATE_MANIFEST_BAD_FIELD
} BrdUpdateManifestStatus;

typedef struct {
    uint32_t schema;
    BrdUpdateVersion version;
    char     asset[BRD_UPDATE_ASSET_MAX];
    uint64_t size;
    uint8_t  sha256[32];
} BrdUpdateManifest;

/* Validates schema/product/arch, version, the asset name
 * (bred4-<version>-windows-x64.exe), size (1 byte..64 MiB) and the SHA-256
 * hex string. Signature verification is done by the platform. */
BrdUpdateManifestStatus brd_update_manifest_parse(const char *json, size_t len,
                                                  BrdUpdateManifest *out);

/* True when the parsed manifest describes an installable release: its
 * version is strict X.Y.Z without a pre-release suffix. */
bool brd_update_manifest_installable(const BrdUpdateManifest *m);
