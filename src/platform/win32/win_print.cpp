/* This TU alone compiles against Win10 headers: it drives the WinRT
 * print UI (IPrintManagerInterop, print document source, preview and
 * print task options). Everything is reached through runtime-resolved
 * combase entry points and COM vtables — the exe carries no WinRT
 * static imports, so Win7 keeps loading it and the menu greys the
 * print items instead (see win_print.h, win_d2d_print.cpp for the
 * per-TU define pattern). */
#ifdef _WIN32_WINNT
#undef _WIN32_WINNT
#endif
#define _WIN32_WINNT 0x0A00
#ifdef NTDDI_VERSION
#undef NTDDI_VERSION
#endif
#define NTDDI_VERSION 0x0A000007   /* NTDDI_WIN10_RS2 */

#include "win_print.h"
#include "win_dll.h"
#include "platform/win32/render/win_theme.h"
extern "C" {
#include "platform/win32/win_file_io.h"
#include "platform/win32/win_log.h"
#include "platform/win32/win_toast.h"
#include "platform/win32/win_vmem.h"
}

#include <dxgi.h>
#include <winspool.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.graphics.printing.h>
#include <windows.graphics.printing.optiondetails.h>
#include <printmanagerinterop.h>
#include <DocumentTarget.h>
#include <DocumentSource.h>
#include <PrintPreview.h>

#include <wrl/client.h>
#include <wrl/event.h>
#include <wrl/implements.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <cwchar>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace abi = ABI::Windows::Foundation;
namespace abic = ABI::Windows::Foundation::Collections;
namespace wgp = ABI::Windows::Graphics::Printing;
namespace wgod = ABI::Windows::Graphics::Printing::OptionDetails;

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;

/* ── combase, resolved at runtime ───────────────────────────────────── */

namespace {

/* The five combase entry points the frontend needs; everything else is
 * COM vtables. No runtimeobject.lib / delayimp. */
struct Combase {
    HRESULT (WINAPI *RoInitialize)(RO_INIT_TYPE init_type);
    HRESULT (WINAPI *RoGetActivationFactory)(HSTRING class_id, REFIID iid,
                                             void **factory);
    HRESULT (WINAPI *WindowsCreateString)(PCWSTR source, UINT32 len,
                                          HSTRING *out);
    HRESULT (WINAPI *WindowsDeleteString)(HSTRING str);
    PCWSTR (WINAPI *WindowsGetStringRawBuffer)(HSTRING str, UINT32 *len);
};

Combase g_cb;
ComPtr<IPrintManagerInterop> g_interop;

/* Thin HSTRING owner over the resolved functions (WRL's HString wrappers
 * call WindowsCreateString statically). */
struct WString {
    HSTRING h = nullptr;

    WString() = default;
    explicit WString(const wchar_t *s)
    {
        if (!s) return;
        const size_t n = wcslen(s);
        g_cb.WindowsCreateString(s, (UINT32)n, &h);
    }
    ~WString()
    {
        if (h) g_cb.WindowsDeleteString(h);
    }
    WString(const WString &) = delete;
    WString &operator=(const WString &) = delete;

    HSTRING get() const { return h; }
    HSTRING detach()
    {
        HSTRING r = h;
        h = nullptr;
        return r;
    }
    const wchar_t *raw() const
    {
        return h ? g_cb.WindowsGetStringRawBuffer(h, nullptr) : L"";
    }
};

} /* namespace */

/* ── job context ────────────────────────────────────────────────────── */

class PrintDocumentSource;   /* fwd: the context holds one reference    */

struct PageDims {
    float w = 0, h = 0, l = 0, t = 0, r = 0, b = 0;
};

/* Print job context — the shared_ptr pool callbacks copy at entry
 * (threading contract §5.1). Control-plane fields are UI-owned; event
 * handlers that may run off the UI thread only queue teardown, and
 * submitted/cancel/closed are atomic. */
struct PrintJobContext {
    PrintJobContext() = default;
    ~PrintJobContext()
    {
        if (frozen) brd_print_snapshot_release(frozen);
        if (machine) brd_print_machine_destroy(machine);
    }
    PrintJobContext(const PrintJobContext &) = delete;
    PrintJobContext &operator=(const PrintJobContext &) = delete;

    /* constants */
    BrdPrintMachine       *machine = NULL;   /* owned, destroyed last  */
    DWORD                  ui_tid = 0;
    std::atomic<HWND>      msg_wnd{ nullptr };   /* pool reads for posts */
    BrdDoc                *src_doc = NULL;   /* UI thread only, until
                                              * the session is closed  */
    uint32_t               snapshot_version = 0;
    BrdPrintSnapshot      *frozen = NULL;   /* one clone for all layouts */
    uint32_t               tab_size = 4;
    WinPrintMargins        margins{};        /* user margins, from prefs */
    float                  cell_w = 0, line_h = 0;
    BrdPrintColors         colors = {};      /* syntax → syntax_palette */
    std::vector<BrdColor>  syntax_palette;
    std::wstring           doc_name = L"Untitled";
    WinPrintChangedFn      style_changed = NULL;
    void                  *cb_ud = NULL;

    /* pool-shared; layout cache + published style under atomic_load */
    std::mutex                                   layout_mutex;
    std::deque<std::function<void ()>>           queue;   /* with queue_mutex */
    std::mutex                                   queue_mutex;
    std::vector<std::shared_ptr<struct LayoutEntry>> cache;
    std::shared_ptr<struct LayoutEntry>          current;
    std::shared_ptr<const BrdPrintStyle>         style;
    std::mutex                                   work_mutex;  /* layout + lex
                                                              * scratch      */
    std::chrono::steady_clock::time_point        busy_warn{}; /* UI-only */
    ComPtr<PrintDocumentSource>                  source;
    /* The preview target is not agile (QI IAgileObject = E_NOINTERFACE);
     * Paginate/MakePage run on parallel NA_ON_MTA pool threads while
     * InvalidatePreview arrives on the MAINSTA UI. Concurrent DrawPage
     * calls crash the host, and a skipped DrawPage leaves a blank page
     * that wedges it, so DrawPage is serialized and always delivered.
     * InvalidatePreview must never block the UI: it skips when the lock
     * is busy and the session timer retries it. */
    ComPtr<IPrintPreviewDxgiPackageTarget>       preview;
    std::recursive_mutex                         preview_mutex;
    std::atomic<bool>                            preview_invalidate_pending{ false };
    std::atomic<bool>                            preview_count_pending{ false };
    std::atomic<bool>                            cancel{ false };
    std::atomic<bool>                            closed{ false };
    std::atomic<bool>                            mismatch{ false };
    std::atomic<bool>                            job_started{ false };
    std::atomic<bool>                            revoked{ false };
    std::atomic<bool>                            submitted{ false };
    bool                                         persisted = false;
    int                                          ui_action = 0;  /* UI-only
                                  * nested control-plane depth; timers and
                                  * teardown wait for it to drop */

    /* UI-only control plane */
    ComPtr<abi::ITypedEventHandler<wgp::PrintManager *,
                                   wgp::PrintTaskRequestedEventArgs *>>
        requested_handler;
    ComPtr<abi::ITypedEventHandler<wgp::PrintTask *,
                                   wgp::PrintTaskCompletedEventArgs *>>
        task_handler;
    ComPtr<abi::ITypedEventHandler<wgod::PrintTaskOptionDetails *,
                                   wgod::PrintTaskOptionChangedEventArgs *>>
        option_handler;
    ComPtr<abi::IAsyncOperationCompletedHandler<bool>> show_handler;
    ComPtr<wgp::IPrintTask>        task;
    ComPtr<wgp::IPrintTaskOptionsCore> options_core;
    ComPtr<wgod::IPrintTaskOptionDetails> details;
    ComPtr<wgod::IPrintOptionDetails> opt_syntax, opt_nums;
    ComPtr<abi::IAsyncOperation<bool>> show_action;
    ComPtr<wgp::IPrintManager>     manager;
    EventRegistrationToken requested_token = {};
    EventRegistrationToken task_token = {};
    EventRegistrationToken option_token = {};
    std::atomic<ULONGLONG> last_activity{ 0 };
    std::atomic<bool> make_page_logged{ false };
    std::atomic<bool> dispatch_logged{ false };
    std::atomic<bool> timer_logged{ false };
};

/* One layout snapshot: the print geometry key is the quantized page +
 * imageable geometry (design §6.5). */
struct LayoutEntry {
    BrdPrintLayout *layout = NULL;
    PageDims dims;
    uint32_t version = 0;   /* content version of the snapshot */
    float key[6] = { 0, 0, 0, 0, 0, 0 };

    ~LayoutEntry()
    {
        if (layout) brd_print_layout_destroy(layout);
    }
};

static std::shared_ptr<PrintJobContext> s_sess;   /* UI thread only */

/* Data callbacks currently inside the context. Shutdown waits for them
 * before the process tears COM/CRT down (F23). */
static std::atomic<int> g_callbacks{ 0 };

struct CallbackScope {
    CallbackScope()
    {
        g_callbacks.fetch_add(1, std::memory_order_relaxed);
    }
    ~CallbackScope()
    {
        g_callbacks.fetch_sub(1, std::memory_order_acq_rel);
    }
};

/* ── small helpers ──────────────────────────────────────────────────── */

namespace {

const float kA4W = (float)(210.0 / 25.4 * 96.0);
const float kA4H = (float)(297.0 / 25.4 * 96.0);
const UINT32 kTimerSession = 1;
const UINT kPrintDispatch = WM_APP + 20;
/* A session without a task (flyout open, Print not pressed) gets a short
 * idle cap so a closed flyout cannot block the next Ctrl+P. A session
 * with a task is closed by Completed; the long backstop only covers a
 * lost completion. */
const ULONGLONG kNoTaskIdleMs = 2 * 60 * 1000;
const ULONGLONG kSessionBackstopMs = 60 * 60 * 1000;
const wchar_t *kToggleSyntax = L"bred4SyntaxColors";
const wchar_t *kToggleNums = L"bred4PageNumbers";

void touch_session(const std::shared_ptr<PrintJobContext> &ctx)
{
    if (ctx)
        ctx->last_activity.store(GetTickCount64(), std::memory_order_relaxed);
}

void log_tid(const char *what, const PrintJobContext &ctx)
{
    const DWORD tid = GetCurrentThreadId();
    win_log(WIN_LOG_INFO, "print: %s tid=%lu ui=%lu is_ui=%d", what,
            (unsigned long)tid, (unsigned long)ctx.ui_tid,
            tid == ctx.ui_tid ? 1 : 0);
}

/* Local reference keeps the target alive across a call even if teardown
 * resets the member meanwhile. */
bool copy_preview_target(const std::shared_ptr<PrintJobContext> &ctx,
                         ComPtr<IPrintPreviewDxgiPackageTarget> &out)
{
    std::lock_guard<std::mutex> g(ctx->layout_mutex);
    out = ctx->preview;
    return out != nullptr;
}

PageDims dims_a4()
{
    PageDims d;
    d.w = kA4W;
    d.h = kA4H;
    d.l = 0;
    d.t = 0;
    d.r = kA4W;
    d.b = kA4H;
    return d;
}

/* WinRT rect is X/Y/Width/Height; a degenerate imageable rect yields the
 * full sheet (probe B fallback). */
void dims_from_desc(float pw, float ph, float ix, float iy, float iw,
                    float ih, PageDims *out)
{
    out->w = pw > 1.0f ? pw : kA4W;
    out->h = ph > 1.0f ? ph : kA4H;
    out->l = ix;
    out->t = iy;
    out->r = ix + iw;
    out->b = iy + ih;
    if (out->r - out->l < 1.0f || out->b - out->t < 1.0f) {
        out->l = 0;
        out->t = 0;
        out->r = out->w;
        out->b = out->h;
    }
}

/* Page geometry of the current job: the same source Paginate uses. */
bool dims_from_options(IInspectable *options, PageDims *out)
{
    if (!options || !out) return false;
    ComPtr<wgp::IPrintTaskOptionsCore> core;
    HRESULT hr = options->QueryInterface(IID_PPV_ARGS(&core));
    if (FAILED(hr) || !core) {
        win_log(WIN_LOG_ERROR, "print: options core hr=0x%08lX",
                (unsigned long)hr);
        return false;
    }
    wgp::PrintPageDescription desc;
    memset(&desc, 0, sizeof desc);
    hr = core->GetPageDescription(JOB_PAGE_APPLICATION_DEFINED, &desc);
    if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR, "print: page description hr=0x%08lX",
                (unsigned long)hr);
        return false;
    }
    dims_from_desc(desc.PageSize.Width, desc.PageSize.Height,
                   desc.ImageableRect.X, desc.ImageableRect.Y,
                   desc.ImageableRect.Width, desc.ImageableRect.Height, out);
    win_log(WIN_LOG_DEBUG,
            "print: options page %.1fx%.1f imageable %.1fx%.1f",
            (double)desc.PageSize.Width, (double)desc.PageSize.Height,
            (double)desc.ImageableRect.Width,
            (double)desc.ImageableRect.Height);
    return true;
}

