#define _CRT_SECURE_NO_WARNINGS
#include "win_dlg_system.h"
#include "win_log.h"

#include <commdlg.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <wchar.h>

static bool ensure_ole()
{
    static bool tried = false;
    static HRESULT hr = E_FAIL;
    if (!tried) {
        tried = true;
        hr = CoInitializeEx(nullptr,
                            COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (FAILED(hr))
            win_log(WIN_LOG_WARN,
                    "system dialog: CoInitializeEx failed 0x%08lX",
                    (unsigned long)hr);
        else
            win_log(WIN_LOG_DEBUG, "system dialog: COM initialized");
    }
    return SUCCEEDED(hr);
}

static void set_initial_folder(IFileDialog *dialog, const WCHAR *dir)
{
    if (!dialog || !dir || !dir[0]) return;
    IShellItem *folder = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(dir, nullptr,
                                               IID_PPV_ARGS(&folder)))
        && folder) {
        dialog->SetFolder(folder);
        folder->Release();
    }
}

static WinDlgSysResult copy_result(IFileDialog *dialog, WCHAR *out,
                                   size_t cap)
{
    IShellItem *item = nullptr;
    if (FAILED(dialog->GetResult(&item)) || !item) return WIN_DLG_SYS_FAIL;
    PWSTR path = nullptr;
    HRESULT hr = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
    item->Release();
    if (FAILED(hr) || !path) return WIN_DLG_SYS_FAIL;

    size_t len = wcslen(path);
    WinDlgSysResult result = WIN_DLG_SYS_OK;
    if (len >= cap) {
        win_log(WIN_LOG_WARN, "system dialog: path too long (%Iu)", len);
        result = WIN_DLG_SYS_TOO_LONG;
    } else {
        wcsncpy(out, path, cap - 1);
        out[cap - 1] = 0;
    }
    CoTaskMemFree(path);
    return result;
}

extern "C" WinDlgSysResult win_dlg_sys_open(HWND owner, WCHAR *out_path,
                                            size_t cap,
                                            const WCHAR *initial_dir)
{
    if (!out_path || cap == 0) return WIN_DLG_SYS_FAIL;
    out_path[0] = 0;
    if (!ensure_ole()) return WIN_DLG_SYS_FAIL;

    IFileOpenDialog *dialog = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr,
                                  CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&dialog));
    if (FAILED(hr) || !dialog) {
        win_log(WIN_LOG_WARN,
                "system open-dlg: CoCreateInstance failed 0x%08lX",
                (unsigned long)hr);
        return WIN_DLG_SYS_FAIL;
    }

    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST
                       | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
    static const COMDLG_FILTERSPEC filters[] = {
        { L"All files", L"*.*" },
        { L"Text", L"*.txt;*.md;*.c;*.h;*.cpp;*.json" },
    };
    dialog->SetFileTypes(
        (UINT)(sizeof(filters) / sizeof(filters[0])), filters);
    dialog->SetFileTypeIndex(1);
    set_initial_folder(dialog, initial_dir);

    hr = dialog->Show(owner);
    WinDlgSysResult result;
    if (SUCCEEDED(hr)) {
        result = copy_result(dialog, out_path, cap);
    } else if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        result = WIN_DLG_SYS_CANCEL;
        win_log(WIN_LOG_INFO, "system open-dlg -> <cancel>");
    } else {
        result = WIN_DLG_SYS_FAIL;
        win_log(WIN_LOG_WARN,
                "system open-dlg failed: 0x%08lX", (unsigned long)hr);
    }
    dialog->Release();
    return result;
}

extern "C" WinDlgSysResult win_dlg_sys_save(HWND owner, WCHAR *path,
                                            size_t cap)
{
    if (!path || cap == 0) return WIN_DLG_SYS_FAIL;
    if (!ensure_ole()) return WIN_DLG_SYS_FAIL;

    IFileSaveDialog *dialog = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileSaveDialog, nullptr,
                                  CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&dialog));
    if (FAILED(hr) || !dialog) {
        win_log(WIN_LOG_WARN,
                "system save-as: CoCreateInstance failed 0x%08lX",
                (unsigned long)hr);
        return WIN_DLG_SYS_FAIL;
    }

    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST
                       | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
    static const COMDLG_FILTERSPEC filters[] = {
        { L"All files", L"*.*" },
        { L"Text", L"*.txt;*.md;*.json" },
    };
    dialog->SetFileTypes(
        (UINT)(sizeof(filters) / sizeof(filters[0])), filters);
    dialog->SetFileTypeIndex(1);
    dialog->SetDefaultExtension(L"txt");

    if (path[0]) {
        WCHAR dir[MAX_PATH];
        wcsncpy(dir, path, MAX_PATH - 1);
        dir[MAX_PATH - 1] = 0;
        WCHAR *slash = wcsrchr(dir, L'\\');
        WCHAR *slash2 = wcsrchr(dir, L'/');
        if (!slash || (slash2 && slash2 > slash)) slash = slash2;
        if (slash) {
            size_t prefix = (size_t)(slash - dir) + 1;
            *slash = 0;
            set_initial_folder(dialog, dir);
            if (path[prefix])
                dialog->SetFileName(path + prefix);
        }
    }

    hr = dialog->Show(owner);
    WinDlgSysResult result;
    if (SUCCEEDED(hr)) {
        result = copy_result(dialog, path, cap);
    } else if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        result = WIN_DLG_SYS_CANCEL;
        win_log(WIN_LOG_INFO, "system save-as -> <cancel>");
    } else {
        result = WIN_DLG_SYS_FAIL;
        win_log(WIN_LOG_WARN,
                "system save-as failed: 0x%08lX", (unsigned long)hr);
    }
    dialog->Release();
    return result;
}
