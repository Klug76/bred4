#define _CRT_SECURE_NO_WARNINGS
#include "win_recovery_spawn.h"
#include "win_log.h"
#include <string.h>
#include <wchar.h>

int win_recovery_child_file(WCHAR out[MAX_PATH])
{
    if (!out) return -1;
    out[0] = 0;
    DWORD n = GetEnvironmentVariableW(BRED4_RECOVERY_ENV, out, MAX_PATH);
    if (n == 0) return 0;
    SetEnvironmentVariableW(BRED4_RECOVERY_ENV, NULL);
    if (n >= MAX_PATH) {
        out[0] = 0;
        return -1;
    }
    if (!win_recovery_claim_path_valid(out)) {
        win_log(WIN_LOG_WARN, "recovery: rejected claim path: %ls", out);
        out[0] = 0;
        return -1;
    }
    return 1;
}

DWORD win_recovery_child_parent(void)
{
    WCHAR buf[32];
    DWORD n = GetEnvironmentVariableW(BRED4_RECOVERY_PARENT_ENV, buf,
                                      ARRAYSIZE(buf));
    if (n == 0 || n >= ARRAYSIZE(buf)) {
        SetEnvironmentVariableW(BRED4_RECOVERY_PARENT_ENV, NULL);
        return 0;
    }
    SetEnvironmentVariableW(BRED4_RECOVERY_PARENT_ENV, NULL);

    WCHAR *end = NULL;
    unsigned long pid = wcstoul(buf, &end, 10);
    if (!end || *end || pid == 0) return 0;
    return (DWORD)pid;
}

bool win_recovery_spawn(const WCHAR *claim)
{
    if (!claim || !claim[0]) return false;

    WCHAR exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    WCHAR cmd[MAX_PATH + 3];
    int k = (n > 0 && n < MAX_PATH)
          ? swprintf_s(cmd, ARRAYSIZE(cmd), L"\"%ls\"", exe) : -1;
    if (k <= 0) {
        win_log(WIN_LOG_ERROR, "recovery: no exe path (err %lu)",
                GetLastError());
        WCHAR back[MAX_PATH];
        win_recovery_unclaim(claim, back);
        return false;
    }

    if (!SetEnvironmentVariableW(BRED4_RECOVERY_ENV, claim)) {
        win_log(WIN_LOG_ERROR, "recovery: env failed (err %lu)",
                GetLastError());
        WCHAR back[MAX_PATH];
        win_recovery_unclaim(claim, back);
        return false;
    }

    /* The child shows itself below the window that started the fan-out;
     * the pid is stable where a raw hwnd is not worth serializing. */
    WCHAR parent[32];
    int plen = swprintf(parent, ARRAYSIZE(parent), L"%lu",
                        (unsigned long)GetCurrentProcessId());
    if (plen > 0)
        SetEnvironmentVariableW(BRED4_RECOVERY_PARENT_ENV, parent);

    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNOACTIVATE;
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));

    BOOL ok = CreateProcessW(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL,
                             &si, &pi);
    DWORD err = ok ? 0 : GetLastError();
    SetEnvironmentVariableW(BRED4_RECOVERY_ENV, NULL);
    SetEnvironmentVariableW(BRED4_RECOVERY_PARENT_ENV, NULL);
    if (ok) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        win_log(WIN_LOG_INFO, "recovery: spawned %ls", claim);
        return true;
    }

    win_log(WIN_LOG_WARN, "recovery: spawn failed (err %lu): %ls",
            err, claim);
    WCHAR back[MAX_PATH];
    win_recovery_unclaim(claim, back);
    return false;
}

int win_recovery_spawn_all(WinRecoverySpawnFn spawn)
{
    if (!spawn) return 0;
    int spawned = 0;
    WCHAR claim[MAX_PATH];
    while (win_recovery_claim_next(NULL, claim)) {
        if (!spawn(claim)) break;
        spawned++;
    }
    return spawned;
}
