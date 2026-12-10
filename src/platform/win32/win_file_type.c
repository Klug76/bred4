#include "win_file_type.h"
#include "core/brd_file_types.h"
#include <stddef.h>
#include <stdbool.h>
#include <wchar.h>

static const WinFileType k_none = {
    BRD_ENC_AUTO, NULL, WIN_TYPE_BOM_ANY
};

static const WCHAR *enc_name(BrdEncoding enc)
{
    switch (enc) {
    case BRD_ENC_UTF8:  return L"UTF-8";
    case BRD_ENC_CP866: return L"OEM-866";
    default:            return NULL;
    }
}

/* Copies the ASCII extension of a wide path (with the dot) into out.
 * Non-ASCII extensions cannot match the generated table. */
static bool ext_ascii(const WCHAR *path, char *out, size_t cap)
{
    if (!path || cap < 2)
        return false;
    const WCHAR *dot = wcsrchr(path, L'.');
    if (!dot || !dot[1])
        return false;
    const WCHAR *sep = wcsrchr(path, L'/');
    const WCHAR *bs = wcsrchr(path, L'\\');
    if (!sep || (bs && bs > sep))
        sep = bs;
    if (sep && dot < sep)
        return false;
    size_t n = 0;
    for (const WCHAR *p = dot; *p; p++) {
        if (*p < 0x20 || *p > 0x7E || n + 1 >= cap)
            return false;
        out[n++] = (char)*p;
    }
    out[n] = 0;
    return true;
}

#if defined(_MSC_VER)
#define WIN_FILE_TYPE_TLS __declspec(thread)
#else
#define WIN_FILE_TYPE_TLS _Thread_local
#endif

static WIN_FILE_TYPE_TLS WinFileType t;

const WinFileType *win_file_type(const WCHAR *path)
{
    char ext[24];
    if (!ext_ascii(path, ext, sizeof ext))
        return &k_none;
    const BrdFileType *ft = brd_file_type_for_ext(ext);
    if (ft->encoding == BRD_ENC_AUTO)
        return &k_none;
    t.encoding = ft->encoding;
    t.encoding_name = enc_name(ft->encoding);
    t.bom = ft->bom == BRD_BOM_UNUSUAL ? WIN_TYPE_BOM_UNUSUAL
                                       : WIN_TYPE_BOM_ANY;
    return &t;
}

BrdEncHint win_file_type_hint(const WCHAR *path)
{
    char ext[24];
    if (!ext_ascii(path, ext, sizeof ext))
        return BRD_HINT_NONE;
    return brd_file_hint_for_path(ext);
}