const WCHAR *doc_basename(const WCHAR *path)
{
    const WCHAR *last = path;
    if (!path) return last;
    for (const WCHAR *p = path; *p; p++)
        if (*p == L'\\' || *p == L'/')
            last = p + 1;
    return last;
}

/* Default page geometry of an installed printer: the sheet comes from the
 * driver's default DEVMODE, the imageable rect from a driver DC — the same
 * source the system flyout reads through GetPageDescription. False keeps
 * the caller's A4 fallback. */
bool printer_dims(const WCHAR *printer, PageDims *out)
{
    if (!printer || !printer[0] || !out) return false;
    HANDLE hprinter = NULL;
    if (!OpenPrinterW(const_cast<LPWSTR>(printer), &hprinter, NULL))
        return false;
    const LONG size = DocumentPropertiesW(NULL, hprinter,
                                          const_cast<LPWSTR>(printer),
                                          NULL, NULL, 0);
    DEVMODEW *dm = size > 0 ? (DEVMODEW *)malloc((size_t)size) : NULL;
    bool ok = false;
    if (dm && DocumentPropertiesW(NULL, hprinter,
                                  const_cast<LPWSTR>(printer), dm, NULL,
                                  DM_OUT_BUFFER) >= 0) {
        HDC dc = CreateDCW(L"WINSPOOL", printer, NULL, dm);
        if (dc) {
            const int dpi_x = GetDeviceCaps(dc, LOGPIXELSX);
            const int dpi_y = GetDeviceCaps(dc, LOGPIXELSY);
            const int pw = GetDeviceCaps(dc, PHYSICALWIDTH);
            const int ph = GetDeviceCaps(dc, PHYSICALHEIGHT);
            const int off_x = GetDeviceCaps(dc, PHYSICALOFFSETX);
            const int off_y = GetDeviceCaps(dc, PHYSICALOFFSETY);
            const int hres = GetDeviceCaps(dc, HORZRES);
            const int vres = GetDeviceCaps(dc, VERTRES);
            if (dpi_x > 0 && dpi_y > 0 && pw > 0 && ph > 0) {
                const float sx = 96.0f / (float)dpi_x;
                const float sy = 96.0f / (float)dpi_y;
                PageDims d;
                d.w = (float)pw * sx;
                d.h = (float)ph * sy;
                d.l = (float)off_x * sx;
                d.t = (float)off_y * sy;
                d.r = d.l + (float)hres * sx;
                d.b = d.t + (float)vres * sy;
                if (d.l < 0) d.l = 0;
                if (d.t < 0) d.t = 0;
                if (d.r > d.w) d.r = d.w;
                if (d.b > d.h) d.b = d.h;
                if (d.r - d.l < 1.0f || d.b - d.t < 1.0f) {
                    d.l = 0;
                    d.t = 0;
                    d.r = d.w;
                    d.b = d.h;
                }
                *out = d;
                ok = true;
            }
            DeleteDC(dc);
        }
    }
    free(dm);
    ClosePrinter(hprinter);
    return ok;
}

void quant_key(const PageDims &d, float key[6])
{
    const float vals[6] = { d.w, d.h, d.l, d.t, d.r, d.b };
    for (int i = 0; i < 6; i++)
        key[i] = roundf(vals[i] * 100.0f) / 100.0f;   /* 0.01 DIP quantum */
}

bool key_eq(const float a[6], const float b[6])
{
    return memcmp(a, b, sizeof(float) * 6) == 0;
}

/* Insets the imageable rect by the user margins. The hardware margin
 * stays where the driver reports it, so the paper margin is hardware +
 * setting; the cell clamp keeps one body row and the footer band. */
void apply_margins(PageDims *d, const WinPrintMargins &margins,
                   double cell_w, double line_h)
{
    if (!d || (margins.x_mm <= 0 && margins.y_mm <= 0)) return;
    const double img_w = (double)d->r - (double)d->l;
    const double img_h = (double)d->b - (double)d->t;
    if (!(img_w > 0.0) || !(img_h > 0.0)) return;
    const double mx = margins.x_mm > 0
        ? (double)margins.x_mm * 96.0 / 25.4 : 0.0;
    const double my = margins.y_mm > 0
        ? (double)margins.y_mm * 96.0 / 25.4 : 0.0;
    const BrdPrintInsets in = brd_print_margins_fit(img_w, img_h, cell_w,
                                                    line_h, 8.0, mx, my);
    d->l += (float)in.x;
    d->r -= (float)in.x;
    d->t += (float)in.y;
    d->b -= (float)in.y;
}

void log_margins(const PageDims &dims, const PageDims &inset,
                 const WinPrintMargins &margins)
{
    win_log(WIN_LOG_INFO,
            "print: margins x=%d y=%d mm, hw l=%.1f t=%.1f r=%.1f b=%.1f, "
            "text %.1fx%.1f (DIP)",
            (int)margins.x_mm, (int)margins.y_mm, (double)dims.l,
            (double)dims.t, (double)(dims.w - dims.r),
            (double)(dims.h - dims.b), (double)(inset.r - inset.l),
            (double)(inset.b - inset.t));
}

/* Empty result means "all pages": either no range option (the printer
 * does not support custom ranges) or an empty custom set. An explicit
 * COM failure is reported through *failed instead of silently printing
 * the whole document. */
std::vector<std::pair<INT32, INT32>> read_ranges(IInspectable *options,
                                                 bool *failed)
{
    std::vector<std::pair<INT32, INT32>> out;
    if (failed) *failed = false;
    if (!options) return out;
    ComPtr<wgp::IPrintTaskOptions2> options2;
    if (FAILED(options->QueryInterface(IID_PPV_ARGS(&options2))) || !options2)
        return out;
    ComPtr<abic::IVector<wgp::PrintPageRange *>> ranges;
    HRESULT hr = options2->get_CustomPageRanges(&ranges);
    if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR, "print: custom page ranges hr=0x%08lX",
                (unsigned long)hr);
        if (failed) *failed = true;
        return out;
    }
    if (!ranges) return out;
    UINT32 size = 0;
    if (FAILED(ranges->get_Size(&size))) {
        if (failed) *failed = true;
        return out;
    }
    for (UINT32 i = 0; i < size; ++i) {
        ComPtr<wgp::IPrintPageRange> r;
        INT32 first = 0, last = 0;
        hr = ranges->GetAt(i, &r);
        if (FAILED(hr) || !r) {
            win_log(WIN_LOG_ERROR, "print: page range get hr=0x%08lX",
                    (unsigned long)hr);
            if (failed) *failed = true;
            return out;
        }
        hr = r->get_FirstPageNumber(&first);
        if (FAILED(hr) || FAILED(r->get_LastPageNumber(&last))) {
            if (failed) *failed = true;
            return out;
        }
        if (first > 0 && last > 0)
            out.emplace_back(first, last);
    }
    return out;
}

std::vector<UINT32> job_pages(uint64_t count,
                              const std::vector<std::pair<INT32, INT32>> &ranges)
{
    const UINT32 n = count <= UINT32_MAX ? (UINT32)count : UINT32_MAX;
    std::vector<UINT32> pages;
    if (ranges.empty()) {
        for (UINT32 p = 1; p <= n; ++p)
            pages.push_back(p);
        return pages;
    }
    for (const auto &r : ranges) {
        const UINT32 first = (UINT32)r.first < 1 ? 1 : (UINT32)r.first;
        const UINT32 last = (UINT32)r.second > n ? n : (UINT32)r.second;
        for (UINT32 p = first; p <= last && p >= first; ++p)
            pages.push_back(p);
    }
    std::sort(pages.begin(), pages.end());
    pages.erase(std::unique(pages.begin(), pages.end()), pages.end());
    return pages;
}

void fill_page(const PrintJobContext &ctx, const LayoutEntry &entry,
               const BrdPrintStyle &style, BrdPrintPage *p)
{
    memset(p, 0, sizeof *p);
    p->page_w = entry.dims.w;
    p->page_h = entry.dims.h;
    p->img_l = entry.dims.l;
    p->img_t = entry.dims.t;
    p->img_r = entry.dims.r;
    p->img_b = entry.dims.b;
    p->style = style;
    p->colors = ctx.colors;
    if (!style.syntax_colors) {
        p->colors.syntax = NULL;
        p->colors.syntax_count = 0;
    }
}

} /* namespace */

/* ── layout build / marshal ─────────────────────────────────────────── */

namespace {

struct HookState {
    PrintJobContext *ctx;
    LARGE_INTEGER t0;
    LARGE_INTEGER freq;
    bool toast_shown = false;
    uint64_t last_logged = 0;
};

void layout_progress(void *ud, uint64_t rows)
{
    HookState *h = (HookState *)ud;
    if (!h || !h->ctx || h->ctx->cancel.load(std::memory_order_relaxed))
        return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const float ms = h->freq.QuadPart
        ? (float)(now.QuadPart - h->t0.QuadPart) * 1000.0f / (float)h->freq.QuadPart
        : 0.0f;
    if (!h->toast_shown && ms > 300.0f) {
        /* the creator is on the UI thread: the toast may show right away */
        win_toast_show(L"Print: preparing the layout...");
        win_log(WIN_LOG_INFO, "print: layout slower than 300 ms (%.0f ms)",
                (double)ms);
        h->toast_shown = true;
    }
    if (rows - h->last_logged >= 200000ull) {
        h->last_logged = rows;
        win_log(WIN_LOG_INFO, "print: layout at %llu rows",
                (unsigned long long)rows);
    }
}

int layout_cancelled(void *ud)
{
    HookState *h = (HookState *)ud;
    return h && h->ctx
        && (h->ctx->cancel.load(std::memory_order_relaxed)
            || h->ctx->closed.load(std::memory_order_relaxed))
        ? 1 : 0;
}

} /* namespace */

/* Creates the layout for `dims` and publishes it as current. UI thread
 * only (direct call or queued task). */
