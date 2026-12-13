#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stddef.h>
extern "C" {
#include "core/brd_file.h"
}
#include "win_dlg_system.h"
#include "win_dlg_filters.h"
#include "win_log.h"

#include <commdlg.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <wchar.h>

extern "C" {
int win_enc_combo_index(BrdEncoding e);
BrdEncoding win_enc_at_combo_index(int i);
void win_enc_name_w(BrdEncoding e, WCHAR *out, size_t cap);
}

namespace {

constexpr DWORD kEncLabel = 1000;
constexpr DWORD kEncCombo = 1001;
constexpr DWORD kEolCombo = 1002;
constexpr DWORD kBomCheck = 1003;
constexpr DWORD kEolLabel = 1004;

constexpr DWORD kOpenEncLabel = 2000;
constexpr DWORD kOpenEncCombo = 2001;
constexpr DWORD kOpenAutoCheck = 2002;

const struct EolChoice {
    BrdEol eol;
    const WCHAR *name;
} k_eols[] = {
    { BRD_EOL_NONE, L"As-is" },
    { BRD_EOL_LF, L"LF" },
    { BRD_EOL_CRLF, L"CRLF" },
    { BRD_EOL_CR, L"CR" },
};

bool bom_capable(BrdEncoding e)
{
    return e == BRD_ENC_UTF8 || e == BRD_ENC_UTF16_LE
        || e == BRD_ENC_UTF16_BE;
}

bool ensure_ole()
{
    static bool initialized = false;
    static bool logged = false;
    if (initialized) return true;
    HRESULT hr = CoInitializeEx(nullptr,
                                COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(hr)) {
        initialized = true;
        win_log(WIN_LOG_DEBUG, "system dialog: COM initialized");
        return true;
    }
    /* A one-off failure must not disable the dialogs for the whole
     * process: the next call retries. */
    if (!logged) {
        logged = true;
        win_log(WIN_LOG_WARN,
                "system dialog: CoInitializeEx failed 0x%08lX",
                (unsigned long)hr);
    }
    return false;
}

void set_initial_folder(IFileDialog *dialog, const WCHAR *dir)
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

WinDlgSysResult copy_result(IFileDialog *dialog, WCHAR *out, size_t cap)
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

struct FilterSpecs {
    COMDLG_FILTERSPEC items[WIN_DLG_FILTER_MAX];
    size_t count;
};

FilterSpecs make_filter_specs()
{
    FilterSpecs out{};
    const WinDlgFilter *filters = win_dlg_filters(&out.count);
    if (out.count > WIN_DLG_FILTER_MAX) out.count = WIN_DLG_FILTER_MAX;
    for (size_t i = 0; i < out.count; i++) {
        out.items[i].pszName = filters[i].label;
        out.items[i].pszSpec = filters[i].compact_spec;
    }
    return out;
}

class FileDialogSink final : public IFileDialogEvents,
                             public IFileDialogControlEvents {
public:
    FileDialogSink(BrdEncoding *enc, BrdEol *eol, bool *bom,
                   BrdEncoding initial_enc, bool initial_bom,
                   const WinDlgFilter *filters, size_t filter_count,
                   size_t initial_filter)
        : m_enc(enc), m_eol(eol), m_bom(bom),
          m_initial_enc(initial_enc), m_initial_bom(initial_bom),
          m_filters(filters), m_filter_count(filter_count),
          m_last_filter(initial_filter)
    {
    }
    ~FileDialogSink()
    {
        if (m_custom) m_custom->Release();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid,
                                             void **ppv) override
    {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown)
            || IsEqualIID(riid, IID_IFileDialogEvents)) {
            *ppv = static_cast<IFileDialogEvents *>(this);
            AddRef();
            return S_OK;
        }
        if (IsEqualIID(riid, IID_IFileDialogControlEvents)) {
            *ppv = static_cast<IFileDialogControlEvents *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return (ULONG)InterlockedIncrement(&m_refs);
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        ULONG refs = (ULONG)InterlockedDecrement(&m_refs);
        if (!refs) delete this;
        return refs;
    }

