# Тёмная тема для GetOpenFileName / GetSaveFileName со своим шаблоном (stc32)

Контекст: Bred4, `bred4.rc`, шаблоны `IDD_OPEN_PREVIEW` и `IDD_SAVE_META`
(Explorer-style, `OFN_ENABLEHOOK | OFN_ENABLETEMPLATE`, placeholder `1119` = `stc32`).

Код ниже не запускался, проверять нужно на реальных билдах (Win10 22H2, Win11 23H2 и текущая 25H2).

## 1. Вердикт

Реально частично. Полностью тёмный и стабильный диалог без хрупких хуков получить нельзя.

- Тёмный заголовок через DWM: стабильно.
- Нижняя панель родителя (имя файла, тип, кнопки) и ваш шаблон: красится надёжно.
- Область `stc32` (shell view, DirectUI: список файлов, навигация, адресная строка, командная панель, поиск):
  зависит от билда. Типично что-то темнеет, что-то остаётся светлым. Это не owner-draw,
  `WM_CTLCOLOR*` и subclass тут не помогают.
- Всё держится на недокументированных ординалах `uxtheme.dll` и тематических именах
  (`DarkMode_Explorer`, `DarkMode_CFD`). Может ломаться между билдами.
- Microsoft переписывает старые диалоги на WinUI 3 и общий файловый диалог в планах (данные на май 2026).
  Если диалог заменят, структура окон поменяется. Код должен деградировать мягко
  (не найдено, значит оставить как есть) и иметь опцию отключения.

## 2. Что где красится

Структура окна: настоящий диалог это `GetParent(hdlg)` (класс `#32770`). `hdlg` в хуке это
ваш шаблон (дочернее окно). Тему на `CDN_INITDONE` (и повторно на `CDN_FOLDERCHANGE`),
на `WM_INITDIALOG` стандартные контролы ещё не созданы.

| Что | Чем красить |
|---|---|
| Заголовок | `DwmSetWindowAttribute(DWMWA_USE_IMMERSIVE_DARK_MODE = 20)` (на сборках до 2004 это 19) |
| Процесс | `SetPreferredAppMode` (uxtheme ord 135, только build >= 18362) |
| Родитель, shell-часть | `SetWindowTheme(h, L"DarkMode_Explorer")` обходом `EnumChildWindows` |
| Фон шаблона | `WM_CTLCOLORDLG`, вернуть кисть |
| `LTEXT` | `WM_CTLCOLORSTATIC` |
| `COMBOBOX` (`CBS_DROPDOWNLIST`) | `DarkMode_CFD` + тема `DarkMode_Explorer` на `hwndList` (через `GetComboBoxInfo`) |
| Чекбоксы | см. раздел 4 |
| `Bred4EditCtrl` | палитрой вашего редактора |

## 3. Код