static std::shared_ptr<LayoutEntry> build_and_publish(
    const std::shared_ptr<PrintJobContext> &ctx, const PageDims &dims)
{
    const float img_w = dims.r - dims.l;
    const float img_h = dims.b - dims.t;
    const BrdPrintGeom g = brd_print_geom_fit(img_w, img_h, ctx->cell_w,
                                              ctx->line_h, 8.0f,
                                              ctx->tab_size);

    HookState hook = { ctx.get() };
    QueryPerformanceCounter(&hook.t0);
    QueryPerformanceFrequency(&hook.freq);
    const BrdPrintHooks hooks = { &hook, layout_progress, layout_cancelled };

    std::unique_ptr<BrdPrintLayout, void (*)(BrdPrintLayout *)> layout(
        nullptr, brd_print_layout_destroy);
    {
        /* The shared clone memoizes; serialize the measure with every
         * use function of the layouts over the same snapshot. A busy
         * worker (a blocking Close) must not freeze the UI: skip this
         * round and let the caller retry, like InvalidatePreview. */
        std::unique_lock<std::mutex> work(ctx->work_mutex,
                                          std::try_to_lock);
        if (!work.owns_lock()) {
            const auto now = std::chrono::steady_clock::now();
            if (ctx->busy_warn.time_since_epoch().count() == 0
                || now - ctx->busy_warn > std::chrono::seconds(1)) {
                ctx->busy_warn = now;
                win_log(WIN_LOG_WARN,
                        "print: ui relayout skipped: the job holds the pool");
            }
            return NULL;
        }
        if (ctx->frozen)
            layout.reset(brd_print_layout_measure(ctx->frozen, &g, &hooks));
        else
            layout.reset(brd_print_layout_create(ctx->src_doc, &g, &hooks,
                                                 win_vmem_ops()));
    }
    if (!layout) {
        win_log(WIN_LOG_ERROR, "print: layout create failed (%.0fx%.0f)",
                (double)img_w, (double)img_h);
        return NULL;
    }
    const uint32_t version = brd_print_content_version(layout.get());
    if (version != ctx->snapshot_version) {
        win_log(WIN_LOG_ERROR,
                "print: layout version %u != snapshot %u",
                version, ctx->snapshot_version);
        return NULL;
    }
    auto entry = std::make_shared<LayoutEntry>();
    entry->layout = layout.release();
    entry->dims = dims;
    entry->version = version;
    quant_key(dims, entry->key);

    std::lock_guard<std::mutex> guard(ctx->layout_mutex);
    if (ctx->closed.load(std::memory_order_relaxed)
        || ctx->cancel.load(std::memory_order_relaxed))
        return NULL;
    /* LRU: keep the current entry and up to two older geometries */
    ctx->cache.insert(ctx->cache.begin(), entry);
    while (ctx->cache.size() > 3)
        ctx->cache.pop_back();
    std::atomic_store(&ctx->current, entry);
    return entry;
}

/* Ensures the current layout matches `dims` (quantized). A miss rebuilds
 * on the UI thread with a timeout when called from a pool thread
 * (design §5.4). A timeout fails the round (NULL) so Paginate answers
 * E_FAIL instead of printing stale geometry. */
static std::shared_ptr<LayoutEntry> ensure_layout(
    const std::shared_ptr<PrintJobContext> &ctx, const PageDims &dims)
{
    if (ctx->closed.load(std::memory_order_relaxed))
        return NULL;
    PageDims inset = dims;
    apply_margins(&inset, ctx->margins, ctx->cell_w, ctx->line_h);
    float key[6];
    quant_key(inset, key);
    {
        std::lock_guard<std::mutex> g(ctx->layout_mutex);
        std::shared_ptr<LayoutEntry> cur = std::atomic_load(&ctx->current);
        if (cur && cur->version == ctx->snapshot_version
            && key_eq(cur->key, key))
            return cur;
        for (const auto &e : ctx->cache) {
            if (e && e->version == ctx->snapshot_version
                && key_eq(e->key, key)) {
                std::atomic_store(&ctx->current, e);
                return e;
            }
        }
    }

    if (ctx->margins.x_mm > 0 || ctx->margins.y_mm > 0)
        log_margins(dims, inset, ctx->margins);

    if (GetCurrentThreadId() == ctx->ui_tid) {
        return build_and_publish(ctx, inset);
    }
    HWND wnd = ctx->msg_wnd.load(std::memory_order_relaxed);
    if (!wnd) {
        win_log(WIN_LOG_ERROR, "print: relayout without a message window");
        return NULL;
    }
    /* The task reports the entry it built, not a success flag: a failed
     * build must not fall through to the previous geometry. */
    auto done =
        std::make_shared<std::promise<std::shared_ptr<LayoutEntry>>>();
    auto fut = done->get_future();
    std::weak_ptr<PrintJobContext> weak(ctx);
    try {
        std::lock_guard<std::mutex> g(ctx->queue_mutex);
        ctx->queue.push_back([weak, inset, done]() {
            auto c = weak.lock();
            if (!c || c->closed.load(std::memory_order_relaxed)
                || c->cancel.load(std::memory_order_relaxed)) {
                done->set_value(nullptr);
                return;
            }
            std::shared_ptr<LayoutEntry> entry;
            try {
                entry = build_and_publish(c, inset);
            } catch (const std::bad_alloc &) {
                win_log(WIN_LOG_ERROR, "print: relayout out of memory");
            } catch (...) {
                win_log(WIN_LOG_ERROR, "print: relayout exception");
            }
            done->set_value(entry);
        });
    } catch (const std::bad_alloc &) {
        win_log(WIN_LOG_ERROR, "print: relayout queue out of memory");
        return NULL;
    } catch (...) {
        win_log(WIN_LOG_ERROR, "print: relayout queue exception");
        return NULL;
    }
    if (!PostMessage(wnd, kPrintDispatch, 0, 0)) {
        win_log(WIN_LOG_ERROR, "print: dispatch post failed");
        return NULL;
    }
    const auto deadline = std::chrono::steady_clock::now()
        + std::chrono::seconds(30);
    while (std::chrono::steady_clock::now() < deadline) {
        if (ctx->closed.load(std::memory_order_relaxed)
            || ctx->cancel.load(std::memory_order_relaxed))
            return NULL;
        if (fut.wait_for(std::chrono::milliseconds(100))
            == std::future_status::ready) {
            const std::shared_ptr<LayoutEntry> entry = fut.get();
            if (!entry)
                return NULL;
            if (ctx->closed.load(std::memory_order_relaxed)
                || ctx->cancel.load(std::memory_order_relaxed))
                return NULL;
            return entry;
        }
    }
    win_log(WIN_LOG_ERROR, "print: relayout wait timed out");
    return NULL;
}

static void dispatch_queue(const std::shared_ptr<PrintJobContext> &ctx)
{
    std::deque<std::function<void ()>> q;
    {
        std::lock_guard<std::mutex> g(ctx->queue_mutex);
        q.swap(ctx->queue);
    }
    while (!q.empty()) {
        std::function<void ()> f = std::move(q.front());
        q.pop_front();
        try {
            f();
        } catch (const std::bad_alloc &) {
            win_log(WIN_LOG_ERROR, "print: queued task out of memory");
        } catch (...) {
            win_log(WIN_LOG_ERROR, "print: queued task exception");
        }
    }
}

/* Exception envelope for COM and window-procedure boundaries: an
 * escaping C++ exception would terminate the process. */
template <typename Fn>
static HRESULT hr_guard(const char *what, Fn fn)
{
    try {
        return fn();
    } catch (const std::bad_alloc &) {
        win_log(WIN_LOG_ERROR, "print: %s out of memory", what);
        return E_OUTOFMEMORY;
    } catch (...) {
        win_log(WIN_LOG_ERROR, "print: %s exception", what);
        return E_FAIL;
    }
}

/* Nested control-plane action on the UI thread. COM calls inside one may
 * pump messages, so timers and teardown must not run until it drops. */
struct UiActionGuard {
    PrintJobContext &ctx;
    explicit UiActionGuard(PrintJobContext &c) : ctx(c) { ctx.ui_action++; }
    ~UiActionGuard() { ctx.ui_action--; }
};

/* Runs `fn` on the UI thread and waits (bounded). The queue holds only a
 * weak reference; the locked context is passed at execution time. A
 * timed-out call is marked canceled so a queued action does not run
 * after its event args have been released. */
template <typename Fn>
static HRESULT run_on_ui(const std::shared_ptr<PrintJobContext> &ctx,
                         const char *what, Fn fn, int timeout_ms)
{
    if (!ctx) return E_FAIL;
    if (GetCurrentThreadId() == ctx->ui_tid)
        return hr_guard(what, [&]() -> HRESULT { return fn(ctx); });
    if (ctx->closed.load(std::memory_order_relaxed)
        || ctx->cancel.load(std::memory_order_relaxed))
        return E_ABORT;
    HWND wnd = ctx->msg_wnd.load(std::memory_order_relaxed);
    if (!wnd) {
        win_log(WIN_LOG_ERROR, "print: %s without a message window", what);
        return E_FAIL;
    }

    struct Call {
        std::mutex m;
        bool canceled = false;
        std::promise<HRESULT> done;
    };
    auto call = std::make_shared<Call>();
    auto fut = call->done.get_future();
    std::weak_ptr<PrintJobContext> weak(ctx);
    try {
        std::lock_guard<std::mutex> g(ctx->queue_mutex);
        ctx->queue.push_back([weak, call, what, fn]() {
            {
                std::lock_guard<std::mutex> lg(call->m);
                if (call->canceled) {
                    call->done.set_value(E_ABORT);
                    return;
                }
            }
            auto c = weak.lock();
            HRESULT hr = E_ABORT;
            if (c && !c->closed.load(std::memory_order_relaxed)
                && !c->cancel.load(std::memory_order_relaxed))
                hr = hr_guard(what, [&]() -> HRESULT { return fn(c); });
            call->done.set_value(hr);
        });
    } catch (const std::bad_alloc &) {
        win_log(WIN_LOG_ERROR, "print: %s queue out of memory", what);
        return E_OUTOFMEMORY;
    } catch (...) {
        win_log(WIN_LOG_ERROR, "print: %s queue exception", what);
        return E_FAIL;
    }
    if (!PostMessage(wnd, kPrintDispatch, 0, 0)) {
        win_log(WIN_LOG_ERROR, "print: %s dispatch failed", what);
        return E_FAIL;
    }
    const auto deadline = std::chrono::steady_clock::now()
        + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (ctx->closed.load(std::memory_order_relaxed)
            || ctx->cancel.load(std::memory_order_relaxed))
            return E_ABORT;
        if (fut.wait_for(std::chrono::milliseconds(100))
            == std::future_status::ready)
            return fut.get();
    }
    {
        std::lock_guard<std::mutex> lg(call->m);
        call->canceled = true;
    }
    if (fut.wait_for(std::chrono::milliseconds(200))
        == std::future_status::ready)
        return fut.get();
    win_log(WIN_LOG_ERROR, "print: %s UI wait timed out", what);
    return E_FAIL;
}

/* Fire-and-forget UI action; the closure holds only a weak reference. */
template <typename Fn>
static void post_ui(const std::shared_ptr<PrintJobContext> &ctx,
                    const char *what, Fn fn)
{
    if (!ctx) return;
    if (GetCurrentThreadId() == ctx->ui_tid) {
        hr_guard(what, [&]() -> HRESULT { fn(ctx); return S_OK; });
        return;
    }
    if (ctx->closed.load(std::memory_order_relaxed)
        || ctx->cancel.load(std::memory_order_relaxed))
        return;
    HWND wnd = ctx->msg_wnd.load(std::memory_order_relaxed);
    if (!wnd) return;
    std::weak_ptr<PrintJobContext> weak(ctx);
    try {
        std::lock_guard<std::mutex> g(ctx->queue_mutex);
        ctx->queue.push_back([weak, what, fn]() {
            auto c = weak.lock();
            if (!c || c->closed.load(std::memory_order_relaxed)
                || c->cancel.load(std::memory_order_relaxed))
                return;
            hr_guard(what, [&]() -> HRESULT { fn(c); return S_OK; });
        });
    } catch (const std::bad_alloc &) {
        win_log(WIN_LOG_ERROR, "print: %s queue out of memory", what);
        return;
    } catch (...) {
        win_log(WIN_LOG_ERROR, "print: %s queue exception", what);
        return;
    }
    if (!PostMessage(wnd, kPrintDispatch, 0, 0))
        win_log(WIN_LOG_ERROR, "print: %s dispatch failed", what);
}

/* ── document source ────────────────────────────────────────────────── */

