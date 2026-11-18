#include "win_dark.h"
#include "win_chrome.h"
#include "win_log.h"

#include <Darkmodelib.h>

namespace {

constexpr wchar_t kDialogClass[] = L"#32770";

bool g_inited;
bool g_supported;
bool g_installed;
bool g_dark;

void log_state()
{
    win_log(WIN_LOG_INFO,
            "dark: dmlib %d.%d.%d supported=%d systemDark=%d build=%lu",
            dmlib::getLibInfo(static_cast<int>(dmlib::LibInfo::verMajor)),
            dmlib::getLibInfo(static_cast<int>(dmlib::LibInfo::verMinor)),
            dmlib::getLibInfo(static_cast<int>(dmlib::LibInfo::verRevision)),
            g_supported ? 1 : 0,
            dmlib::isDarkModeReg() ? 1 : 0,
            (unsigned long)dmlib::getWindowsBuildNumber());
}

void apply_colors(bool dark)
{
    if (!dark) return;
    const WinChromeColors *c = win_chrome_colors();
    dmlib::Colors colors{};
    colors.background = c->background;
    colors.ctrlBackground = c->ctrl;
    colors.hotBackground = c->hot;
    colors.dlgBackground = c->dlg;
    colors.errorBackground = c->error;
    colors.text = c->text;
    colors.darkerText = c->dim;
    colors.disabledText = c->disabled;
    colors.linkText = c->hot_edge;
    colors.edge = c->edge;
    colors.hotEdge = c->hot_edge;
    colors.disabledEdge = c->edge;
    colors.highlight = c->highlight;
    dmlib::setThemeColors(&colors);
}

void theme_toolbar(HWND toolbar)
{
    if (!toolbar) return;
    dmlib::setDarkLineAbovePanelToolbar(toolbar);
    dmlib::setDarkTooltips(toolbar,
                           static_cast<UINT>(dmlib::ToolTipsType::toolbar));
}

void install_frame_subclasses(HWND main, HWND toolbar, HWND status)
{
    if (g_installed) {
        /* The toolbar is recreated on DPI changes; the line and the
         * tooltips must follow the fresh handle. */
        theme_toolbar(toolbar);
        return;
    }
    if (main) {
        dmlib::setDarkWndNotifySafeEx(main, false, true);
        dmlib::setWindowEraseBgSubclass(main);
        dmlib::setWindowMenuBarSubclass(main);
    }
    if (status) dmlib::setStatusBarCtrlSubclass(status);
    theme_toolbar(toolbar);
    g_installed = true;
}

void repaint_frame(HWND main, HWND toolbar, HWND status)
{
    if (toolbar) InvalidateRect(toolbar, nullptr, TRUE);
    if (status) InvalidateRect(status, nullptr, TRUE);
    if (main) {
        RedrawWindow(main, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN
                     | RDW_UPDATENOW | RDW_FRAME);
    }
}

/* Nested dialog pages paint their own background with the #32770 class
 * brush, and the dialog manager answers WM_CTLCOLOR* without bubbling
 * to the frame — so the subclasses must sit on the page itself. */
BOOL CALLBACK theme_dialog_child(HWND child, LPARAM /*lp*/)
{
    WCHAR cls[64];
    if (GetClassNameW(child, cls, static_cast<int>(ARRAYSIZE(cls))) > 0
        && lstrcmpW(cls, kDialogClass) == 0) {
        dmlib::setWindowEraseBgSubclass(child);
        dmlib::setWindowCtlColorSubclass(child);
    }
    return TRUE;
}

} // namespace

bool win_dark_init(void)
{
    if (g_inited) return g_supported;
    g_inited = true;
    dmlib::initDarkModeEx(nullptr);
    g_supported = dmlib::isExperimentalSupported();
    win_chrome_set_theme_hook(win_dark_theme_window);
    log_state();
    return g_supported;
}

bool win_dark_capable(void)
{
    return g_inited && g_supported;
}

bool win_dark_system_is_dark(void)
{
    return dmlib::isDarkModeReg();
}

void win_dark_apply_chrome(HWND main, HWND toolbar, HWND status, bool dark)
{
    if (!win_dark_capable()) return;
    g_dark = dark;

    /* Light stays classic so the dmlib subclass procs pass everything
     * through to the original window procedures. */
    dmlib::setDarkModeConfigEx(dark ? 1u : 3u);
    apply_colors(dark);
    install_frame_subclasses(main, toolbar, status);
    if (main) dmlib::setDarkTitleBarEx(main, true);
    repaint_frame(main, toolbar, status);
}

void win_dark_theme_window(HWND wnd)
{
    if (!wnd || !win_dark_capable()) return;

    WCHAR cls[64];
    if (GetClassNameW(wnd, cls, static_cast<int>(ARRAYSIZE(cls))) > 0
        && lstrcmpW(cls, TOOLTIPS_CLASSW) == 0) {
        dmlib::setDarkTooltips(wnd,
                               static_cast<UINT>(dmlib::ToolTipsType::tooltip));
        return;
    }

    if (win_chrome_is_dark()) {
        dmlib::setDarkWndNotifySafeEx(wnd, false, true);
        /* setDarkWndNotifySafeEx covers the controls but not the
         * dialog's own background. */
        dmlib::setWindowEraseBgSubclass(wnd);
        EnumChildWindows(wnd, theme_dialog_child, 0);
    } else {
        dmlib::setChildCtrlsTheme(wnd);
        dmlib::setDarkTitleBarEx(wnd, true);
    }
    RedrawWindow(wnd, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN
                 | RDW_UPDATENOW | RDW_FRAME);
}

HRESULT win_dark_task_dialog(const TASKDIALOGCONFIG *cfg,
                             int *button, int *radio, BOOL *verified)
{
    /* darkTaskDialogIndirect takes the instruction/content colors from
     * the system "DarkMode_Explorer::TaskDialog" theme class; on current
     * Win11 the main instruction renders an unreadable accent blue and
     * the library exposes no override, so the dialogs stay light until a
     * tunable path exists (upstream change or a deliberate vendor
     * patch). */
    (void)win_chrome_is_dark();
    if (!cfg) return E_INVALIDARG;
    return TaskDialogIndirect(cfg, button, radio, verified);
}