```c
#include <windows.h>
#include <commdlg.h>
#include <dlgs.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <commctrl.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "comctl32.lib")

typedef int  (WINAPI *PFN_SetPreferredAppMode)(int);            // ord 135
typedef BOOL (WINAPI *PFN_AllowDarkModeForWindow)(HWND, BOOL);  // ord 133
enum { APPMODE_DEFAULT = 0, APPMODE_ALLOWDARK = 1,
       APPMODE_FORCEDARK = 2, APPMODE_FORCELIGHT = 3 };

static PFN_SetPreferredAppMode    pSetMode;
static PFN_AllowDarkModeForWindow pAllowWnd;
static HBRUSH g_bg;
static BOOL   g_dark;                // ваш resolved Theme: Auto/Light/Dark
#define DK_BG RGB(32,32,32)          // лучше брать из палитры редактора
#define DK_FG RGB(230,230,230)

static void DarkInit(void) {
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    pSetMode  = (PFN_SetPreferredAppMode)   GetProcAddress(ux, MAKEINTRESOURCEA(135));
    pAllowWnd = (PFN_AllowDarkModeForWindow)GetProcAddress(ux, MAKEINTRESOURCEA(133));
    if (!g_bg) g_bg = CreateSolidBrush(DK_BG);
}

static BOOL CALLBACK ThemeChild(HWND h, LPARAM lp) {
    WCHAR cls[64]; GetClassNameW(h, cls, 64);
    // свои контролы шаблона не трогаем, ими занимается StyleTemplateControls
    if (!lstrcmpiW(cls, L"Bred4EditCtrl") ||
        !lstrcmpiW(cls, L"Button") || !lstrcmpiW(cls, L"Static"))
        return TRUE;
    if (pAllowWnd) pAllowWnd(h, TRUE);
    if (!lstrcmpiW(cls, L"Edit") || !lstrcmpiW(cls, L"ComboBox") ||
        !lstrcmpiW(cls, L"ComboBoxEx32"))
        SetWindowTheme(h, L"DarkMode_CFD", NULL);
    else
        SetWindowTheme(h, L"DarkMode_Explorer", NULL);
    return TRUE;                     // EnumChildWindows рекурсивен
}

static LRESULT CALLBACK ParentSub(HWND h, UINT m, WPARAM w, LPARAM l,
                                  UINT_PTR id, DWORD_PTR ref) {
    switch (m) {
    case WM_ERASEBKGND: {
        RECT rc; GetClientRect(h, &rc);
        FillRect((HDC)w, &rc, g_bg);
        return 1;
    }
    case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: case WM_CTLCOLORDLG:
        SetTextColor((HDC)w, DK_FG);
        SetBkColor((HDC)w, DK_BG);
        return (LRESULT)g_bg;
    case WM_NCDESTROY:
        RemoveWindowSubclass(h, ParentSub, id);
        break;
    }
    return DefSubclassProc(h, m, w, l);
}

static void ApplyDark(HWND dlg) {            // dlg = GetParent(hdlg)
    BOOL on = TRUE;
    DwmSetWindowAttribute(dlg, 20, &on, sizeof on);
    SetWindowSubclass(dlg, ParentSub, 1, 0); // повторный вызов безопасен
    EnumChildWindows(dlg, ThemeChild, 0);
    InvalidateRect(dlg, NULL, TRUE);
}

static void StyleTemplateControls(HWND tpl) { // tpl = hdlg хука
    static const int combos[] = { IDC_ENC_COMBO, IDC_S_ENC_COMBO, IDC_S_EOL_COMBO };
    static const int checks[] = { IDC_AUTO_DETECT, IDC_S_BOM };

    for (int i = 0; i < (int)(sizeof combos / sizeof *combos); i++) {
        HWND c = GetDlgItem(tpl, combos[i]);  // NULL для ID из другого шаблона
        if (!c) continue;
        SetWindowTheme(c, L"DarkMode_CFD", NULL);
        COMBOBOXINFO ci = { sizeof ci };
        if (GetComboBoxInfo(c, &ci) && ci.hwndList)
            SetWindowTheme(ci.hwndList, L"DarkMode_Explorer", NULL);
    }
    for (int i = 0; i < (int)(sizeof checks / sizeof *checks); i++) {
        HWND c = GetDlgItem(tpl, checks[i]);
        if (c) SetWindowTheme(c, L"", L"");   // классика: текст берётся из CTLCOLORSTATIC
    }
    HWND pv = GetDlgItem(tpl, IDC_PREVIEW);
    if (pv) {
        LONG_PTR ex = GetWindowLongPtrW(pv, GWL_EXSTYLE);
        SetWindowLongPtrW(pv, GWL_EXSTYLE, ex & ~WS_EX_CLIENTEDGE);
        SetWindowPos(pv, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                     SWP_NOACTIVATE | SWP_FRAMECHANGED);
        // + редактор: тёмная палитра и своя 1px-рамка (WM_NCPAINT или отступ)
    }
}

static UINT_PTR CALLBACK OfnHook(HWND hdlg, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NOTIFY: {
        LPOFNOTIFYW n = (LPOFNOTIFYW)lp;
        if (g_dark && (n->hdr.code == CDN_INITDONE ||
                       n->hdr.code == CDN_FOLDERCHANGE)) {
            ApplyDark(GetParent(hdlg));    // сначала родитель
            StyleTemplateControls(hdlg);   // потом шаблон, иначе Enum перебьёт темы
        }
        break;
    }
    case WM_CTLCOLORDLG: case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX:
        if (!g_dark) break;
        SetTextColor((HDC)wp, DK_FG);
        SetBkColor((HDC)wp, DK_BG);
        return (UINT_PTR)g_bg;
    }
    return 0;
}

BOOL OpenDark(HWND owner, WCHAR *path, DWORD cch) {
    DarkInit();
    int prev = pSetMode ? pSetMode(g_dark ? APPMODE_FORCEDARK
                                          : APPMODE_DEFAULT) : 0;

    OPENFILENAMEW ofn = { sizeof ofn };
    ofn.hwndOwner = owner;
    ofn.lpstrFile = path; ofn.nMaxFile = cch;
    ofn.hInstance = GetModuleHandleW(NULL);
    ofn.lpTemplateName = MAKEINTRESOURCEW(IDD_OPEN_PREVIEW);
    ofn.lpfnHook = OfnHook;
    ofn.Flags = OFN_EXPLORER | OFN_ENABLEHOOK | OFN_ENABLETEMPLATE |
                OFN_ENABLESIZING | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    BOOL ok = GetOpenFileNameW(&ofn);

    if (pSetMode) pSetMode(prev);
    return ok;
}
```

