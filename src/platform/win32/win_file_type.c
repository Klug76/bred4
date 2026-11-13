#include "win_file_type.h"
#include <stddef.h>
#include <wchar.h>
#include <string.h>

static const WinFileType k_types[] = {
    { L".md",   BRD_ENC_UTF8,  L"UTF-8",   WIN_TYPE_BOM_UNUSUAL },
    { L".json", BRD_ENC_UTF8,  L"UTF-8",   WIN_TYPE_BOM_UNUSUAL },
    { L".yml",  BRD_ENC_UTF8,  L"UTF-8",   WIN_TYPE_BOM_UNUSUAL },
    { L".yaml", BRD_ENC_UTF8,  L"UTF-8",   WIN_TYPE_BOM_UNUSUAL },
    { L".ps1",  BRD_ENC_UTF8,  L"UTF-8",   WIN_TYPE_BOM_ANY },
    { L".psm1", BRD_ENC_UTF8,  L"UTF-8",   WIN_TYPE_BOM_ANY },
    { L".psd1", BRD_ENC_UTF8,  L"UTF-8",   WIN_TYPE_BOM_ANY },
    { L".reg",  BRD_ENC_UTF8,  L"UTF-8",   WIN_TYPE_BOM_ANY },
    { L".cmake", BRD_ENC_UTF8, L"UTF-8",   WIN_TYPE_BOM_ANY },
    { L".bat",  BRD_ENC_CP866, L"OEM-866", WIN_TYPE_BOM_ANY },
    { L".cmd",  BRD_ENC_CP866, L"OEM-866", WIN_TYPE_BOM_ANY },
};

static const WinFileType k_none = {
    NULL, BRD_ENC_AUTO, NULL, WIN_TYPE_BOM_ANY
};

const WinFileType *win_file_type(const WCHAR *path)
{
    if (!path) return &k_none;
    const WCHAR *dot = wcsrchr(path, L'.');
    if (!dot || !dot[1]) return &k_none;
    for (size_t i = 0; i < sizeof k_types / sizeof *k_types; i++)
        if (_wcsicmp(dot, k_types[i].ext) == 0)
            return &k_types[i];
    return &k_none;
}

static BrdEncHint hint_of(BrdEncoding enc)
{
    switch (enc) {
    case BRD_ENC_UTF8:  return BRD_HINT_UTF8;
    case BRD_ENC_CP866: return BRD_HINT_CP866;
    default:            return BRD_HINT_NONE;
    }
}

BrdEncHint win_file_type_hint(const WCHAR *path)
{
    return hint_of(win_file_type(path)->encoding);
}
