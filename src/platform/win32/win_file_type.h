#pragma once
#include <windows.h>
#include "core/brd_detect.h"

/*
 * win_file_type.h — the extension table behind the encoding expectation.
 * Detection takes its hint, the open dialog its display name, and the
 * save path its encoding/BOM policy; adding a type is one table entry.
 */

typedef enum {
    WIN_TYPE_BOM_ANY = 0,     /* no BOM convention for this type */
    WIN_TYPE_BOM_UNUSUAL,     /* a BOM is out of place for this type */
} WinTypeBomPolicy;

typedef struct {
    const WCHAR      *ext;
    BrdEncoding       encoding;       /* BRD_ENC_AUTO: no expectation */
    const WCHAR      *encoding_name;
    WinTypeBomPolicy  bom;
} WinFileType;

/* Static entry for the path's extension; unknown paths get a NONE entry. */
const WinFileType *win_file_type(const WCHAR *path);

/* Detector hint derived from the expected encoding. */
BrdEncHint win_file_type_hint(const WCHAR *path);