## 4. Проблемные места

1. **Чекбоксы** (`IDC_AUTO_DETECT`, `IDC_S_BOM`). Themed-чекбокс рисует текст через тему и
   игнорирует цвет из `WM_CTLCOLORSTATIC`. Практичный вариант: снять тему
   (`SetWindowTheme(h, L"", L"")`), тогда текст красится через `WM_CTLCOLORSTATIC`,
   но глиф будет классический (белый квадрат). Если не устроит: `BS_OWNERDRAW`
   и ручное переключение состояния. Как поведёт себя `DarkMode_Explorer` на чекбоксах
   в разных билдах, не проверено, нужно смотреть на Win10 и Win11.
2. **`WS_EX_CLIENTEDGE` на `IDC_PREVIEW`.** Рамка рисуется светлыми системными цветами,
   в тёмной теме её надо снять и нарисовать свою.
3. **Режим процесса.** `SetPreferredAppMode` действует на весь процесс. Привязывайте к настройке Theme:
   - Auto: `AllowDark` (1), shell-часть следует за системной темой;
   - Dark: `ForceDark` (2);
   - Light: вернуть прежний режим (или `ForceLight` (3), если раньше его меняли).
   После диалога восстанавливайте предыдущий режим (в коде выше это `prev`).
4. **Версии.** Ординалы 133/135 на 1809 имеют другую семантику
   (`AllowDarkModeForApp(BOOL)`), проверять build >= 18362 через `RtlGetVersion`.
5. **Цвет фона.** Идеально совпасть с shell-областью (`stc32`) не получится.
   Берите цвета из палитры редактора, чтобы нижняя панель хотя бы была в стиле приложения.
6. **Мягкая деградация.** Обход по именам классов, без жёстких индексов, опция отключения
   тёмной темы диалога в Settings.

## 5. Запасные варианты

- **Полная тёмная картинка.** Убрать `OFN_EXPLORER` (вместе с hook и шаблоном): показывается
  старый диалог в стиле Win95 с обычными контролами (`SysListView32`, `ComboBox`),
  который затемняется почти на 100%. Цена: нет breadcrumb, Quick Access и навигационной
  панели, устаревший вид, возможная потеря поддержки.
- **Собственный диалог** выбора файла поверх `IShellItem`/`IShellFolder` или `FindFirstFile`.
  Больше работы, зато предсказуемо и не зависит от версии Windows.
- **Хуки на отрисовку uxtheme/GDI** (`DrawThemeBackground`, `GetSysColor`, инжект в shell-библиотеки):
  территория ExplorerPatcher. Для обычного приложения хрупко и не оправдано.

## 6. Что проверить после реализации

- Адресная строка, командная панель и поиск на Win10 и Win11: что осталось светлым.
- Combobox и его выпадающий список, чекбоксы, отображение `IDC_ENC_DETECTED`.
- Переключение папок (`CDN_FOLDERCHANGE`) и ресайз диалога (`OFN_ENABLESIZING`).
- Save-диалог (`IDD_SAVE_META`) с тем же хуком.
- Поведение при выключенной опции и при Theme = Light/Auto.
