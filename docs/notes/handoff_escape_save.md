# Handoff: M5 — escape при Save As и маркер ⊗

> **SUPERSEDED (2026-10-28).** Историческая заметка: маркер `⊗`, overwide-подмена,
> ctest 21/21 и env `BRED4_PNG_CASE` устарели. Актуальное состояние —
> `audit_2026-10-28.md`, `handoff_p3_width_policy.md`, `handoff_p3_tails.md`.

Дата: 2026-10-26. Контекст: визуальная приёмка M5, продолжение после фиксов тостов/превью.
Состояние: **реализовано 2026-10-26** (ctest 21/21, `/W4` чисто; журнал — `archive/memo-full-2026-10-26.md`); ниже — исходный подтверждённый диагноз, решения автора и план, оставленный как справка. Уточнение того же дня: ⊗ U+2297 в Consolas отсутствует (fallback Segoe UI Symbol шире клетки), маркер заменён на `×` U+00D7.

## Что уже сделано в проекте (не переделывать)

- Тосты: owned-popup (`WS_POPUP` + `WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW`), нативные `WM_MOUSEMOVE`/свайп/клик, экранные координаты, `WM_MOVE` → `toast_relayout()`, очередь 3 с вытеснением самого старого ожидающего. Сборка и ctest зелёные.
- Preview: `win_edit_set_preview` гасит crosshair/invisibles.
- Open-диалог: строка `Detected … (type expects …)` перекомпонована в `res/bred4.rc`.
- Reload As: восстановление по визуальной клетке (`win_edit_restore_view_at_cell`), статус-бар обновляется.
- `assets/f2e5.txt` — 5 байт `F2 E5 F1 F2 98`, автодетект windows-1251.
- `assets/f2e5_u8.txt` — артефакт старого бага (9 байт `D1 82 D0 B5 D1 81 D1 82 98`, невалидный UTF-8). Удалить или оставить как пример битого UTF-8 — решение автора, на код не влияет.
- Текущие проверки: build Debug `/W4` чисто, ctest 21/21, malloc-дампов нет.

## Диагноз (подтверждён кодом)

### 1. MessageBox при Save As: два дефекта
- `win_dlg_enc_name_w` (`src/platform/win32/win_dlg_open.c`) возвращает общий `static WCHAR w[24]`. В `swprintf` в `win_dlg_save.c` имя запрашивается трижды, все `%ls` смотрят в один буфер; MSVC вычисляет аргументы справа налево, поэтому в буфере остаётся `windows-1251` и печатается трижды. Задумано было «Converting to UTF-8 would lose them».
- Блок не блокирует: для `CDN_FILEOK` нужно вернуть **ненулевое** значение из хука и выставить ненулевой `DWLP_MSGRESULT`; код выставляет только второе и делает `return 0`. Диалог закрывается, запись выполняется.
- Итог: `f2e5_u8.txt` был записан как UTF-8 (`enc = BRD_ENC_UTF8`), хотя блок «сработал».

### 2. Сериализатор выпускает escape сырым байтом всегда
`src/core/brd_save.c`, `emit_line`:
```c
if (brd_wtf8_is_escape_cp(cp)) {
    if (dst) dst[n] = BRD_ESC_BYTE(cp);
    if (st) st->has_escapes = true;
    n += 1;
    ...
}
```
Поэтому 1251-документ с `0x98` при Save As в UTF-8 даёт `D1 82 D0 B5 D1 81 D1 82 98`: валидный UTF-8 «тест» + невалидный одиночный `0x98`.

### 3. Слияние escape с EOF в рендере
- Escape в сетке корректен: 1 клетка, 3 байта, 1 UTF-16 юнит (`brd_grid.c` подставляет `U+FFFD`).
- `U+FFFD` отсутствует в Consolas → DWrite берёт fallback-глиф с естественными чернилами ~1.5 клетки. Рендерер принудительно ставит advance в 1 клетку (`win_edit_renderer_d2d.c`, escape → `cells = 1`), но **не обрезает чернила**.
- Квадрат EOF (`0x25A1`, FONT_SYMBOL) рисуется в следующей клетке после последнего кластера, поверх вылезших чернил. Это не ошибка карты клеток.

## Решения автора (2026-10-26)

- Escape-маркер в редакторе — **⊗ U+2297, тусклый (dim)**. Символ входит в WGL4 и есть в Consolas: advance/ink ровно 1 клетка, fallback не нужен, с полым квадратом EOF не путается.
- При смене кодировки escape'ы заменяются на `?` **и показывается тост со счётчиком**; блокирующий MessageBox убрать.
- Сохранение в исходную кодировку остаётся побайтовым: «bin + правка ASCII + Ctrl+S» меняет только отредактированный фрагмент. Это требование и регресс-тест.
- Новое поведение привязано не к пункту меню, а к сравнению `target encoding` с `doc->file->encoding`; Ctrl+S по открытому файлу и Save As с той же кодировкой остаются сырыми.

## План работ

### A. Core: замена escape при смене кодировки

