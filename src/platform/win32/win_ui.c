#include "win_ui.h"
#include "win_edit.h"
#include "win_split.h"

int win_ui_theme_kind(WinThemeMode mode, bool system_dark,
                      bool high_contrast)
{
    if (high_contrast) return WIN_THEME_SYSTEM;
    return win_prefs_theme_effective(mode, system_dark) ? WIN_THEME_DARK
                                                        : WIN_THEME_LIGHT;
}

void win_ui_init(WinUiState *ui, const WinSettings *prefs,
                 bool system_dark, bool high_contrast)
{
    if (!ui) return;
    ui->wrap = false;
    ui->invisibles = false;
#ifdef _DEBUG
    ui->invisibles = true;
#endif
    ui->line_numbers = prefs ? prefs->show_line_numbers : true;
    ui->brackets = prefs ? prefs->highlight_brackets : true;
    ui->theme = win_ui_theme_kind(
        prefs ? (WinThemeMode)prefs->theme : WIN_THEME_MODE_AUTO,
        system_dark, high_contrast);
    int font_pt = prefs ? prefs->font_pt : WIN_FONT_PT_DEFAULT;
    if (font_pt < WIN_FONT_PT_MIN || font_pt > WIN_FONT_PT_MAX)
        font_pt = WIN_FONT_PT_DEFAULT;
    ui->font_pt = font_pt;
    ui->split_permille = prefs
        ? win_split_permille_or_default(prefs->split_permille)
        : WIN_SPLIT_PERMILLE_DEFAULT;
}

void win_ui_apply_all(const WinUiState *ui, HWND panes[2], bool split_on)
{
    if (!ui || !panes) return;
    BrdTheme theme;
    win_theme_init(&theme, ui->theme);
    int font_pt = ui->font_pt;
    if (font_pt < WIN_FONT_PT_MIN || font_pt > WIN_FONT_PT_MAX)
        font_pt = WIN_FONT_PT_DEFAULT;
    for (int i = 0; i < 2; i++) {
        HWND pane = panes[i];
        if (!pane) continue;
        win_edit_set_line_numbers(pane, ui->line_numbers);
        win_edit_set_invisibles(pane, ui->invisibles);
        win_edit_set_highlight_brackets(pane, ui->brackets);
        win_edit_set_theme(pane, &theme);
        win_edit_set_font_pt(pane, font_pt);
        if (split_on || i == 0)
            win_edit_set_wrap(pane, ui->wrap);
    }
}