class PrintDocumentSource
    : public Microsoft::WRL::RuntimeClass<
          Microsoft::WRL::RuntimeClassFlags<
              Microsoft::WRL::WinRtClassicComMix
              /* keeps RoOriginateError out (combase import) */
              | Microsoft::WRL::InhibitRoOriginateError>,
          wgp::IPrintDocumentSource, IPrintDocumentPageSource,
          IPrintPreviewPageCollection>
{
public:
    explicit PrintDocumentSource(std::weak_ptr<PrintJobContext> ctx)
        : ctx_(std::move(ctx))
    {
    }

    /* The system type-checks the source by runtime class name. */
    IFACEMETHODIMP GetRuntimeClassName(HSTRING *out) override
    {
        if (!out) return E_POINTER;
        *out = nullptr;
        WString name(L"Windows.Graphics.Printing.IPrintDocumentSource");
        if (!name.get()) return E_OUTOFMEMORY;
        *out = name.detach();
        return S_OK;
    }
    IFACEMETHODIMP GetTrustLevel(TrustLevel *trust) override
    {
        if (!trust) return E_POINTER;
        *trust = BaseTrust;
        return S_OK;
    }

    IFACEMETHODIMP GetPreviewPageCollection(
        IPrintDocumentPackageTarget *doc_package_target,
        IPrintPreviewPageCollection **out_collection) override
    {
        CallbackScope scope;
        return hr_guard("GetPreviewPageCollection", [&]() -> HRESULT {
            return get_preview_page_collection(doc_package_target,
                                               out_collection);
        });
    }

    HRESULT get_preview_page_collection(
        IPrintDocumentPackageTarget *doc_package_target,
        IPrintPreviewPageCollection **out_collection)
    {
        auto ctx = ctx_.lock();
        if (!ctx) return E_FAIL;
        if (ctx->closed.load(std::memory_order_relaxed)) return E_FAIL;
        touch_session(ctx);
        log_tid("GetPreviewPageCollection", *ctx);
        if (!doc_package_target || !out_collection) return E_POINTER;
        *out_collection = NULL;
        ComPtr<IPrintPreviewDxgiPackageTarget> preview;
        HRESULT hr = doc_package_target->GetPackageTarget(
            ID_PREVIEWPACKAGETARGET_DXGI, IID_PPV_ARGS(&preview));
        if (FAILED(hr)) {
            win_log(WIN_LOG_ERROR,
                    "print: preview target hr=0x%08lX", (unsigned long)hr);
            return hr;
        }
        {
            std::lock_guard<std::mutex> g(ctx->layout_mutex);
            if (ctx->closed.load(std::memory_order_relaxed))
                return E_FAIL;
            ctx->preview = preview;
        }
        ComPtr<IPrintPreviewPageCollection> self;
        hr = QueryInterface(IID_PPV_ARGS(&self));
        if (FAILED(hr))
            return hr;
        *out_collection = self.Detach();
        return S_OK;
    }

    IFACEMETHODIMP MakeDocument(IInspectable *print_task_options,
                                IPrintDocumentPackageTarget *doc_package_target)
        override
    {
        CallbackScope scope;
        return hr_guard("MakeDocument", [&]() -> HRESULT {
            return make_document(print_task_options, doc_package_target);
        });
    }

    HRESULT make_document(IInspectable *print_task_options,
                          IPrintDocumentPackageTarget *doc_package_target)
    {
        auto ctx = ctx_.lock();
        if (!ctx) return E_FAIL;
        if (ctx->closed.load(std::memory_order_relaxed)
            || ctx->cancel.load(std::memory_order_relaxed))
            return E_ABORT;
        touch_session(ctx);
        log_tid("MakeDocument", *ctx);
        if (!doc_package_target) return E_POINTER;

        std::shared_ptr<LayoutEntry> entry = std::atomic_load(&ctx->current);
        const std::shared_ptr<const BrdPrintStyle> style =
            std::atomic_load(&ctx->style);
        if (!entry || !entry->layout || !style)
            return E_UNEXPECTED;
        if (entry->version != ctx->snapshot_version) {
            win_log(WIN_LOG_ERROR,
                    "print: layout version %u != snapshot %u",
                    entry->version, ctx->snapshot_version);
            return E_ABORT;
        }

        PageDims dims;
        if (!dims_from_options(print_task_options, &dims)) {
            win_log(WIN_LOG_ERROR, "print: page description unavailable");
            return E_FAIL;
        }
        float key[6];
        quant_key(dims, key);
        if (!key_eq(entry->key, key)) {
            std::shared_ptr<LayoutEntry> next = ensure_layout(ctx, dims);
            if (!next || !next->layout) {
                win_log(WIN_LOG_ERROR,
                        "print: relayout for MakeDocument failed");
                return (ctx->closed.load(std::memory_order_relaxed)
                        || ctx->cancel.load(std::memory_order_relaxed))
                    ? E_ABORT : E_FAIL;
            }
            entry = next;
            if (entry->version != ctx->snapshot_version) {
                win_log(WIN_LOG_ERROR,
                        "print: relayout version %u != snapshot %u",
                        entry->version, ctx->snapshot_version);
                return E_ABORT;
            }
        }
        const uint64_t count = brd_print_page_count(entry->layout);
        if (!count)
            return E_UNEXPECTED;

        bool ranges_failed = false;
        const std::vector<std::pair<INT32, INT32>> ranges =
            read_ranges(print_task_options, &ranges_failed);
        if (ranges_failed) {
            win_log(WIN_LOG_ERROR, "print: page ranges unavailable");
            return E_FAIL;
        }
        const std::vector<UINT32> pages = job_pages(count, ranges);
        if (pages.empty()) {
            win_log(WIN_LOG_WARN, "print: job has no pages");
            return E_INVALIDARG;
        }

        if (ctx->job_started.exchange(true, std::memory_order_relaxed)) {
            win_log(WIN_LOG_WARN, "print: a job is already running");
            return E_ABORT;
        }
        HRESULT hr = brd_print_job_begin(ctx->machine, doc_package_target,
                                         300.0f);
        if (FAILED(hr)) {
            ctx->job_started.store(false, std::memory_order_relaxed);
            win_log(WIN_LOG_ERROR, "print: job begin hr=0x%08lX",
                    (unsigned long)hr);
            return hr;
        }

        HRESULT add_hr = S_OK;
        bool canceled = false;
        bool page_failed = false;
        for (UINT32 page : pages) {
            if (ctx->cancel.load(std::memory_order_relaxed)) {
                brd_print_job_cancel(ctx->machine);
                canceled = true;
                add_hr = E_ABORT;
                break;
            }
            BrdPrintSpanStyle *spans = NULL;
            uint32_t span_count = 0;
            BrdDCmdList *cl = NULL;
            {
                std::lock_guard<std::mutex> g(ctx->work_mutex);
                const BrdPrintSpansResult sr = brd_print_page_spans(
                    entry->layout, page, &spans, &span_count);
                if (sr == BRD_PRINT_SPANS_ERROR) {
                    win_log(WIN_LOG_ERROR, "print: spans page %u", page);
                    spans = NULL;
                    span_count = 0;
                }
                BrdPrintPage p;
                fill_page(*ctx, *entry, *style, &p);
                p.spans = spans;
                p.span_count = span_count;
                add_hr = brd_print_machine_paint_page(
                    ctx->machine, entry->layout, page, &p, &cl);
                free(spans);
            }
            if (FAILED(add_hr) || !cl) {
                win_log(WIN_LOG_ERROR, "print: paint page %u hr=0x%08lX",
                        page, (unsigned long)add_hr);
                if (cl) brd_print_page_release(cl);
                page_failed = true;
                break;
            }
            add_hr = brd_print_job_add_page(ctx->machine, cl, entry->dims.w,
                                            entry->dims.h);
            brd_print_page_release(cl);
            if (FAILED(add_hr)) {
                win_log(WIN_LOG_ERROR, "print: add page %u hr=0x%08lX",
                        page, (unsigned long)add_hr);
                page_failed = true;
                break;
            }
        }
        if (page_failed && !canceled
            && !ctx->cancel.load(std::memory_order_relaxed))
            brd_print_job_cancel(ctx->machine);
        /* Close is blocking (~10 s per 100 pages) and stays here, on the
         * pool thread. After a cancel it fails with the cancel code and
         * the machine is free for the next job (probe A2). */
        const HRESULT hr_close = brd_print_job_close(ctx->machine);
        if (FAILED(hr_close))
            win_log(WIN_LOG_INFO, "print: job close hr=0x%08lX",
                    (unsigned long)hr_close);
        if (page_failed) {
            if (SUCCEEDED(hr_close))
                win_log(WIN_LOG_WARN,
                        "print: close succeeded after a failed page");
            return FAILED(add_hr) ? add_hr : E_FAIL;
        }
        return FAILED(hr_close) ? hr_close : add_hr;
    }

    IFACEMETHODIMP Paginate(UINT32 current_job_page,
                            IInspectable *print_task_options) override
    {
        CallbackScope scope;
        return hr_guard("Paginate", [&]() -> HRESULT {
            return paginate(current_job_page, print_task_options);
        });
    }

    HRESULT paginate(UINT32 current_job_page,
                     IInspectable *print_task_options)
    {
        (void)current_job_page;
        auto ctx = ctx_.lock();
        if (!ctx) return E_FAIL;
        if (ctx->closed.load(std::memory_order_relaxed)
            || ctx->cancel.load(std::memory_order_relaxed))
            return E_ABORT;
        touch_session(ctx);
        log_tid("Paginate", *ctx);

        PageDims dims;
        if (!print_task_options) {
            dims = dims_a4();
        } else if (!dims_from_options(print_task_options, &dims)) {
            return E_FAIL;
        }
        /* ensure_layout publishes the entry itself; storing it again
         * here would let an older round overwrite a newer geometry */
        const std::shared_ptr<LayoutEntry> entry = ensure_layout(ctx, dims);
        if (!entry || !entry->layout)
            return E_FAIL;

        ComPtr<IPrintPreviewDxgiPackageTarget> preview;
        if (copy_preview_target(ctx, preview)) {
            /* Never wait for the target: a reentrant Paginate on the
             * DrawPage thread must not self-deadlock. A skipped count is
             * retried by the session timer from the current layout. */
            std::unique_lock<std::recursive_mutex> g(ctx->preview_mutex,
                                                     std::try_to_lock);
            if (!g) {
                ctx->preview_count_pending.store(true,
                                                 std::memory_order_relaxed);
                win_log(WIN_LOG_DEBUG, "print: preview page count deferred");
            } else if (!ctx->closed.load(std::memory_order_relaxed)
                       && !ctx->cancel.load(std::memory_order_relaxed)) {
                preview->SetJobPageCount(
                    FinalPageCount,
                    (UINT32)brd_print_page_count(entry->layout));
                ctx->preview_count_pending.store(false,
                                                 std::memory_order_relaxed);
            }
        }
        return S_OK;
    }

    IFACEMETHODIMP MakePage(UINT32 desired_job_page, FLOAT width,
                            FLOAT height) override
    {
        CallbackScope scope;
        return hr_guard("MakePage", [&]() -> HRESULT {
            return make_page(desired_job_page, width, height);
        });
    }

    HRESULT make_page(UINT32 desired_job_page, FLOAT width, FLOAT height)
    {
        auto ctx = ctx_.lock();
        if (!ctx) return E_FAIL;
        if (ctx->closed.load(std::memory_order_relaxed)
            || ctx->cancel.load(std::memory_order_relaxed))
            return E_ABORT;
        touch_session(ctx);
        if (!ctx->make_page_logged.exchange(true))
            log_tid("MakePage", *ctx);

        ComPtr<IPrintPreviewDxgiPackageTarget> preview;
        {
            std::lock_guard<std::mutex> g(ctx->layout_mutex);
            preview = ctx->preview;
        }
        if (!preview || width <= 0.0f || height <= 0.0f) return E_UNEXPECTED;

        const std::shared_ptr<LayoutEntry> entry =
            std::atomic_load(&ctx->current);
        const std::shared_ptr<const BrdPrintStyle> style =
            std::atomic_load(&ctx->style);
        if (!entry || !entry->layout || !style) return E_UNEXPECTED;
        const uint64_t count = brd_print_page_count(entry->layout);
        if (!count) return E_UNEXPECTED;

        UINT32 job_page = desired_job_page;
        if (job_page == JOB_PAGE_APPLICATION_DEFINED || job_page == 0
            || (uint64_t)job_page > count)
            job_page = 1;   /* probe B: APP_DEFINED previews page 1 */

        ComPtr<IUnknown> surface_unk;
        HRESULT hr = brd_print_machine_preview_texture(
            ctx->machine, (UINT32)ceilf(width), (UINT32)ceilf(height),
            &surface_unk);
        ComPtr<IDXGISurface> surface;
        if (SUCCEEDED(hr))
            hr = surface_unk.As(&surface);
        if (FAILED(hr)) {
            win_log(WIN_LOG_ERROR, "print: preview texture hr=0x%08lX",
                    (unsigned long)hr);
            return hr;
        }

        BrdPrintSpanStyle *spans = NULL;
        uint32_t span_count = 0;
        BrdDCmdList *cl = NULL;
        {
            std::lock_guard<std::mutex> g(ctx->work_mutex);
            const BrdPrintSpansResult sr = brd_print_page_spans(
                entry->layout, job_page, &spans, &span_count);
            if (sr == BRD_PRINT_SPANS_ERROR) {
                win_log(WIN_LOG_ERROR, "print: spans page %u", job_page);
                spans = NULL;
                span_count = 0;
            }
            BrdPrintPage p;
            fill_page(*ctx, *entry, *style, &p);
            p.spans = spans;
            p.span_count = span_count;
            hr = brd_print_machine_paint_page(ctx->machine, entry->layout,
                                              job_page, &p, &cl);
            free(spans);
        }
        if (FAILED(hr) || !cl) {
            win_log(WIN_LOG_ERROR, "print: preview paint %u hr=0x%08lX",
                    job_page, (unsigned long)hr);
            return FAILED(hr) ? hr : E_FAIL;
        }
        hr = brd_print_machine_draw_preview(ctx->machine, cl,
                                            surface.Get(), entry->dims.w,
                                            entry->dims.h);
        brd_print_page_release(cl);
        if (FAILED(hr))
            return hr;

        /* Every frame must reach the host: never skip DrawPage. The
         * lock only serializes the target call, not the paint above. */
        const ULONGLONG lock_start = GetTickCount64();
        std::lock_guard<std::recursive_mutex> g(ctx->preview_mutex);
        if (ctx->closed.load(std::memory_order_relaxed)
            || ctx->cancel.load(std::memory_order_relaxed))
            return E_ABORT;
        const ULONGLONG waited = GetTickCount64() - lock_start;
        const ULONGLONG call_start = GetTickCount64();
        hr = preview->DrawPage(job_page, surface.Get(), 96.0f, 96.0f);
        const ULONGLONG call_ms = GetTickCount64() - call_start;
        if (waited + call_ms >= 1000) {
            win_log(WIN_LOG_INFO,
                    "print: preview draw page %u waited %llu ms, call %llu ms",
                    job_page, (unsigned long long)waited,
                    (unsigned long long)call_ms);
        }
        return hr;
    }

private:
    std::weak_ptr<PrintJobContext> ctx_;
};

