#define _CRT_SECURE_NO_WARNINGS
/*
 * tests/test_toolbar_win32.c — the toolbar survives DPI/theme updates
 * without being recreated: the image list is rebuilt in place, so the
 * control handle and its button set stay valid.
 */

#include <windows.h>
#include <commctrl.h>
#include "utest.h"
#include "platform/win32/win_main_internal.h"
#include "platform/win32/win_log.h"
#include <stdbool.h>

HWND g_toolbar, g_main;
HWND g_active_pane;
WinUiState g_ui;
UINT g_dpi;
HINSTANCE g_inst;
WinSession g_session;

bool win_session_save_enabled(const WinSession *s)
{
    (void)s;
    return false;
}

bool win_session_has_text(const WinSession *s)
{
    (void)s;
    return false;
}

bool win_edit_can_paste(HWND edit)
{
    (void)edit;
    return false;
}

bool win_edit_can_copy(HWND edit)
{
    (void)edit;
    return false;
}

bool win_chrome_is_dark(void)
{
    return false;
}

static LRESULT CALLBACK test_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return DefWindowProcW(wnd, msg, wp, lp);
}

UTEST(Toolbar, set_dpi_keeps_the_control)
{
    WNDCLASSW wc = { 0 };
    wc.lpfnWndProc = test_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"Bred4ToolbarTest";
    ASSERT_TRUE(RegisterClassW(&wc) != 0);

    HWND parent = CreateWindowExW(0, wc.lpszClassName, L"",
                                  WS_OVERLAPPEDWINDOW, 0, 0, 400, 300, NULL,
                                  NULL, wc.hInstance, NULL);
    ASSERT_TRUE(parent != NULL);
    g_main = parent;
    g_inst = wc.hInstance;
    g_dpi = 96;

    g_toolbar = win_toolbar_create(parent, g_inst, 96);
    ASSERT_TRUE(g_toolbar != NULL);
    ASSERT_TRUE(IsWindow(g_toolbar));

    const int buttons = (int)SendMessageW(g_toolbar, TB_BUTTONCOUNT, 0, 0);
    ASSERT_TRUE(buttons > 0);
    HWND before = g_toolbar;

    win_toolbar_set_dpi(96);
    ASSERT_TRUE(g_toolbar == before);
    ASSERT_TRUE(IsWindow(g_toolbar));
    ASSERT_EQ(buttons, (int)SendMessageW(g_toolbar, TB_BUTTONCOUNT, 0, 0));

    win_toolbar_set_dpi(120);
    ASSERT_TRUE(g_toolbar == before);
    ASSERT_TRUE(IsWindow(g_toolbar));
    ASSERT_EQ(buttons, (int)SendMessageW(g_toolbar, TB_BUTTONCOUNT, 0, 0));

    DestroyWindow(parent);
    win_toolbar_destroy();
}

UTEST_STATE();
int main(int argc, const char *const argv[])
{
    win_log_init();
    int rc = utest_main(argc, argv);
    win_log_shutdown();
    return rc;
}