    HRESULT STDMETHODCALLTYPE OnFileOk(IFileDialog *dialog) override
    {
        (void)dialog;
        commit();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnFolderChanging(IFileDialog *dialog,
                                               IShellItem *folder) override
    {
        (void)dialog;
        (void)folder;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnFolderChange(IFileDialog *dialog) override
    {
        (void)dialog;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnSelectionChange(IFileDialog *dialog) override
    {
        (void)dialog;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnShareViolation(
        IFileDialog *dialog, IShellItem *item,
        FDE_SHAREVIOLATION_RESPONSE *response) override
    {
        (void)dialog;
        (void)item;
        (void)response;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE OnTypeChange(IFileDialog *dialog) override
    {
        UINT index = 0;
        if (!m_filters || FAILED(dialog->GetFileTypeIndex(&index))
            || index < 1 || (size_t)index > m_filter_count)
            return S_OK;

        size_t next = index - 1;
        size_t prev = m_last_filter < m_filter_count ? m_last_filter : next;
        PWSTR name = nullptr;
        if (SUCCEEDED(dialog->GetFileName(&name)) && name && name[0]) {
            WCHAR fixed[MAX_PATH];
            if (win_dlg_filter_sync_name(name, m_filters[prev].def_ext,
                                         m_filters[next].def_ext, fixed,
                                         ARRAYSIZE(fixed))) {
                dialog->SetFileName(fixed);
                win_log(WIN_LOG_INFO,
                        "system save type %ls: '%ls' -> '%ls'",
                        m_filters[next].label, name, fixed);
            }
        }
        if (name) CoTaskMemFree(name);
        dialog->SetDefaultExtension(m_filters[next].def_ext);
        win_log(WIN_LOG_INFO, "system save type: combo %u, ext '%ls'",
                index, m_filters[next].def_ext);
        m_last_filter = next;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnOverwrite(
        IFileDialog *dialog, IShellItem *item,
        FDE_OVERWRITE_RESPONSE *response) override
    {
        (void)dialog;
        (void)item;
        (void)response;
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE OnItemSelected(IFileDialogCustomize *pfdc,
                                             DWORD id, DWORD item) override
    {
        if (id != kEncCombo || !pfdc) return S_OK;
        BrdEncoding enc = win_enc_at_combo_index((int)item);
        bool capable = bom_capable(enc);
        pfdc->SetControlState(
            kBomCheck, capable ? (CDCS_ENABLED | CDCS_VISIBLE) : CDCS_VISIBLE);
        BOOL checked = FALSE;
        if (capable) {
            if (enc == m_initial_enc)
                checked = m_initial_bom ? TRUE : FALSE;
            else
                checked = enc != BRD_ENC_UTF8 ? TRUE : FALSE;
        }
        pfdc->SetCheckButtonState(kBomCheck, checked);
        win_log(WIN_LOG_DEBUG, "system save: encoding item %lu -> %d",
                (unsigned long)item, (int)enc);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnButtonClicked(IFileDialogCustomize *pfdc,
                                              DWORD id) override
    {
        (void)pfdc;
        (void)id;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnCheckButtonToggled(IFileDialogCustomize *pfdc,
                                                   DWORD id,
                                                   BOOL checked) override
    {
        (void)pfdc;
        win_log(WIN_LOG_DEBUG, "system save: control %lu checked=%d",
                (unsigned long)id, checked ? 1 : 0);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnControlActivating(IFileDialogCustomize *pfdc,
                                                  DWORD id) override
    {
        (void)pfdc;
        (void)id;
        return S_OK;
    }

    void set_customize(IFileDialogCustomize *custom)
    {
        if (m_custom) m_custom->Release();
        m_custom = custom;
        if (m_custom) m_custom->AddRef();
    }

    void commit()
    {
        if (!m_custom) return;
        DWORD enc_item = 0;
        DWORD eol_item = 0;
        BOOL bom = FALSE;
        if (SUCCEEDED(m_custom->GetSelectedControlItem(kEncCombo, &enc_item))) {
            BrdEncoding enc = win_enc_at_combo_index((int)enc_item);
            if (enc != BRD_ENC_AUTO) *m_enc = enc;
        }
        if (SUCCEEDED(m_custom->GetSelectedControlItem(kEolCombo, &eol_item))
            && (size_t)eol_item < ARRAYSIZE(k_eols))
            *m_eol = k_eols[eol_item].eol;
        if (SUCCEEDED(m_custom->GetCheckButtonState(kBomCheck, &bom)))
            *m_bom = bom == TRUE && bom_capable(*m_enc);
        win_log(WIN_LOG_DEBUG, "system save: chosen enc=%d eol=%d bom=%d",
                (int)*m_enc, (int)*m_eol, *m_bom ? 1 : 0);
    }

private:
    LONG m_refs = 1;
    IFileDialogCustomize *m_custom = nullptr;
    BrdEncoding *m_enc;
    BrdEol *m_eol;
    bool *m_bom;
    BrdEncoding m_initial_enc;
    bool m_initial_bom;
    const WinDlgFilter *m_filters;
    size_t m_filter_count;
    size_t m_last_filter;
};

class OpenDialogSink final : public IFileDialogEvents,
                             public IFileDialogControlEvents {
public:
    explicit OpenDialogSink(int *encoding) : m_encoding(encoding) {}
    ~OpenDialogSink()
    {
        if (m_custom) m_custom->Release();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid,
                                             void **ppv) override
    {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown)
            || IsEqualIID(riid, IID_IFileDialogEvents)) {
            *ppv = static_cast<IFileDialogEvents *>(this);
            AddRef();
            return S_OK;
        }
        if (IsEqualIID(riid, IID_IFileDialogControlEvents)) {
            *ppv = static_cast<IFileDialogControlEvents *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return (ULONG)InterlockedIncrement(&m_refs);
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        ULONG refs = (ULONG)InterlockedDecrement(&m_refs);
        if (!refs) delete this;
        return refs;
    }

    HRESULT STDMETHODCALLTYPE OnFileOk(IFileDialog *dialog) override
    {
        (void)dialog;
        commit();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnFolderChanging(IFileDialog *dialog,
                                               IShellItem *folder) override
    {
        (void)dialog;
        (void)folder;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnFolderChange(IFileDialog *dialog) override
    {
        (void)dialog;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnSelectionChange(IFileDialog *dialog) override
    {
        (void)dialog;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnShareViolation(
        IFileDialog *dialog, IShellItem *item,
        FDE_SHAREVIOLATION_RESPONSE *response) override
    {
        (void)dialog;
        (void)item;
        (void)response;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE OnTypeChange(IFileDialog *dialog) override
    {
        (void)dialog;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnOverwrite(
        IFileDialog *dialog, IShellItem *item,
        FDE_OVERWRITE_RESPONSE *response) override
    {
        (void)dialog;
        (void)item;
        (void)response;
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE OnItemSelected(IFileDialogCustomize *pfdc,
                                             DWORD id, DWORD item) override
    {
        (void)pfdc;
        (void)id;
        (void)item;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnButtonClicked(IFileDialogCustomize *pfdc,
                                              DWORD id) override
    {
        (void)pfdc;
        (void)id;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnCheckButtonToggled(IFileDialogCustomize *pfdc,
                                                   DWORD id,
                                                   BOOL checked) override
    {
        if (id == kOpenAutoCheck && pfdc) {
            pfdc->SetControlState(
                kOpenEncCombo, checked
                    ? CDCS_VISIBLE
                    : (CDCS_ENABLED | CDCS_VISIBLE));
            win_log(WIN_LOG_DEBUG, "system open: auto-detect=%d",
                    checked ? 1 : 0);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnControlActivating(IFileDialogCustomize *pfdc,
                                                  DWORD id) override
    {
        (void)pfdc;
        (void)id;
        return S_OK;
    }

    void set_customize(IFileDialogCustomize *custom)
    {
        if (m_custom) m_custom->Release();
        m_custom = custom;
        if (m_custom) m_custom->AddRef();
    }

    void commit()
    {
        if (!m_encoding) return;
        if (!m_custom) {
            *m_encoding = BRD_ENC_AUTO;
            return;
        }
        BOOL automatic = TRUE;
        m_custom->GetCheckButtonState(kOpenAutoCheck, &automatic);
        if (automatic) {
            *m_encoding = BRD_ENC_AUTO;
            return;
        }
        DWORD item = 0;
        if (SUCCEEDED(m_custom->GetSelectedControlItem(kOpenEncCombo, &item))) {
            BrdEncoding enc = win_enc_at_combo_index((int)item);
            *m_encoding = enc == BRD_ENC_AUTO ? BRD_ENC_AUTO : (int)enc;
        } else {
            *m_encoding = BRD_ENC_AUTO;
        }
        win_log(WIN_LOG_DEBUG, "system open: enc=%d", *m_encoding);
    }

private:
    LONG m_refs = 1;
    IFileDialogCustomize *m_custom = nullptr;
    int *m_encoding;
};

} // namespace

extern "C" WinDlgSysResult win_dlg_sys_open(HWND owner, WCHAR *out_path,
                                            size_t cap,
                                            const WCHAR *initial_dir,
                                            int *encoding)
{
    if (!out_path || cap == 0) return WIN_DLG_SYS_FAIL;
    out_path[0] = 0;
    int local_enc = BRD_ENC_AUTO;
    int *enc = encoding ? encoding : &local_enc;
    *enc = BRD_ENC_AUTO;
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
    FilterSpecs specs = make_filter_specs();
    dialog->SetFileTypes((UINT)specs.count, specs.items);
    dialog->SetFileTypeIndex((UINT)win_dlg_filter_default_index(false) + 1);
    set_initial_folder(dialog, initial_dir);

    OpenDialogSink *sink = new OpenDialogSink(enc);
    DWORD cookie = 0;
    if (FAILED(dialog->Advise(sink, &cookie))) {
        sink->Release();
        dialog->Release();
        win_log(WIN_LOG_WARN, "system open-dlg: Advise failed");
        return WIN_DLG_SYS_FAIL;
    }
    IFileDialogCustomize *custom = nullptr;
    if (SUCCEEDED(dialog->QueryInterface(IID_PPV_ARGS(&custom))) && custom) {
        sink->set_customize(custom);
        custom->AddText(kOpenEncLabel, L"Encoding");
        custom->AddComboBox(kOpenEncCombo);
        const BrdEncoding *encodings = nullptr;
        size_t enc_count = 0;
        brd_enc_list(&encodings, &enc_count);
        int enc_index = win_enc_combo_index(BRD_ENC_UTF8);
        if (enc_index < 0 || (size_t)enc_index >= enc_count) enc_index = 0;
        for (size_t i = 0; i < enc_count; i++) {
            WCHAR name[64];
            win_enc_name_w(encodings[i], name, ARRAYSIZE(name));
            custom->AddControlItem(kOpenEncCombo, (DWORD)i, name);
        }
        custom->SetSelectedControlItem(kOpenEncCombo, (DWORD)enc_index);
        custom->AddCheckButton(kOpenAutoCheck, L"Auto-detect", TRUE);
        custom->SetControlState(kOpenEncCombo, CDCS_VISIBLE);
        custom->Release();
        custom = nullptr;
    }

    hr = dialog->Show(owner);
    WinDlgSysResult result;
    if (SUCCEEDED(hr)) {
        sink->commit();
        result = copy_result(dialog, out_path, cap);
    } else if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        result = WIN_DLG_SYS_CANCEL;
        win_log(WIN_LOG_INFO, "system open-dlg -> <cancel>");
    } else {
        result = WIN_DLG_SYS_FAIL;
        win_log(WIN_LOG_WARN,
                "system open-dlg failed: 0x%08lX", (unsigned long)hr);
    }
    dialog->Unadvise(cookie);
    sink->Release();
    dialog->Release();
    return result;
}

extern "C" WinDlgSysResult win_dlg_sys_save(HWND owner, WCHAR *path,
                                            size_t cap,
                                            BrdEncoding *encoding,
                                            BrdEol *eol, bool *bom)
{
    if (!path || cap == 0 || !encoding || !eol || !bom)
        return WIN_DLG_SYS_FAIL;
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
    FilterSpecs specs = make_filter_specs();
    size_t filter_index = win_dlg_filter_default_index(true);
    const WinDlgFilter *filters = win_dlg_filters(nullptr);
    dialog->SetFileTypes((UINT)specs.count, specs.items);
    dialog->SetFileTypeIndex((UINT)filter_index + 1);
    dialog->SetDefaultExtension(filters[filter_index].def_ext);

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

    BrdEncoding initial_enc = *encoding;
    BrdEol initial_eol = *eol;
    bool initial_bom = *bom && bom_capable(initial_enc);
    FileDialogSink *sink = new FileDialogSink(encoding, eol, bom,
                                              initial_enc, initial_bom,
                                              filters, specs.count,
                                              filter_index);
    DWORD cookie = 0;
    if (FAILED(dialog->Advise(sink, &cookie))) {
        sink->Release();
        dialog->Release();
        win_log(WIN_LOG_WARN, "system save-as: Advise failed");
        return WIN_DLG_SYS_FAIL;
    }

    IFileDialogCustomize *custom = nullptr;
    if (SUCCEEDED(dialog->QueryInterface(IID_PPV_ARGS(&custom))) && custom) {
        sink->set_customize(custom);
        custom->AddText(kEncLabel, L"Encoding");
        custom->AddComboBox(kEncCombo);
        const BrdEncoding *encodings = nullptr;
        size_t enc_count = 0;
        brd_enc_list(&encodings, &enc_count);
        int enc_index = win_enc_combo_index(initial_enc);
        if (enc_index < 0 || (size_t)enc_index >= enc_count) enc_index = 0;
        for (size_t i = 0; i < enc_count; i++) {
            WCHAR name[64];
            win_enc_name_w(encodings[i], name, ARRAYSIZE(name));
            custom->AddControlItem(kEncCombo, (DWORD)i, name);
        }
        custom->SetSelectedControlItem(kEncCombo, (DWORD)enc_index);
        custom->AddText(kEolLabel, L"EOL");
        custom->AddComboBox(kEolCombo);
        int eol_index = 0;
        for (size_t i = 0; i < ARRAYSIZE(k_eols); i++) {
            custom->AddControlItem(kEolCombo, (DWORD)i, k_eols[i].name);
            if (k_eols[i].eol == initial_eol) eol_index = (int)i;
        }
        custom->SetSelectedControlItem(kEolCombo, (DWORD)eol_index);
        custom->AddCheckButton(kBomCheck, L"Insert BOM",
                               initial_bom ? TRUE : FALSE);
        custom->SetControlState(
            kBomCheck, bom_capable(initial_enc)
                ? (CDCS_ENABLED | CDCS_VISIBLE) : CDCS_VISIBLE);
        custom->Release();
    }

    hr = dialog->Show(owner);
    WinDlgSysResult result;
    if (SUCCEEDED(hr)) {
        sink->commit();
        result = copy_result(dialog, path, cap);
    } else if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        result = WIN_DLG_SYS_CANCEL;
        win_log(WIN_LOG_INFO, "system save-as -> <cancel>");
    } else {
        result = WIN_DLG_SYS_FAIL;
        win_log(WIN_LOG_WARN,
                "system save-as failed: 0x%08lX", (unsigned long)hr);
    }
    dialog->Unadvise(cookie);
    sink->Release();
    dialog->Release();
    return result;
}