/* ── control plane (UI) ─────────────────────────────────────────────── */

namespace {

void publish_style(const std::shared_ptr<PrintJobContext> &ctx, bool syntax,
                   bool nums)
{
    auto s = std::make_shared<BrdPrintStyle>();
    s->syntax_colors = syntax;
    s->page_numbers = nums;
    std::atomic_store(&ctx->style,
                      std::static_pointer_cast<const BrdPrintStyle>(s));
    win_log(WIN_LOG_DEBUG, "print: style syntax=%d nums=%d",
            (int)syntax, (int)nums);
}

void invalidate_preview(const std::shared_ptr<PrintJobContext> &ctx)
{
    ComPtr<IPrintPreviewDxgiPackageTarget> preview;
    if (!copy_preview_target(ctx, preview)
        || ctx->closed.load(std::memory_order_relaxed)
        || ctx->cancel.load(std::memory_order_relaxed))
        return;
    /* The UI must never wait for the pool: defer and let the session
     * timer retry once DrawPage releases the target. */
    std::unique_lock<std::recursive_mutex> g(ctx->preview_mutex,
                                             std::try_to_lock);
    if (!g) {
        ctx->preview_invalidate_pending.store(true, std::memory_order_relaxed);
        win_log(WIN_LOG_DEBUG, "print: preview invalidate deferred");
        return;
    }
    ctx->preview_invalidate_pending.store(false, std::memory_order_relaxed);
    preview->InvalidatePreview();
}

std::wstring option_idwstring(IInspectable *id)
{
    HSTRING raw = nullptr;
    ComPtr<abi::IPropertyValue> pv;
    ComPtr<abi::IStringable> str;
    if (SUCCEEDED(id->QueryInterface(IID_PPV_ARGS(&pv))) && pv
        && SUCCEEDED(pv->GetString(&raw))) {
        WString s;
        s.h = raw;
        const std::wstring out = s.raw();
        raw = nullptr;   /* s owns it now */
        return out;
    }
    if (SUCCEEDED(id->QueryInterface(IID_PPV_ARGS(&str))) && str
        && SUCCEEDED(str->ToString(&raw))) {
        WString s;
        s.h = raw;
        const std::wstring out = s.raw();
        raw = nullptr;
        return out;
    }
    return std::wstring();
}

bool toggle_value(const ComPtr<wgod::IPrintOptionDetails> &opt, bool fallback)
{
    if (!opt) return fallback;
    ComPtr<IInspectable> v;
    if (FAILED(opt->get_Value(&v)) || !v) return fallback;
    ComPtr<abi::IPropertyValue> pv;
    unsigned char b = 0;
    if (SUCCEEDED(v.As(&pv)) && pv && SUCCEEDED(pv->GetBoolean(&b)))
        return b != 0;
    return fallback;
}

HRESULT box_bool(bool value, ComPtr<IInspectable> &out)
{
    ComPtr<abi::IPropertyValueStatics> pvs;
    HRESULT hr = g_cb.RoGetActivationFactory(
        WString(RuntimeClass_Windows_Foundation_PropertyValue).get(),
        IID_PPV_ARGS(&pvs));
    if (FAILED(hr))
        return hr;
    return pvs->CreateBoolean(value ? TRUE : FALSE, &out);
}

void persist_style(const std::shared_ptr<PrintJobContext> &ctx)
{
    if (!ctx->style_changed || ctx->persisted)
        return;
    const auto style = std::atomic_load(&ctx->style);
    if (style) {
        ctx->persisted = true;
        ctx->style_changed(ctx->cb_ud, style.get(), nullptr);
    }
}

} /* namespace */

static void print_session_teardown(std::shared_ptr<PrintJobContext> ctx,
                                   const char *why,
                                   bool window_being_destroyed);

static void teardown_async(const std::shared_ptr<PrintJobContext> &ctx,
                           const char *why);

static HRESULT on_print_task_requested(
    const std::shared_ptr<PrintJobContext> &ctx,
    wgp::IPrintTaskRequestedEventArgs *args)
{
    if (!ctx) return E_FAIL;
    assert(GetCurrentThreadId() == ctx->ui_tid);
    UiActionGuard busy(*ctx);
    if (ctx->closed.load(std::memory_order_relaxed)
        || ctx->cancel.load(std::memory_order_relaxed))
        return E_ABORT;
    if (ctx->task || ctx->job_started.load(std::memory_order_relaxed)) {
        win_log(WIN_LOG_WARN, "print: second print task rejected");
        return E_ABORT;
    }
    touch_session(ctx);
    win_log(WIN_LOG_DEBUG, "print: task requested");

    /* Handlers outlive the global session pointer: each one locks its own
     * context, so a late callback cannot touch a newer session. */
    std::weak_ptr<PrintJobContext> weak(ctx);

    ComPtr<wgp::IPrintTaskRequest> request;
    HRESULT hr = args ? args->get_Request(&request) : E_POINTER;
    if (FAILED(hr) || !request) {
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return FAILED(hr) ? hr : E_POINTER;
    }

    WString title(ctx->doc_name.c_str());
    ComPtr<wgp::IPrintDocumentSource> source_iface;
    HRESULT source_hr = ctx->source.As(&source_iface);
    if (FAILED(source_hr) || !source_iface) {
        win_log(WIN_LOG_ERROR, "print: source QI hr=0x%08lX",
                (unsigned long)source_hr);
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return FAILED(source_hr) ? source_hr : E_FAIL;
    }
    ComPtr<wgp::IPrintTaskSourceRequestedHandler> source_handler =
        Callback<wgp::IPrintTaskSourceRequestedHandler>(
            [weak, source_iface](wgp::IPrintTaskSourceRequestedArgs *a)
                -> HRESULT {
                return hr_guard("SourceRequested", [&]() -> HRESULT {
                    auto c = weak.lock();
                    if (!c || c->closed.load(std::memory_order_relaxed))
                        return E_FAIL;
                    log_tid("SourceRequested", *c);
                    if (!a) return E_POINTER;
                    return a->SetSource(source_iface.Get());
                });
            }).Get();
    hr = request->CreatePrintTask(title.get(), source_handler.Get(),
                                  &ctx->task);
    if (FAILED(hr) || !ctx->task) {
        win_log(WIN_LOG_ERROR, "print: CreatePrintTask hr=0x%08lX",
                (unsigned long)hr);
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return FAILED(hr) ? hr : E_FAIL;
    }

    const wgp::IPrintTask *task_for_completion = ctx->task.Get();
    ctx->task_handler = Callback<abi::ITypedEventHandler<
        wgp::PrintTask *, wgp::PrintTaskCompletedEventArgs *>>(
        [weak, task_for_completion](wgp::IPrintTask *sender,
                                    wgp::IPrintTaskCompletedEventArgs *a)
            -> HRESULT {
            return hr_guard("Completed", [&]() -> HRESULT {
                auto sess = weak.lock();
                wgp::PrintTaskCompletion completion =
                    wgp::PrintTaskCompletion_Failed;
                if (a)
                    a->get_Completion(&completion);
                win_log(WIN_LOG_INFO, "print: task completion %d",
                        (int)completion);
                if (!sess) return S_OK;
                if (sender && sender != task_for_completion) {
                    win_log(WIN_LOG_WARN,
                            "print: stale task completion ignored");
                    return S_OK;
                }
                log_tid("Completed", *sess);
                if (completion == wgp::PrintTaskCompletion_Submitted) {
                    sess->submitted.store(true, std::memory_order_relaxed);
                } else if (completion == wgp::PrintTaskCompletion_Failed) {
                    /* a cancelled session (document changed/closed) has
                     * already reported its reason, and post_ui's UI branch
                     * does not check the flags itself */
                    if (!sess->closed.load(std::memory_order_relaxed)
                        && !sess->cancel.load(std::memory_order_relaxed)) {
                        post_ui(sess, "failed toast",
                                [](const std::shared_ptr<PrintJobContext> &) {
                                    win_toast_show(
                                        L"Printing failed (see bred4_dbg.log).");
                                });
                    }
                } else {
                    win_log(WIN_LOG_INFO, "print: task not submitted (%d)",
                            (int)completion);
                }
                teardown_async(sess, "task completion");
                return S_OK;
            });
        }).Get();
    if (!ctx->task_handler
        || FAILED(ctx->task->add_Completed(ctx->task_handler.Get(),
                                           &ctx->task_token))) {
        win_log(WIN_LOG_ERROR, "print: add_Completed failed");
        teardown_async(ctx, "task init failed");
        return E_FAIL;
    }

    ComPtr<wgp::IPrintTask2> task2;
    if (SUCCEEDED(ctx->task.As(&task2)) && task2)
        task2->put_IsPreviewEnabled(TRUE);

    hr = ctx->task->get_Options(&ctx->options_core);
    if (FAILED(hr) || !ctx->options_core) {
        win_log(WIN_LOG_ERROR, "print: task options hr=0x%08lX",
                (unsigned long)hr);
        teardown_async(ctx, "task init failed");
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return FAILED(hr) ? hr : E_FAIL;
    }

    ComPtr<wgp::IPrintTaskOptionsCoreProperties> core_props;
    if (SUCCEEDED(ctx->options_core.As(&core_props))) {
        /* A4 is the default paper for the v1 print UI (job settings are
         * not persisted; the user can change it in the flyout). */
        core_props->put_MediaSize(wgp::PrintMediaSize_IsoA4);
    }

    ComPtr<wgp::IPrintTaskOptions2> options2;
    if (SUCCEEDED(ctx->options_core.As(&options2))) {
        ComPtr<wgp::IPrintPageRangeOptions> range_opts;
        if (SUCCEEDED(options2->get_PageRangeOptions(&range_opts))
            && range_opts) {
            range_opts->put_AllowAllPages(TRUE);
            range_opts->put_AllowCustomSetOfPages(TRUE);
        }
    }

    ComPtr<wgp::IPrintTaskOptionsCoreUIConfiguration> ui;
    const bool have_ui = SUCCEEDED(ctx->options_core.As(&ui)) && ui;

    ComPtr<wgod::IPrintTaskOptionDetailsStatic> details_static;
    hr = g_cb.RoGetActivationFactory(
        WString(RuntimeClass_Windows_Graphics_Printing_OptionDetails_PrintTaskOptionDetails)
            .get(),
        IID_PPV_ARGS(&details_static));
    if (SUCCEEDED(hr) && details_static
        && SUCCEEDED(details_static->GetFromPrintTaskOptions(
            ctx->options_core.Get(), &ctx->details))
        && ctx->details) {
        const auto sty = std::atomic_load(&ctx->style);
        const bool syntax = sty ? sty->syntax_colors : false;
        const bool nums = sty ? sty->page_numbers : true;
        ComPtr<wgod::IPrintOptionDetails> opt_syntax;
        ComPtr<wgod::IPrintOptionDetails> opt_nums;
        ComPtr<wgod::IPrintTaskOptionDetails2> details2;
        if (SUCCEEDED(ctx->details.As(&details2)) && details2) {
            for (int i = 0; i < 2; i++) {
                const wchar_t *id = i == 0 ? kToggleSyntax : kToggleNums;
                const wchar_t *label = i == 0 ? L"Print syntax colors"
                                              : L"Page numbers";
                ComPtr<wgod::IPrintOptionDetails> opt;
                if (SUCCEEDED(details2->CreateToggleOption(
                        WString(id).get(), WString(label).get(), &opt))
                    && opt) {
                    ComPtr<IInspectable> boxed;
                    unsigned char ok_set = FALSE;
                    if (SUCCEEDED(box_bool(i == 0 ? syntax : nums, boxed)))
                        opt->TrySetValue(boxed.Get(), &ok_set);
                    if (i == 0)
                        opt_syntax = opt;
                    else
                        opt_nums = opt;
                }
            }
        }
        ctx->opt_syntax = opt_syntax;
        ctx->opt_nums = opt_nums;
        if (have_ui) {
            ComPtr<abic::IVector<HSTRING>> displayed;
            if (SUCCEEDED(ui->get_DisplayedOptions(&displayed)) && displayed) {
                displayed->Append(WString(kToggleSyntax).get());
                displayed->Append(WString(kToggleNums).get());
            }
        }
        ctx->option_handler = Callback<abi::ITypedEventHandler<
            wgod::PrintTaskOptionDetails *,
            wgod::PrintTaskOptionChangedEventArgs *>>(
            [weak, opt_syntax, opt_nums](
                wgod::IPrintTaskOptionDetails *,
                wgod::IPrintTaskOptionChangedEventArgs *arg) -> HRESULT {
                return hr_guard("OptionChanged", [&]() -> HRESULT {
                    auto sess = weak.lock();
                    if (!sess || !arg
                        || sess->closed.load(std::memory_order_relaxed))
                        return S_OK;
                    touch_session(sess);
                    log_tid("OptionChanged", *sess);
                    ComPtr<IInspectable> id_obj;
                    if (FAILED(arg->get_OptionId(&id_obj)) || !id_obj)
                        return S_OK;
                    const std::wstring idstr = option_idwstring(id_obj.Get());
                    if (idstr != kToggleSyntax && idstr != kToggleNums)
                        return S_OK;
                    const bool syntax_on = toggle_value(opt_syntax, false);
                    const bool nums_on = toggle_value(opt_nums, true);
                    post_ui(sess, "style change",
                            [syntax_on, nums_on](
                                const std::shared_ptr<PrintJobContext> &c) {
                                publish_style(c, syntax_on, nums_on);
                                invalidate_preview(c);
                            });
                    return S_OK;
                });
            }).Get();
        if (FAILED(ctx->details->add_OptionChanged(ctx->option_handler.Get(),
                                                   &ctx->option_token)))
            win_log(WIN_LOG_ERROR, "print: add_OptionChanged failed");
    } else if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR,
                "print: option details factory hr=0x%08lX",
                (unsigned long)hr);
    }

    return S_OK;
}

