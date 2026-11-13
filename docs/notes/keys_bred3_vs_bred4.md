# Клавиатура bred3 vs bred4 (по состоянию на 2026-10-15)

Источники: bred3 = экспорт последней рабочей ревизии `E:\cpp\bred3_r1`
(движок `Old/renderer.cpp`, таблицы акселераторов `IDR_MAIN_ACCEL` /
`IDR_ED_ACCEL` / `IDR_ED_K_ACCEL` в `Literal.rc`); bred4 =
`src/platform/win32/win_edit.c` (`k_hotkeys`, `exec_hotkey`, `WM_CHAR`).

## Совпадающее (не перечисляется далее)

Стрелки ↑↓←→, Home/End, PgUp/PgDn и их Shift-варианты (выделение);
Ctrl+Home/End (начало/конец документа); Ctrl+←/→ (слово, +Shift); Backspace,
Del; Ctrl+C/X/V, Ctrl+A, Ctrl+Y (удаление строки); Ctrl+Z и Alt+Backspace
(undo), Shift+Alt+Backspace и Ctrl+Shift+Z (redo); Insert (режим ввода);
Tab (символ); Enter. Shift у обоих = «выделение» (extend), а не отдельная
команда.

## Только в bred3

- Ctrl+Backspace / Ctrl+Del — удаление слова назад/вперёд (bs_word / del(word)).
- Ctrl+K-префикс (одноразовый): далее C/V/Y/H (+варианты с Ctrl) —
  copy block / move block / delete selection / unselect (блок = вертикальное
  выделение).
- Скролл без каретки: Ctrl+↑/↓ (на строку), Alt+←/→, Alt+PgUp/PgDn (по странице).
- Ctrl+PgUp/PgDn — каретка к верху/низу экрана (+Shift = выделение, VSEL).
- Ctrl+Tab — следующее окно; Ctrl+Divide — включить/выключить сплит.
- Ctrl+Num5 — дубль Select All.
- CUA-алиасы: Shift+Del (cut), Ctrl+Ins (copy), Shift+Ins (paste).
- VK_F16 → Backspace (легаси winuser; на обычной клавиатуре не генерируется).
- Вертикальное (колоночное) выделение: полная Shift+Alt-матрица — стрелки,
  Home/End, PgUp/PgDn, плюс Ctrl-варианты (ID_VSEL_*).
- Tab = ввод символа таба (Shift+Tab тоже — без отдельной операции).
- Прикладной слой IDR_MAIN_ACCEL: Ctrl+N/O/S/P, Ctrl+F/H, F3/Shift+F3,
  Ctrl+W (перенос), Ctrl+Alt+V (v-space), F5 (Colorer), Alt+Enter (настройки),
  Ctrl+Numpad± (шрифт), F9 (tools), F4 (min/max).

> Обновление 2026-11-14: Alt+Enter (настройки) теперь есть и в bred4.

## Только в bred4

- Esc — снять выделение.
- Shift+Tab — outdent.
- Ctrl+8 — скрытые символы (invisibles); Ctrl+9 — crosshair.
- Блок = Alt+стрелки перемещают угол блока (Shift подмешивается как extend);
  блочных Home/End/PgUp/PgDn нет.
- Прикладного слоя (меню/акселераторы) нет — M7 в планах
  (см. комментарий в win_edit.h).

## Взято в bred4 из bred3 (2026-10-15)

- Ctrl+Backspace / Ctrl+Del — удаление слова назад/вперёд.
- Ctrl+↑/↓, Alt+←/→ — скролл без каретки; Alt+PgUp/PgDn — страничный скролл
  без каретки.
- Ctrl+PgUp/PgDn — каретка к верху/низу экрана (+Shift = выделение).
- Shift+Del (cut), Ctrl+Ins (copy), Shift+Ins (paste) — CUA-алиасы.

Не перенесено: Ctrl+K-префикс, Ctrl+Tab, Ctrl+Divide, Ctrl+Num5, VK_F16,
прикладной слой IDR_MAIN_ACCEL (ждёт M7).