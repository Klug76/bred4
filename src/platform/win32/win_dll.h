#pragma once
#include <windows.h>
#include <string.h>

/*
 * Loads a DLL from the system directory by absolute path. The loader does
 * not search the current directory or PATH, so a planted DLL cannot win;
 * unlike LOAD_LIBRARY_SEARCH_SYSTEM32 this also works on Win7 without
 * KB2533623. Returns NULL on failure.
 */
static inline HMODULE win_load_system_dll(const WCHAR *name)
{
    if (!name || !name[0]) return NULL;
    WCHAR dir[MAX_PATH];
    const UINT cap = (UINT)(sizeof dir / sizeof dir[0]);
    const UINT n = GetSystemDirectoryW(dir, cap);
    if (n == 0 || n >= cap) return NULL;
    WCHAR path[MAX_PATH];
    const size_t dlen = wcslen(dir);
    const size_t nlen = wcslen(name);
    if (dlen + 1u + nlen >= (sizeof path / sizeof path[0]))
        return NULL;
    memcpy(path, dir, dlen * sizeof(WCHAR));
    path[dlen] = L'\\';
    memcpy(path + dlen + 1, name, (nlen + 1u) * sizeof(WCHAR));
    return LoadLibraryExW(path, NULL, 0);
}