`src/core/brd_save.h`:
- Добавить в `BrdSaveStats` поле `int escape_count;` (сколько escape-байт заменено на `'?'`). `has_escapes` оставить флагом «escape'ы записаны сырыми» (same-encoding).
- Удалить объявление `brd_doc_has_escapes` (после снятия блока потребителей нет).

`src/core/brd_save.c`:
- В `brd_doc_serialize`:
  ```c
  BrdEncoding src = d->file ? d->file->encoding : BRD_ENC_UTF8;
  bool raw_escapes = (opts->encoding == src);
  ```
  `d->file == NULL` у нового документа → считаем источником UTF-8.
- Передать `raw_escapes` в `emit_line`.
- В escape-ветке `emit_line`:
  - `raw_escapes` → как сейчас: сырой `BRD_ESC_BYTE(cp)`, `has_escapes = true`, `n += 1`;
  - иначе → `st->escape_count++` и `'?'`: для UTF-8/1251/866/koi8 — 1 байт `0x3F`; для UTF-16 LE/BE — `put_cp_utf16(dst + n, '?', be)` и `n += 2`. Sizing-проход (`dst == NULL`) должен прибавлять те же 1/2 байта.
- Обновить инициализаторы `BrdSaveStats` на `{ 0, -1, false, 0 }` в 7 местах: `brd_save.c` (`zero`), `win_main.c`, `tests/test_brd_save.c` (5 мест). Позиционные инициализаторы с новым полем скомпилируются и так (хвост = 0), но явный ноль лучше.
- Удалить `brd_doc_has_escapes` из `brd_save.c` (и её тест `HasEscapesScan` в `tests/test_brd_save.c`).

### B. Platform: убрать блок Save As, добавить тост

`src/platform/win32/win_dlg_save.{h,c}`:
- Удалить `enc_change_blocked`, `g_doc`, MessageBox и `SetWindowLongPtrW(DWLP_MSGRESULT…)` из `CDN_FILEOK`. В `CDN_FILEOK` оставить только чтение живых значений:
  ```c
  g_saved_enc = combo_cur_enc(hdlg);
  g_saved_eol = combo_cur_eol(hdlg);
  g_bom_checked = ...BM_GETCHECK...;
  g_saved_bom = g_bom_checked;
  ```
- `win_dlg_save_context` упростить до `(BrdEncoding cur_enc, bool cur_bom)`; обновить вызов в `win_main.c` (`save_as_flow`).
- Убрать `#include "core/brd_save.h"`, если после удаления `brd_doc_has_escapes` он не нужен.

`src/platform/win32/win_main.c`:
- В `write_and_commit_meta` после успешной записи рядом с unrepr-тостом:
  ```c
  if (st.escape_count > 0) {
      WCHAR t[160], nm[24];
      win_dlg_enc_name_w(enc, nm, ARRAYSIZE(nm));
      swprintf(t, 160, L"%d undecodable byte(s) from the original encoding "
               L"were saved as '?' in %ls.", st.escape_count, nm);
      win_toast_show(t);
  }
  ```
- Порядок: `save_ext_warnings` → unrepr → escape. Очередь 3 после фикса вытеснения самых старых ожидающих их не теряет. Тост повторяется при каждом сохранении, пока в памяти остаются escape'ы (как и unrepr).
- Все вызовы `win_dlg_enc_name_w` перевести на caller-buffer (см. C).

### C. `win_dlg_enc_name_w`: убрать общий static-буфер

`src/platform/win32/win_dlg_open.h/.c`:
- Сигнатура: `void win_dlg_enc_name_w(BrdEncoding enc, WCHAR *out, size_t cap);`
- Реализация: `MultiByteToWideChar(CP_UTF8, 0, brd_enc_name(enc), -1, out, (int)cap);` с гарантированным NUL (при cap > 0).
- Обновить 6 точек: `win_dlg_open.c` (set_detected, два `CB_ADDSTRING`-места), `win_dlg_save.c` (одно `CB_ADDSTRING`), `win_main.c` (unrepr-тост, `update_status_doc`). Комбо копирует строку сразу, локальный буфер безопасен.
- Это устраняет класс ошибки «несколько имён в одном `swprintf`».

### D. Рендер: ⊗ U+2297, dim

`src/core/brd_grid.c`, `brd_grid_slice_to_utf16`:
```c
if (c.kind == BRD_CLUSTER_ESCAPE) {
    put_u16(out16, &u16, 0x2297u);   /* ⊗: undecodable byte */
}
...
out_cl[n].marker = 0;
if (c.kind == BRD_CLUSTER_ESCAPE)
    out_cl[n].marker = 4;           /* dim, always (not only invisibles) */
else if (show_invis) { ... marker 1/2/3 ... }
```
- `fill_draw_cl` уже трактует любой `marker != 0` как `dim`; правок в рендерере не нужно.
- Обновить комментарии в `brd_grid.h` (сейчас там обещан U+FFFD) и в `brd_grid.c` (блок про invisibles).
- U+FFFD остаётся для ZWNJ/ZWJ/FEFF и прочих невидимых подстановок — не трогить.