/* ── teardown / message window ──────────────────────────────────────── */

/* UI thread. The context is taken by value: destroying the message window
 * drops the box's reference, and the window procedure itself may call
 * here. A submitted job is left alone so MakeDocument can finish Close. */
static void print_session_teardown(std::shared_ptr<PrintJobContext> ctx,
                                   const char *why,
                                   bool window_being_destroyed)
{
    if (ctx->closed.load(std::memory_order_relaxed))
        return;
    /* COM calls inside a control-plane action may pump messages; let the
     * action finish before tearing its objects down. */
    if (!window_being_destroyed && ctx->ui_action > 0) {
        std::weak_ptr<PrintJobContext> weak(ctx);
        HWND wnd = ctx->msg_wnd.load(std::memory_order_relaxed);
        try {
            std::lock_guard<std::mutex> g(ctx->queue_mutex);
            ctx->queue.push_back([weak, why]() {
                auto c = weak.lock();
                if (c && !c->closed.load(std::memory_order_relaxed))
                    print_session_teardown(c, why, false);
            });
        } catch (...) {
            win_log(WIN_LOG_ERROR, "print: deferred teardown failed");
            return;
        }
        if (wnd)
            PostMessageW(wnd, kPrintDispatch, 0, 0);
        return;
    }
    log_tid("teardown", *ctx);
    win_log(WIN_LOG_INFO, "print: teardown (%s)", why);
    if (s_sess == ctx)
        s_sess = NULL;
    ctx->closed = true;
    if (!ctx->submitted.load(std::memory_order_relaxed))
        ctx->cancel = true;
    {
        std::deque<std::function<void ()>> pending;
        {
            std::lock_guard<std::mutex> g(ctx->queue_mutex);
            pending.swap(ctx->queue);
        }
        while (!pending.empty()) {
            std::function<void ()> f = std::move(pending.front());
            pending.pop_front();
            try {
                f();
            } catch (const std::bad_alloc &) {
                win_log(WIN_LOG_ERROR, "print: teardown task out of memory");
            } catch (...) {
                win_log(WIN_LOG_ERROR, "print: teardown task exception");
            }
        }
    }
    persist_style(ctx);
    if (!ctx->revoked) {
        ctx->revoked = true;
        if (ctx->manager && ctx->requested_token.value)
            ctx->manager->remove_PrintTaskRequested(ctx->requested_token);
        if (ctx->details && ctx->option_token.value)
            ctx->details->remove_OptionChanged(ctx->option_token);
        if (ctx->task && ctx->task_token.value)
            ctx->task->remove_Completed(ctx->task_token);
    }
    if (!ctx->submitted.load(std::memory_order_relaxed))
        brd_print_job_cancel(ctx->machine);   /* breaks a live job */
    HWND wnd = ctx->msg_wnd.exchange(nullptr);
    if (wnd) {
        KillTimer(wnd, kTimerSession);
        if (!window_being_destroyed)
            DestroyWindow(wnd);
    }
    ctx->task.Reset();
    ctx->task_handler.Reset();
    ctx->details.Reset();
    ctx->option_handler.Reset();
    ctx->opt_syntax.Reset();
    ctx->opt_nums.Reset();
    ctx->show_action.Reset();
    ctx->show_handler.Reset();
    ctx->source.Reset();
    ctx->manager.Reset();
    ctx->preview_invalidate_pending.store(false, std::memory_order_relaxed);
    ctx->preview_count_pending.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> g(ctx->layout_mutex);
        /* No preview_mutex here: an in-flight call holds its own
         * reference, and closed=true stops new calls. */
        ctx->preview.Reset();
        /* readers atomic_load(&current) without this lock: a plain
         * assignment would publish a torn shared_ptr pair */
        std::atomic_store(&ctx->current, std::shared_ptr<LayoutEntry>());
        ctx->cache.clear();
    }
}

static void teardown_async(const std::shared_ptr<PrintJobContext> &ctx,
                           const char *why)
{
    if (!ctx || ctx->closed.load(std::memory_order_relaxed))
        return;
    if (GetCurrentThreadId() == ctx->ui_tid) {
        print_session_teardown(ctx, why, false);
        return;
    }
    HWND wnd = ctx->msg_wnd.load(std::memory_order_relaxed);
    if (!wnd) {
        win_log(WIN_LOG_ERROR, "print: teardown without a message window");
        return;
    }
    std::weak_ptr<PrintJobContext> weak(ctx);
    try {
        std::lock_guard<std::mutex> g(ctx->queue_mutex);
        ctx->queue.push_back([weak, why]() {
            auto c = weak.lock();
            if (c && !c->closed.load(std::memory_order_relaxed))
                print_session_teardown(c, why, false);
        });
    } catch (const std::bad_alloc &) {
        win_log(WIN_LOG_ERROR, "print: teardown queue out of memory");
        return;
    } catch (...) {
        win_log(WIN_LOG_ERROR, "print: teardown queue exception");
        return;
    }
    if (!PostMessageW(wnd, kPrintDispatch, 0, 0))
        win_log(WIN_LOG_ERROR, "print: teardown dispatch failed");
}

static void print_session_tick(const std::shared_ptr<PrintJobContext> &ctx)
{
    if (ctx->closed.load(std::memory_order_relaxed) || ctx->ui_action > 0)
        return;
    const ULONGLONG idle = GetTickCount64()
        - ctx->last_activity.load(std::memory_order_relaxed);
    if (idle >= kSessionBackstopMs) {
        print_session_teardown(ctx, "session backstop timeout", false);
        return;
    }
    if (!ctx->task && !ctx->job_started.load(std::memory_order_relaxed)
        && idle >= kNoTaskIdleMs) {
        print_session_teardown(ctx, "session idle timeout", false);
        return;
    }
    if (!ctx->mismatch && ctx->src_doc
        && ctx->src_doc->content_version != ctx->snapshot_version) {
        ctx->mismatch = true;
        if (ctx->job_started.load(std::memory_order_relaxed)) {
            win_log(WIN_LOG_INFO,
                    "print: document changed during the job; printing the snapshot");
            return;
        }
        win_toast_show(L"Document changed. Printing canceled.");
        print_session_teardown(ctx, "document changed", false);
        return;
    }
    /* Retry a deferred preview invalidation; still non-blocking. */
    if (ctx->preview_invalidate_pending.load(std::memory_order_relaxed)) {
        ComPtr<IPrintPreviewDxgiPackageTarget> preview;
        if (!copy_preview_target(ctx, preview)) {
            ctx->preview_invalidate_pending.store(false,
                                                  std::memory_order_relaxed);
            return;
        }
        std::unique_lock<std::recursive_mutex> g(ctx->preview_mutex,
                                                 std::try_to_lock);
        if (g) {
            ctx->preview_invalidate_pending.store(false,
                                                  std::memory_order_relaxed);
            preview->InvalidatePreview();
        }
    }
    /* Retry a deferred preview page count from the current layout. */
    if (ctx->preview_count_pending.load(std::memory_order_relaxed)) {
        std::shared_ptr<LayoutEntry> cur = std::atomic_load(&ctx->current);
        ComPtr<IPrintPreviewDxgiPackageTarget> preview;
        if (!copy_preview_target(ctx, preview) || !cur || !cur->layout) {
            ctx->preview_count_pending.store(false,
                                             std::memory_order_relaxed);
        } else {
            std::unique_lock<std::recursive_mutex> g(ctx->preview_mutex,
                                                     std::try_to_lock);
            if (g) {
                preview->SetJobPageCount(
                    FinalPageCount,
                    (UINT32)brd_print_page_count(cur->layout));
                ctx->preview_count_pending.store(false,
                                                 std::memory_order_relaxed);
            }
        }
    }
}

static void dispatch_queue(const std::shared_ptr<PrintJobContext> &ctx);

static LRESULT CALLBACK print_ctl_wndproc_impl(HWND wnd, UINT msg, WPARAM wp,
                                               LPARAM lp)
{
    auto box = (std::shared_ptr<PrintJobContext> *)
        GetWindowLongPtrW(wnd, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE: {
        auto create = (LPCREATESTRUCTW)lp;
        const auto *src =
            (const std::shared_ptr<PrintJobContext> *)create->lpCreateParams;
        if (!src) return FALSE;
        auto *adopted =
            new (std::nothrow) std::shared_ptr<PrintJobContext>(*src);
        if (!adopted) return FALSE;
        SetWindowLongPtrW(wnd, GWLP_USERDATA, (LONG_PTR)adopted);
        return TRUE;
    }
    case kPrintDispatch:
        if (box && *box) {
            std::shared_ptr<PrintJobContext> sess = *box;
            if (!sess->dispatch_logged.exchange(true))
                log_tid("dispatch", *sess);
            dispatch_queue(sess);
        }
        return 0;
    case WM_TIMER: {
        if (!box || !*box) return 0;
        std::shared_ptr<PrintJobContext> sess = *box;
        if (sess->closed.load(std::memory_order_relaxed)
            || sess->cancel.load(std::memory_order_relaxed))
            return 0;
        if (wp == kTimerSession) {
            if (!sess->timer_logged.exchange(true))
                log_tid("timer", *sess);
            print_session_tick(sess);
        }
        return 0;
    }
    case WM_DESTROY:
        if (box && *box && s_sess == *box) {
            std::shared_ptr<PrintJobContext> sess = *box;
            print_session_teardown(sess, "window destroyed", true);
        }
        return 0;
    case WM_NCDESTROY:
        if (box) {
            delete box;
            SetWindowLongPtrW(wnd, GWLP_USERDATA, 0);
        }
        return 0;
    default:
        return DefWindowProcW(wnd, msg, wp, lp);
    }
}

static LRESULT CALLBACK print_ctl_wndproc(HWND wnd, UINT msg, WPARAM wp,
                                          LPARAM lp)
{
    try {
        return print_ctl_wndproc_impl(wnd, msg, wp, lp);
    } catch (const std::bad_alloc &) {
        win_log(WIN_LOG_ERROR, "print: wndproc out of memory (msg %u)", msg);
    } catch (...) {
        win_log(WIN_LOG_ERROR, "print: wndproc exception (msg %u)", msg);
    }
    return 0;
}