`tests/test_brd_grid.c`:
- `slice_to_utf16_substitutes`: ожидать `0x2297` для escape и `marker == 4`.
- Остальные ожидания `0xFFFD` (ZWNJ/ZWJ/FEFF) не менять.

### E. Тесты `tests/test_brd_save.c`

- `OldEncodingEscapeFlagged` → `CrossEncodingEscapeReplaced`:
  - raw `D2 E5 F1 F2 98` как CP1251 → serialize в CP866;
  - ожидать `92 A5 E1 E2 3F`; `escape_count == 1`, `unrepr_count == 0`, `has_escapes == false`.
- Новый `CrossEncodingEscapeToUtf8IsValid`:
  - тот же вход → UTF-8; ожидать `D1 82 D0 B5 D1 81 D1 82 3F` (9 байт, валидный UTF-8); `escape_count == 1`.
- Новый `CrossEncodingEscapeToUtf16`:
  - тот же вход → UTF-16 LE; ожидать `42 04 35 04 41 04 42 04 3F 00` (10 байт, чётная длина); `escape_count == 1`.
- Новый `SameEncodingSaveTouchesOnlyEditedBytes` (ключевое требование):
  - raw: ASCII + NUL + `0x98` + CRLF, например `"ab\x98\x00cd\r\nef\x98gh"` как CP1251;
  - `brd_doc_insert_bytes(doc, 0, 2, "Z", 1, &ei, &nr, &nc);`
  - serialize в CP1251; ожидать исходный буфер с вставленным `Z`, всё остальное побайтово;
  - `escape_count == 0`, `has_escapes == true`.
- Оставить без изменений: `SameEncodingEscapeRestoresByte`, `RoundTripAllEncodings`, `RoundTripBinaryWithNul`, `EditedLineOnlyLineChanges`.
- Удалить `HasEscapesScan` (helper удаляется).

### F. Документация

- `docs/notes/acceptance_m5.md`:
  - пункт Save As с escape'ами заменить: блока нет; `f2e5.txt` → Save As UTF-8 даёт 9 байт `…3F`, тост «1 undecodable byte…»; сохранить в 1251 → побайтово `F2 E5 F1 F2 98`; Save As 866 → `E2 A5 E1 E2 3F` (в файле строчное «тест»; `92 A5…` — это заглавное «Тест» из юнит-фикстуры).
  - добавить пункт «bin + правка ASCII + Ctrl+S → отличается только правка».
  - добавить пункт «0x98 в редакторе — тусклый ⊗ в одной клетке, квадрат EOF отдельно, не сливается».
- `memo.md` — запись `## 2026-10-26 — M5: escape при Save As и маркер ⊗` с диагнозом (static-буфер, неверный return хука, безусловный raw-escape, fallback U+FFFD) и принятыми решениями.
- `assets/f2e5_u8.txt` — по решению автора удалить или оставить как пример битого UTF-8.

## Проверка после реализации

- Сборка:
  ```
  cd E:/cpp/work/bred4
  MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
  ```
- Тесты:
  ```
  cd E:/cpp/work/bred4/build
  "C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/ctest.exe" --output-on-failure
  ```
  Ожидается 21/21; в `test_brd_save` +3 кейса и −1 (`HasEscapesScan`), `test_brd_grid` обновлён.
- Живая проверка (автор):
  - `f2e5.txt`: в строке `тест` + тусклый ⊗, EOF-квадрат отдельно.
  - Save As UTF-8 → файл валиден, последний байт `3F`, тост про 1 undecodable byte.
  - Save As 1251 → исходные 5 байт.
  - Save As UTF-16 LE → 10 байт, оканчиваются `3F 00`.
  - Открыть бинарник, поправить ASCII, Ctrl+S → изменился только фрагмент.

## Правила работы (напоминание)

- Общение с автором — по-русски; комментарии в коде — только по-английски и только по необходимости.
- SVN-репозиторий модифицирует только автор; ничего не коммитить.
- `bred4.exe` для ручной приёмки запускать **только по явному разрешению автора**; тестовые exe (ctest, monkey) — можно.
- `memo.md`: запись в конец файла; черновик писать во временный файл, затем один `cat <tmp> >> memo.md`; `## YYYY-MM-DD — тема`, плотные абзацы с жирными лид-инами.
- Сборка — только из корня рабочей области; `MSYS_NO_PATHCONV=1` не сочетать с `//c`.
- Перед каждой терминальной командой — короткая строка-эхо в чат; без длинных inline-скриптов.

## Что сознательно не трогаем

- Байтовое сохранение в исходную кодировку и EOL-политику.
- Контракт `brd_wtf8_encode` (остаётся same-encoding oracle'ом для тестов).
- U+FFFD для ZWNJ/ZWJ/FEFF и прочих невидимых подстановок.
- Повтор тоста при каждом сохранении, пока в памяти есть escape'ы — как у unrepr.
- Обрезку чернил глифов в рендерере (⊗ её не требует).