static bool register_ctl_class(HINSTANCE inst)
{
    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = print_ctl_wndproc;
    wc.hInstance = inst;
    wc.lpszClassName = L"Bred4PrintCtl";
    return RegisterClassW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

/* ── gate ───────────────────────────────────────────────────────────── */

static bool winrt_gate_init(void)
{
    HMODULE cb = win_load_system_dll(L"combase.dll");
    if (!cb) {
        win_log(WIN_LOG_INFO, "print: no combase (pre-Win8), print UI off");
        return false;
    }
    g_cb.RoInitialize = (HRESULT (WINAPI *)(RO_INIT_TYPE))
        (void *)GetProcAddress(cb, "RoInitialize");
    g_cb.RoGetActivationFactory = (HRESULT (WINAPI *)(HSTRING, REFIID, void **))
        (void *)GetProcAddress(cb, "RoGetActivationFactory");
    g_cb.WindowsCreateString = (HRESULT (WINAPI *)(PCWSTR, UINT32, HSTRING *))
        (void *)GetProcAddress(cb, "WindowsCreateString");
    g_cb.WindowsDeleteString = (HRESULT (WINAPI *)(HSTRING))
        (void *)GetProcAddress(cb, "WindowsDeleteString");
    g_cb.WindowsGetStringRawBuffer = (PCWSTR (WINAPI *)(HSTRING, UINT32 *))
        (void *)GetProcAddress(cb, "WindowsGetStringRawBuffer");
    if (!g_cb.RoInitialize || !g_cb.RoGetActivationFactory
        || !g_cb.WindowsCreateString || !g_cb.WindowsDeleteString
        || !g_cb.WindowsGetStringRawBuffer) {
        win_log(WIN_LOG_ERROR, "print: combase exports missing");
        return false;
    }
    /* RoInitialize may report the STA that dialog code already created
     * (S_FALSE); RPC_E_CHANGED_MODE means the apartment cannot host the
     * WinRT print UI. Never RoUninitialize (it kills the apartment). */
    const HRESULT hr_init = g_cb.RoInitialize(RO_INIT_SINGLETHREADED);
    if (hr_init == RPC_E_CHANGED_MODE) {
        win_log(WIN_LOG_ERROR, "print: RoInitialize changed mode hr=0x%08lX",
                (unsigned long)hr_init);
        return false;
    }
    if (FAILED(hr_init)) {
        win_log(WIN_LOG_ERROR, "print: RoInitialize hr=0x%08lX",
                (unsigned long)hr_init);
        return false;
    }
    const HRESULT hr = g_cb.RoGetActivationFactory(
        WString(RuntimeClass_Windows_Graphics_Printing_PrintManager).get(),
        IID_PPV_ARGS(&g_interop));
    if (FAILED(hr) || !g_interop) {
        win_log(WIN_LOG_INFO, "print: PrintManager factory hr=0x%08lX",
                (unsigned long)hr);
        return false;
    }
    win_log(WIN_LOG_DEBUG, "print: WinRT gate ok");
    return true;
}

/* The gate, the interop pointer and the STA are bound to the first
 * calling thread (the UI thread today); a failure is cached forever. */
bool win_print_winrt_available(void)
{
    static std::once_flag once;
    static bool available = false;
    std::call_once(once, []() { available = winrt_gate_init(); });
    return available;
}

/* ── session start ──────────────────────────────────────────────────── */

static bool win_print_winrt_show_impl(HWND owner, BrdDoc *doc,
                    const WCHAR *doc_name,
                    const WinPrintParams *params, WinPrintChangedFn changed,
                    void *ud)
{
    if (!owner || !doc || !params) return false;
    if (!win_print_winrt_available()) {
        win_log(WIN_LOG_INFO, "print: unavailable, print session skipped");
        return false;
    }
    if (s_sess) {
        if (s_sess->closed.load(std::memory_order_relaxed)
            || !s_sess->show_action) {
            std::shared_ptr<PrintJobContext> stale = s_sess;
            s_sess = NULL;
            print_session_teardown(stale, "stale session replaced", false);
        } else {
            win_log(WIN_LOG_INFO, "print: session already active");
            return false;
        }
    }
    BrdPrintMachine *machine = brd_print_machine_create();
    std::unique_ptr<BrdPrintMachine, void (*)(BrdPrintMachine *)> machine_owner(
        machine, brd_print_machine_destroy);
    if (!machine) {
        win_toast_show(L"Printing needs Direct2D/Direct3D support.");
        return false;
    }
    float cw = 0, lh = 0, asc = 0;
    if (!brd_print_machine_set_font(machine, params->font_px, &cw, &lh,
                                    &asc)) {
        win_log(WIN_LOG_ERROR, "print: machine font failed");
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return false;
    }

    auto ctx = std::make_shared<PrintJobContext>();
    ctx->machine = machine_owner.release();
    ctx->ui_tid = GetCurrentThreadId();
    ctx->src_doc = doc;
    ctx->snapshot_version = doc->content_version;
    ctx->tab_size = doc->tab_size > 0 ? (uint32_t)doc->tab_size : 4u;
    ctx->cell_w = cw;
    ctx->line_h = lh;
    ctx->colors = params->colors;
    ctx->syntax_palette.assign(params->colors.syntax,
                               params->colors.syntax
                                   + params->colors.syntax_count);
    ctx->colors.syntax = ctx->syntax_palette.empty()
        ? NULL : ctx->syntax_palette.data();
    ctx->margins = params->margins;
    if (doc_name && doc_name[0]) {
        const WCHAR *last = doc_basename(doc_name);
        ctx->doc_name.assign(last, last + wcslen(last));
    }
    ctx->style_changed = changed;
    ctx->cb_ud = ud;
    touch_session(ctx);
    publish_style(ctx, params->style.syntax_colors,
                  params->style.page_numbers);
    ctx->frozen = brd_print_layout_create_snapshot(doc, win_vmem_ops());
    if (!ctx->frozen) {
        win_toast_show(L"Print layout failed.");
        return false;
    }

    std::shared_ptr<LayoutEntry> entry = ensure_layout(ctx, dims_a4());
    if (!entry) {
        win_toast_show(L"Print layout failed.");
        return false;   /* ctx dies here, destroying the machine */
    }
    if (brd_print_page_count(entry->layout) == 0) {
        win_toast_show(L"Nothing to print.");
        return false;
    }

    if (!register_ctl_class((HINSTANCE)GetWindowLongPtrW(owner, GWLP_HINSTANCE))) {
        win_log(WIN_LOG_ERROR, "print: ctl class failed");
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return false;
    }
    /* WM_NCCREATE copies ctx into the window's own box and owns it from then
     * on, including a late CreateWindowExW failure that reaches WM_NCDESTROY. */
    HWND wnd = CreateWindowExW(
        0, L"Bred4PrintCtl", L"", WS_CHILD, 0, 0, 0, 0, owner, NULL,
        (HINSTANCE)GetWindowLongPtrW(owner, GWLP_HINSTANCE), (LPVOID)&ctx);
    if (!wnd) {
        win_log(WIN_LOG_ERROR, "print: ctl window failed (err %lu)",
                GetLastError());
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return false;
    }
    ctx->msg_wnd.store(wnd);

    ctx->source = Microsoft::WRL::Make<PrintDocumentSource>(
        std::weak_ptr<PrintJobContext>(ctx));
    if (!ctx->source) {
        win_log(WIN_LOG_ERROR, "print: document source failed");
        DestroyWindow(wnd);
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return false;
    }

    HRESULT hr = g_interop->GetForWindow(owner, IID_PPV_ARGS(&ctx->manager));
    if (FAILED(hr) || !ctx->manager) {
        win_log(WIN_LOG_ERROR, "print: GetForWindow hr=0x%08lX",
                (unsigned long)hr);
        DestroyWindow(wnd);
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return false;
    }

    std::weak_ptr<PrintJobContext> weak(ctx);
    ctx->requested_handler =
        Callback<abi::ITypedEventHandler<wgp::PrintManager *,
                                         wgp::PrintTaskRequestedEventArgs *>>(
            [weak](wgp::IPrintManager *,
                   wgp::IPrintTaskRequestedEventArgs *args) -> HRESULT {
                return hr_guard("PrintTaskRequested", [&]() -> HRESULT {
                    auto c = weak.lock();
                    if (!c || c->closed.load(std::memory_order_relaxed))
                        return E_FAIL;
                    log_tid("PrintTaskRequested", *c);
                    ComPtr<wgp::IPrintTaskRequestedEventArgs> args_ref(args);
                    if (!args_ref) return E_POINTER;
                    return run_on_ui(
                        c, "PrintTaskRequested",
                        [args_ref](const std::shared_ptr<PrintJobContext> &cc) {
                            return on_print_task_requested(cc,
                                                           args_ref.Get());
                        },
                        5000);
                });
            }).Get();
    hr = ctx->manager->add_PrintTaskRequested(ctx->requested_handler.Get(),
                                              &ctx->requested_token);
    if (FAILED(hr)) {
        win_log(WIN_LOG_ERROR, "print: add_PrintTaskRequested hr=0x%08lX",
                (unsigned long)hr);
        DestroyWindow(wnd);
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return false;
    }
    s_sess = ctx;

    ctx->show_handler =
        Callback<abi::IAsyncOperationCompletedHandler<bool>>(
            [weak](abi::IAsyncOperation<bool> *op, abi::AsyncStatus status)
                -> HRESULT {
                return hr_guard("ShowUI", [&]() -> HRESULT {
                    boolean shown = FALSE;
                    HRESULT op_hr = E_FAIL;
                    if (op)
                        op_hr = op->GetResults(&shown);
                    win_log(WIN_LOG_INFO,
                            "print: show ui status %d shown %d (hr 0x%08lX)",
                            (int)status, (int)shown, (unsigned long)op_hr);
                    auto c = weak.lock();
                    if (!c || c->closed.load(std::memory_order_relaxed))
                        return S_OK;
                    log_tid("ShowUI", *c);
                    if (status != abi::AsyncStatus::Completed
                        || FAILED(op_hr) || !shown)
                        teardown_async(c, "show ui failed");
                    return S_OK;
                });
            }).Get();
    if (!ctx->show_handler) {
        win_log(WIN_LOG_ERROR, "print: show handler failed");
        teardown_async(ctx, "show handler failed");
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return false;
    }
    hr = g_interop->ShowPrintUIForWindowAsync(
        owner, IID_PPV_ARGS(&ctx->show_action));
    if (FAILED(hr) || !ctx->show_action) {
        win_log(WIN_LOG_ERROR, "print: ShowPrintUIForWindowAsync hr=0x%08lX",
                (unsigned long)hr);
        teardown_async(ctx, "show ui failed");
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return false;
    }
    if (FAILED(ctx->show_action->put_Completed(ctx->show_handler.Get()))) {
        win_log(WIN_LOG_ERROR, "print: put_Completed failed");
        teardown_async(ctx, "show ui failed");
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
        return false;
    }
    if (ctx->closed.load(std::memory_order_relaxed)
        || !ctx->msg_wnd.load(std::memory_order_relaxed))
        return false;
    SetTimer(wnd, kTimerSession, 1000, NULL);
    win_log(WIN_LOG_INFO, "print: session started (font %.1f DIP, cell %.2f)",
            (double)params->font_px, (double)cw);
    return true;
}

bool win_print_winrt_show(HWND owner, BrdDoc *doc, const WCHAR *doc_name,
                          const WinPrintParams *params,
                          WinPrintChangedFn changed, void *ud)
{
    try {
        return win_print_winrt_show_impl(owner, doc, doc_name, params,
                                         changed, ud);
    } catch (const std::bad_alloc &) {
        win_log(WIN_LOG_ERROR, "print: show out of memory");
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
    } catch (...) {
        win_log(WIN_LOG_ERROR, "print: show exception");
        win_toast_show(L"Printing failed to start (see bred4_dbg.log).");
    }
    win_print_winrt_session_abort();
    return false;
}

void win_print_winrt_session_abort(void)
{
    std::shared_ptr<PrintJobContext> sess = s_sess;
    if (sess)
        print_session_teardown(sess, "document replaced", false);
}

void win_print_winrt_shutdown(void)
{
    win_print_winrt_session_abort();
    const auto deadline = std::chrono::steady_clock::now()
        + std::chrono::seconds(5);
    while (g_callbacks.load(std::memory_order_acquire) > 0
           && std::chrono::steady_clock::now() < deadline)
        Sleep(10);
    const int left = g_callbacks.load(std::memory_order_relaxed);
    if (left > 0)
        win_log(WIN_LOG_WARN,
                "print: %d data callbacks still running at shutdown", left);
    else
        win_log(WIN_LOG_DEBUG, "print: shutdown wait complete");
}

/* ── direct print (CLI, no flyout) ──────────────────────────────────── */

static bool win_print_winrt_direct_impl(BrdDoc *doc, const WCHAR *doc_name,
                      const WinPrintParams *params, const WCHAR *printer,
                      const WCHAR *out_path, const BrdPrintPageRange *range)
{
    if (!doc || !params || !printer || !printer[0]) return false;
    /* the flyout path gets its apartment from the runtime gate; the
     * direct path never goes through it, so ensure STA here */
    HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED
                                        | COINIT_DISABLE_OLE1DDE);
    if (FAILED(co) && co != RPC_E_CHANGED_MODE) {
        win_log(WIN_LOG_ERROR, "print: CoInitializeEx hr=0x%08lX",
                (unsigned long)co);
        return false;
    }
    struct CoGuard {
        bool on;
        ~CoGuard() { if (on) CoUninitialize(); }
    } co_guard{ SUCCEEDED(co) };
    BrdPrintMachine *machine = brd_print_machine_create();
    std::unique_ptr<BrdPrintMachine, void (*)(BrdPrintMachine *)> machine_owner(
        machine, brd_print_machine_destroy);
    if (!machine) {
        win_toast_show(L"Printing needs Direct2D/Direct3D support.");
        return false;
    }
    float cw = 0, lh = 0, asc = 0;
    if (!brd_print_machine_set_font(machine, params->font_px, &cw, &lh,
                                    &asc)) {
        win_log(WIN_LOG_ERROR, "print: machine font failed");
        return false;
    }

    /* the shared build path, without the flyout-only bits: a context
     * owns the machine and the A4-default layout cache */
    auto ctx = std::make_shared<PrintJobContext>();
    ctx->machine = machine_owner.release();
    ctx->ui_tid = GetCurrentThreadId();
    ctx->src_doc = doc;
    ctx->snapshot_version = doc->content_version;
    ctx->tab_size = doc->tab_size > 0 ? (uint32_t)doc->tab_size : 4u;
    ctx->cell_w = cw;
    ctx->line_h = lh;
    ctx->colors = params->colors;
    ctx->syntax_palette.assign(params->colors.syntax,
                               params->colors.syntax
                                   + params->colors.syntax_count);
    ctx->colors.syntax = ctx->syntax_palette.empty()
        ? NULL : ctx->syntax_palette.data();
    ctx->margins = params->margins;
    if (doc_name && doc_name[0]) {
        const WCHAR *last = doc_basename(doc_name);
        ctx->doc_name.assign(last, last + wcslen(last));
    }
    publish_style(ctx, params->style.syntax_colors,
                  params->style.page_numbers);
    ctx->frozen = brd_print_layout_create_snapshot(doc, win_vmem_ops());
    if (!ctx->frozen) {
        win_toast_show(L"Print layout failed.");
        return false;
    }

    PageDims dims = dims_a4();
    if (!printer_dims(printer, &dims))
        win_log(WIN_LOG_WARN,
                "print: printer geometry unavailable, using A4 (%ls)",
                printer);
    std::shared_ptr<LayoutEntry> entry = ensure_layout(ctx, dims);
    if (!entry) {
        win_toast_show(L"Print layout failed.");
        return false;   /* ctx dies here, destroying the machine */
    }
    if (brd_print_page_count(entry->layout) == 0) {
        win_toast_show(L"Nothing to print.");
        return false;
    }
    const uint64_t count = brd_print_page_count(entry->layout);

    /* the CLI range (1-based inclusive), clamped; empty result fails */
    uint64_t first_page = 1, last_page = count;
    if (!brd_print_resolve_range(count, range, &first_page, &last_page)) {
        win_toast_show(L"Nothing to print for the page range.");
        win_log(WIN_LOG_WARN, "print: page range %u-%u empty (%llu pages)",
                range ? range->first : 0u, range ? range->last : 0u,
                (unsigned long long)count);
        return false;
    }

    /* the output stream captures the job bytes (MS Print to PDF: PDF) */
    ComPtr<IStream> output;
    if (out_path && out_path[0]
        && FAILED(CreateStreamOnHGlobal(NULL, TRUE, &output))) {
        win_log(WIN_LOG_ERROR, "print: output stream create failed");
        return false;
    }

    std::wstring job = L"Bred4 - ";
    job += ctx->doc_name;
    ComPtr<IStream> ticket;
    HRESULT hr = brd_print_default_ticket(printer, &ticket);
    if (FAILED(hr) || !ticket) {
        win_log(WIN_LOG_ERROR, "print: default ticket failed hr=0x%08lX",
                (unsigned long)hr);
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
        return false;
    }
    hr = brd_print_job_begin_named(machine, printer, job.c_str(),
                                   output.Get(), ticket.Get(), 300.0f);
    bool page_failed = false;
    if (SUCCEEDED(hr)) {
        for (uint64_t page = first_page; page <= last_page
                                        && SUCCEEDED(hr); page++) {
            BrdPrintSpanStyle *spans = NULL;
            uint32_t span_count = 0;
            const BrdPrintSpansResult sr = brd_print_page_spans(
                entry->layout, page, &spans, &span_count);
            if (sr == BRD_PRINT_SPANS_ERROR) {
                win_log(WIN_LOG_ERROR, "print: spans page %llu",
                        (unsigned long long)page);
                spans = NULL;
                span_count = 0;
            }
            BrdPrintPage p;
            fill_page(*ctx, *entry, params->style, &p);
            p.spans = spans;
            p.span_count = span_count;
            BrdDCmdList *cl = NULL;
            hr = brd_print_machine_paint_page(machine, entry->layout, page,
                                              &p, &cl);
            free(spans);
            if (SUCCEEDED(hr) && cl)
                hr = brd_print_job_add_page(machine, cl, entry->dims.w,
                                            entry->dims.h);
            if (cl)
                brd_print_page_release(cl);
            if (FAILED(hr)) {
                win_log(WIN_LOG_ERROR, "print: direct page %llu hr=0x%08lX",
                        (unsigned long long)page, (unsigned long)hr);
                page_failed = true;
                break;
            }
        }
        if (page_failed || FAILED(hr))
            brd_print_job_cancel(machine);
        const HRESULT hr_close = brd_print_job_close(machine);
        if (page_failed) {
            if (SUCCEEDED(hr_close))
                win_log(WIN_LOG_WARN,
                        "print: direct close succeeded after a failed page");
            if (SUCCEEDED(hr))
                hr = E_FAIL;
        } else if (SUCCEEDED(hr)) {
            hr = hr_close;
        }
    }

    bool ok = SUCCEEDED(hr) && !page_failed;
    size_t out_len = 0;
    if (output) {
        /* read the captured job bytes back out of the HGlobal */
        std::vector<uint8_t> bytes;
        LARGE_INTEGER zero = {};
        const HRESULT seek_hr = output->Seek(zero, STREAM_SEEK_SET, NULL);
        if (FAILED(seek_hr)) {
            win_log(WIN_LOG_ERROR, "print: output seek hr=0x%08lX",
                    (unsigned long)seek_hr);
            ok = false;
        } else {
            uint8_t chunk[65536];
            for (;;) {
                ULONG got = 0;
                HRESULT rd = output->Read(chunk, sizeof chunk, &got);
                if (FAILED(rd)) {
                    win_log(WIN_LOG_ERROR, "print: output read hr=0x%08lX",
                            (unsigned long)rd);
                    ok = false;
                    break;
                }
                if (got)
                    bytes.insert(bytes.end(), chunk, chunk + got);
                if (rd != S_OK || !got)
                    break;
            }
        }
        out_len = bytes.size();
        if (ok && out_path && out_path[0] && out_len > 0) {
            DWORD werr = 0;
            if (!win_file_write_atomic(out_path, bytes.data(), bytes.size(),
                                       &werr)) {
                win_log(WIN_LOG_ERROR,
                        "print: out file write failed (err %lu)",
                        (unsigned long)werr);
                ok = false;
            }
        }
        if (!out_len)
            win_log(WIN_LOG_WARN, "print: job output stream is empty");
    }
    win_log(WIN_LOG_INFO, "print: direct %ls -> %ls hr=0x%08lX out=%zu",
            printer, out_path && out_path[0] ? out_path : L"(printer)",
            (unsigned long)hr, out_len);
    if (!ok)
        win_toast_show(L"Printing failed (see bred4_dbg.log).");
    return ok && (!out_path || !out_path[0] || out_len > 0);
}

bool win_print_winrt_direct(BrdDoc *doc, const WCHAR *doc_name,
                            const WinPrintParams *params, const WCHAR *printer,
                            const WCHAR *out_path,
                            const BrdPrintPageRange *range)
{
    try {
        return win_print_winrt_direct_impl(doc, doc_name, params, printer,
                                           out_path, range);
    } catch (const std::bad_alloc &) {
        win_log(WIN_LOG_ERROR, "print: direct out of memory");
    } catch (...) {
        win_log(WIN_LOG_ERROR, "print: direct exception");
    }
    return false;
}
