# Bred4 — Design Document

Bred4 — текстовый редактор на чистом C для Windows, духовный наследник Bred3.
Главная фишка: **faithful save** — файл сохраняется побайтово идентично оригиналу
за исключением изменённых строк (включая оригинальные EOL).

**Предпочитаемый воркфлоу**: `src/core/` — портируемый C, компилируется и
тестируется прямо в песочнице (mingw/gcc + `posix_vmem.c`) перед каждым
ответом, юнит-тесты гоняются нативно, желательно под
`valgrind --leak-check=full --track-origins=yes`. `src/platform/win32/`
(WinAPI, D2D/DirectWrite, COM) в песочнице не собирается — эти изменения
пишутся по аналогии с существующим кодом и описываются текстом; для
проверки и Windows-специфичных багов нужен лог/скриншот/репро от
пользователя на реальной машине. Для перфоманс-проблем — профиль из
Visual Studio (CPU Usage / call tree с self-time) уже не раз находил
реальную причину точнее, чем анализ кода на глаз — см. пример в разделе
«Горизонтальная прокрутка» ниже. `Bred4`-таргет собирается с
`/PROFILE` (линкер-флаг MSVC, не компиляторный — `target_link_options`,
не `target_compile_options`) именно для этого.

---

## Структура проекта

```
bred4/
├── CMakeLists.txt
├── res/
│   ├── app.manifest      PerMonitorV2 DPI
│   └── app.rc
├── src/
│   ├── common/
│   │   └── commands.h    CMD_FILE_OPEN, CMD_EDIT_* и т.д.
│   ├── core/             платформонезависимый код
│   │   ├── alloc.c/h
│   │   ├── editor.c/h
│   │   ├── flo_pool.c/h
│   │   ├── edit_view.h   EditorView (scroll, caret, selection)
│   │   ├── brd_file.c/h  raw I/O, BOM, line index
│   │   ├── brd_doc.c/h   документ: gap buffer, undo/redo, lazy decode
│   │   ├── brd_gap.c/h   per-line gap buffer (в flo_pool)
│   │   └── brd_history.c/h  undo/redo стек с коалесценцией
│   └── platform/win32/
│       ├── win_main.c
│       ├── win_edit.c/h              кастомный HWND, WndProc
│       ├── win_open_dlg.c/h          GetOpenFileNameW
│       ├── win_edit_renderer.h       vtable (create/destroy/resize/set_dpi/paint/zoom)
│       ├── win_edit_renderer_d2d.c   GPU backend
│       ├── win_edit_renderer_gdi.c   заглушка (Remote Desktop / fallback)
│       ├── win_d2d_wrap.h            extern "C" bridge (опаковые BrdXxx* = void*)
│       ├── win_d2d_wrap.cpp          ЕДИНСТВЕННЫЙ файл с d2d1.h / dwrite_3.h
│       └── win_{menu,toolbar,statusbar,platform,vmem,unicode}.c/h
└── tests/
    ├── test_flo_pool.c
    ├── bench_flo_pool.c
    └── vendor/{utest.h, ubench.h}
```

---

## Правила портабельности (`src/core/`)

Файлы в `src/core/` должны компилироваться **без платформенных заголовков**.
Это не абстракция ради абстракции — это защита от случайного затягивания
платформенной зависимости в логику, которую потом придётся переписывать.

**Запрещено** в `src/core/`:
- `#include <windows.h>` и любые Windows-специфичные заголовки
- Win32 API: `CreateFileW`, `ReadFile`, `MultiByteToWideChar` и т.д.
- Windows-специфичные типы: `HANDLE`, `DWORD`, `BOOL` и т.д.

**Разрешено** везде (стандартная библиотека C):
- `<stdlib.h>`, `<string.h>`, `<stdint.h>`, `<stdbool.h>`, `<wchar.h>`, `<math.h>`
- `wchar_t` — стандартный C, не Windows-специфичный

**Граница ответственности:**

```
src/core/brd_file.c          brd_file_from_mem(raw_buf, size)
                                    ↑  принимает готовый буфер
src/platform/win32/win_file_io.c   CreateFileW + ReadFile
                                    ↓  читает файл, передаёт буфер вниз
```

UTF-8 → wchar_t декодирование реализовано в `brd_doc.c` вручную (portable),
без `MultiByteToWideChar`. Когда подключим simdutf — замена в одном месте.

---



**Чистый C17**, один исключительный файл `win_d2d_wrap.cpp` (C++17).

**Почему C++17 только для wrap?**
MSVC-шные `d2d1.h` / `dwrite_3.h` — C++ only: COM-интерфейсы объявлены через
чистые виртуальные методы C++, хелперы `D2D1::ColorF`, `D2D1::SizeU` — в
C++-namespace. `COBJMACROS` (который спасает классические Win32 COM-хедеры)
к D2D/DWrite не применяется.

MinGW-w64 генерирует WIDL-совместимые заголовки с `COBJMACROS`, поэтому прошлые
mingw-сборки работали — но MSVC-таргет требует C++-файла.

**BRD_IID(T)** — макрос над `__uuidof(T)`, вынесен в одно место в
`win_d2d_wrap.cpp`. Поддерживается MSVC, Clang-cl, и MinGW-w64 g++ (для
интерфейсов с `DECLSPEC_UUID` / `MIDL_INTERFACE`, что справедливо для всех
D2D/DWrite интерфейсов).

---

## Рендеринг

### Бэкенд: Direct2D + DirectWrite

- **GPU-ускорение, ClearType** — правильный ClearType,
  `DWRITE_RENDERING_MODE_CLEARTYPE_NATURAL`.
- Гамма/контраст/уровень ClearType читается из системных настроек пользователя
  (`CreateRenderingParams` → `GetGamma/GetEnhancedContrast/GetClearTypeLevel`),
  переопределяется только режим рендеринга (и пиксельная геометрия, TODO: BGR).

### DPI-стратегия (Per-Monitor V2)

`ID2D1HwndRenderTarget` создаётся с **identity 96 DPI** (dpiX = dpiY = 96).
Все DIP-значения (размер шрифта, метрики ячейки) масштабируются вручную:
`size_in_dips = base_pt * (monitor_dpi / 96.0f)`.

**Почему не `CreateHwndRenderTarget(dpiX=actual_dpi)`?**
D2D тогда применяет масштабирующую матрицу *после* layout — это размывает
субпиксельное позиционирование ClearType. Ручное масштабирование даёт
1 DIP = 1 физический пиксель на любом мониторе.

WM_DPICHANGED приходит только на top-level окно — форвардим вручную в оба
pane через приватный `EDIT_WM_DPICHANGED`.

### Шрифт и fallback

Consolas (primary) → Cascadia Code (secondary) → система (Segoe UI Emoji и др.)
через `IDWriteFontFallbackBuilder::AddMapping` + `AddMappings(system_fallback)`.

Требует `IDWriteFactory3` (Win10+). На более старых системах молча деградирует
на системный fallback.

**Цветные эмодзи** (нашёл пользователь: "символы не цветные"): по
умолчанию `ID2D1RenderTarget::DrawTextLayout` рисует цветные глифы
(COLR/CPAL или растровые, как у Segoe UI Emoji) только контуром в
текущей кисти — если явно не передать
`D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT`. Не баг шрифт-фолбэка (тот
уже работал верно, эмодзи рисовались, просто одним цветом) — недостающий
флаг в `brd_d2d_target_draw_text_layout`. Флаг определён в самом
`d2d1.h` (не нужен `d2d1_1.h` отдельно), так что версия SDK не
проблема.

### Zoom

**Ctrl + колёсико** — изменяем `base_font_pt`, пересобираем `IDWriteTextFormat`
и перемеряем `cell_w/cell_h`. Диапазон 6–72 pt, шаг 1 pt/detent.

**Не** `SetTransform` — это размоет ClearType (D2D масштабирует уже
отрендеренные пиксели, субпиксельное позиционирование ломается).

Sub-notch аккумулятор (`wheel_accum`) в `EditWindowState` — трекпады и
high-res колёса не теряют дробные события.

### 6-pass draw pipeline (порядок важен)

```
Pass 1  Clear(global_bg)                         — одна GPU-операция
Pass 2  FillRect(row_rect,   cross_row_brush)    — alpha, строка каретки
Pass 3  FillRect(col_rect,   cross_col_brush)    — alpha, столбец каретки
Pass 4  FillRect(sel_rects,  sel_brush)          — alpha, поверх cross
─────── всё выше = фоновые пассы ────────────────────────────────────────
Pass 5  DrawTextLayout(...)                       — opaque fg поверх фона
Pass 6  FillRect(caret_rect, caret_brush)         — поверх текста, последним
```

Selection поверх cross: визуально "важнее". Текст поверх всех оверлеев:
overlays модифицируют фон, не должны затемнять глифы.

### Shared vs per-instance ресурсы (split-view)

`ID2D1Factory`, `IDWriteFactory`, fallback-цепочка, rendering params — **одни на
приложение**, ref-counted по `s_instance_count`. Создаются на первом
`EditRenderer`, уничтожаются с последним.

Per-instance (не шарятся физически):
- `ID2D1HwndRenderTarget` — привязан к одному HWND
- Кисти — создаются из конкретного render target
- `IDWriteTextFormat` — несёт DPI-масштабированный размер; у двух панелей на
  разных мониторах будет разный размер

### GDI fallback

`win_edit_renderer_gdi.c` — заглушка, `create()` возвращает NULL. Нужен
для Remote Desktop / машин без D2D-устройства. Не реализован.

---

## EditorView

Передаётся в `paint()` как `const EditorView*`. Содержит:

- Scroll: `scroll_top`
- Caret: `caret_row`, `caret_col`, `caret_overwrite`
- Selection: `has_selection`, `sel_row0/col0`, `sel_row1/col1` (нормализовано)
- Cross: `show_cross`
- Content: `line_count` + одно из двух:
  - `lines[]` — hardcoded `wchar_t*` (smoke test, временно)
  - `get_line(ctx, row, &len)` callback → `BrdDoc` (реальные файлы)

Zoom независим по pane (живёт в `EditRenderer`), `EditorView` не знает о нём.

---

## Файловый ввод-вывод

### BrdFile — raw слой

```
BrdFile
├── raw_buf: uint8_t*     malloc, +2 null-байта (UTF-16 безопасность)
├── raw_size: size_t
├── encoding: BrdEncoding  UTF8 / LATIN1 / UTF16_LE / UTF16_BE
├── bom_len: uint8_t
├── is_binary: bool        true если нулевой байт в первых 8 КБ
└── raw_lines: BrdRawLine[]
    ├── off: uint32_t      байтовый offset в raw_buf (включая BOM)
    ├── len: uint32_t      длина строки БЕЗ EOL
    └── eol: BrdEol        NONE / LF / CR / CRLF (per-line!)
```

Лимит: **256 МБ** (`ERROR_FILE_TOO_LARGE`).

Один проход `O(n)` по raw_buf строит `raw_lines[]` (realloc × log n).
Смешанные EOL в одном файле поддерживаются корректно.

**Faithful save** (не реализован, инвариант заложен):
```
для каждой строки:
  if !dirty: write(raw_buf[off..off+len]) + write(eol_bytes(eol))
  else:      encode(wide_buf) → utf8 + write(eol_bytes(eol))
```

### BrdDoc — документный слой

```
BrdDoc
├── file: BrdFile*        borrowed (не владеет)
└── lines: BrdLine[]
    ├── raw_off/raw_len   invalid если dirty
    ├── eol: BrdEol
    ├── dirty: bool
    ├── wide: wchar_t*    NULL до первого brd_doc_get_line()
    └── wide_len: uint32_t
```

**Ленивый декод**: `wide` = NULL до первого обращения.
Декодируется через `MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS)`.
При ошибке (невалидный UTF-8) — фолбэк Latin-1 (байт = codepoint).

`BrdDoc` не владеет `BrdFile` — оба живут рядом в `AppWindow`.

### Открытие файла

Два пути:
1. Аргумент командной строки (Explorer double-click / drag-drop) — парсится
   в `wWinMain`, кавычки снимаются.
2. File → Open (`CMD_FILE_OPEN`) → `GetOpenFileNameW` → `open_file()`.

`open_file()` показывает `MessageBox` при binary/UTF-16/oom.
Заголовок окна: `filename.ext — Bred4`.
Statusbar: `UTF-8  LF  |  1234 lines`.

---

## Память

### flo_pool

Кастомный двойной указатель (handle-based) аллокатор. Фишка: при
`flo_squeeze()` все live-блоки сдвигаются, handles обновляются автоматически.

**Применяется для**: gap buffer'ов (поредактированных строк).
**Не применяется для**: `raw_buf`, `raw_lines[]`, `wide[]` — они не двигаются,
`malloc`/`free` проще.

### Gap buffer (не реализован)

Per-line буфер для редактирования, хранится в flo_pool:

```c
typedef struct {
    void    **handle;    // flo_pool handle → wchar_t*
    uint32_t  gap_start;
    uint32_t  gap_end;
    uint32_t  capacity;
} BrdGapBuf;
```

Вставка/удаление в текущей позиции — O(1).
Движение каретки — O(k), k = расстояние.
При переполнении gap — `flo_realloc`, handle обновляется.
Добавляется в `BrdLine.gap` при первом редактировании строки.

---

## Длинные строки — горизонтальный скролл (реализовано) vs. patologически длинная ОДНА строка (нет)

Два разных вопроса, раньше смешанные в одну (нереализованную) заметку.

### Горизонтальный скролл — реализовано

`EditorView.h_scroll_x: int` — пиксели, не колонка (`h_scroll_col`, как
предполагалось изначально здесь). Причина именно так, а не в колонках —
та же, что и у `goal_cell` (см. «Детали клавиатурной навигации» выше):
колонка ≠ равномерный шаг при широких кластерах. `col_to_x`/`pixel_to_col`
остаются "чистыми" (без знания о скролле) — сдвиг на `h_scroll_x`
применяется в вызывающем коде (рендер, хит-тест), как уже сегодня
устроено с `scroll_top`.

Скроллбар — `WS_HSCROLL`, всегда виден, `SIF_DISABLENOSCROLL` (тот же
паттерн, что уже был у вертикального). Каретка, ушедшая с экрана по
горизонтали при навигации с клавиатуры, — `ensure_caret_visible`
подтягивает `h_scroll_x`, симметрично вертикальной логике.

Полная схема, включая **фоновый, не блокирующий ввод расчёт самой длинной
строки** (`max_line_width`, chunked scan с бюджетом по
`QueryPerformanceCounter`) — раздел «Горизонтальная прокрутка» ниже.

### Патологически длинная ОДНА строка (10 МБ minified-блоб) — всё ещё нет

`IDWriteTextLayout` на всю строку — реальная проблема, если строка
гигантская. **Это не регрессия от горизонтального скролла** — PASS 5
и до него всегда создавал layout на ПОЛНУЮ строку каждый кадр, для
любой видимой строки, независимо от скролла; h-scroll только сдвигает
`origin.x`/увеличивает `maxWidth` у ТОГО ЖЕ full-line layout, не меняет
это поведение ни в какую сторону.

Настоящее решение по-прежнему то, что предполагалось изначально: резать
строку на видимый (плюс небольшой запас по краям) диапазон КОЛОНОК
ПЕРЕД созданием layout, а не после — `pixel_to_col(h_scroll_x)` /
`pixel_to_col(h_scroll_x + vp_w)` уже дают нужные границы среза, вся
инфраструктура для этого теперь есть (чего не было, когда писалась
исходная заметка) — просто ещё не применена к PASS 5. Не сделано в этом
заходе: рискованная точка (нужно аккуратно поймать границу среза на
кластере, не разрезать суррогатную пару/RI-флаг пополам) ради сценария,
который на практике почти не встречается (даже сильно минифицированные
файлы обычно не дотягивают до мегабайта в одной строке) — делать, когда
реально понадобится, не заранее.

Порог для "long line mode" (когда включать срез) — по-прежнему открытый
вопрос, ориентир ~8 000 символов.

---

## simdutf

Отложено. Планируется для:
- `brd_file_open`: валидация UTF-8 (AVX2, ~64 байта/итерацию)
- `brd_doc_get_line`: decode UTF-8 → UTF-16 вместо `MultiByteToWideChar`

Интеграция через CMake `FetchContent`, фолбэк через `#ifdef BRD_HAVE_SIMDUTF`.

---

## Что реализовано

| Компонент | Статус |
|---|---|
| Окно, меню, тулбар, статусбар | ✅ |
| GPU рендер (D2D + DWrite) | ✅ |
| ClearType Natural, font fallback | ✅ |
| Per-Monitor V2 DPI | ✅ |
| Split-view (2 pane) | ✅ |
| Cross (подсветка строки/колонки каретки), каретка (insert bar) | ✅ |
| Zoom (Ctrl+колёсико) | ✅ |
| Чтение файла (UTF-8, Latin-1) | ✅ |
| Аргумент cmdline / File→Open | ✅ |
| Lazy decode UTF-8 → wchar_t | ✅ |
| flo_pool | ✅ (тесты) |
| Тесты gap buffer / undo-history / doc editing | ✅ (78 теста, реально выполняются) |
| Вертикальный скролл | ✅ |
| Клавиатурный ввод | ✅ (навигация + ввод/удаление) |
| Gap buffer (редактирование) | ✅ |
| Undo/redo (коалесценция) | ✅ |
| Insert/Overwrite (VK_INSERT) | ✅ (overwrite block-каретка — TODO) |
| Split-view cursor sync | ✅ (однострочные + Enter/Merge, оба направления undo) |
| Мигание каретки | ✅ |
| Сохранение файла | ❌ |
| Enter (разбить строку) | ✅ |
| Backspace/Delete merge строк | ✅ |
| Grapheme clusters (CJK/emoji/суррогаты) — курсор, клик, Backspace/Delete | ✅ |
| Selection (Shift+стрелки, drag, замена/удаление, Ctrl+A) | ✅ (undo/redo атомарны — group-семантика в BrdHistory) |
| Горизонтальный скролл (длинные строки) | ✅ (всегда виден, disabled когда не нужен; фоновый расчёт самой длинной строки) |
| Copy/Paste (clipboard) | ❌ |
| GDI fallback | ❌ (заглушка) |
| UTF-16 файлы | ❌ |
| simdutf | ❌ (отложено) |
| Drag to resize split | ❌ |

---

## Следующие шаги (приоритет)

1. **Copy/Paste** — `win_clip.c`, `brd_doc_get_text_range` уже готов;
   EOL по правилам (copy → CRLF, paste → `doc->paste_eol`, mixed → не трогать).
   Многострочный paste для cross-pane sync и атомарного undo может сразу
   переиспользовать `brd_doc_begin_group_range(..., is_insert=true)` —
   механизм уже есть и рассчитан именно на этот случай, см.
   «Горизонтальная прокрутка» → «Итоговая архитектура» ниже.
2. **Сохранение** — `brd_file_save()`, faithful write по `BrdRawLine`/`BrdLine.dirty`.

## Детали редактирования (gap buffer, undo/redo, ввод)

**Память**: единый app-level `FloPool` (1 GB) в `AppWindow.pool`, создаётся
в `wWinMain` до первого окна. И gap buffers (`BrdGapBuf`), и текст
undo-операций (`BrdUndoOp.text_handle`) — в этом пуле. `BrdLine[]` тоже в
пуле (`BrdDoc.lines_handle`, макрос `BRDLINES(doc)`), растёт через
`flo_realloc`. `BrdUndoOp[]` (сам стек) — обычный `malloc` (маленькие
записи, не двигается, компакция не нужна). `flo_squeeze(pool)` вызывается
в `new_file()`/`open_file()` — естественная точка, предыдущий документ уже
закрыт.

**BrdGapBuf** (`src/core/brd_gap.h/.c`): классический gap buffer поверх
`flo_pool`. Layout `[LEFT][....GAP....][RIGHT]`. Вставка/удаление в
позиции gap — O(1); `gap_move_to` — O(k) для сдвига. `brd_gap_create`
кладёт текст **слева**, gap — в конце (первый ввод в конец строки — без
memmove). При переполнении — `gap_grow` → `flo_realloc` (handle
обновляется автоматически, буфер перечитывается **после** realloc).

**Активация строки** (`activate_line` в `brd_doc.c`): чистая строка
(`dirty=false`) декодируется в `wide[]` (если ещё не была), затем
оборачивается в `BrdGapBuf`. С этого момента строка живёт в gap buffer,
`raw_off/raw_len` больше не используются для неё.

**Рендер dirty-строк**: `brd_doc_get_line` для `dirty` линии вызывает
`rebuild_wide()` только если `wide_stale=true` (флаг ставится на каждой
правке gap). Рендерер как и раньше вызывает `get_line` — ничего не знает
про gap buffer.

**BrdHistory** (`src/core/brd_history.h/.c`): линейный стек, **unlimited**
(не ring buffer — современные машины легко держат 100K операций).
Коалесценция по двум критериям:
- **Тип+позиция**: `INSERT` сразу после `INSERT` в той же строке на
  соседней колонке → расширяем текст существующей записи (растёт
  ВПЕРЁД — новый текст дописывается в конец, начальная колонка записи
  не меняется). То же для `DELETE_FWD` (Delete не двигает каретку,
  повторные нажатия попадают в ту же позицию). `DELETE_BACK`
  (Backspace) коалесцируется **тоже**, но растёт НАЗАД — Backspace
  двигает каретку влево на каждое нажатие, поэтому условие другое:
  новый пуш сливается, если его КОНЕЦ (`col + text_len`) совпадает с
  ТЕКУЩИМ началом уже записанной записи (`prev->col`) — вновь удалённый
  кусок непосредственно ПЕРЕД уже записанным. Слияние — не `memcpy` в
  конец, а `memmove` вправо + `memcpy` в начало (текст должен
  восстановиться в исходном порядке при undo, не задом наперёд) плюс
  `prev->col` сдвигается влево вместе с этим. Раньше (первая версия)
  Backspace вообще не коалесцировался — пользователь заметил асимметрию
  с Delete и поймал баг; тест `DeleteBackCoalescesThroughThreePresses`
  специально проверяет именно порядок символов после слияния (наивный
  append дал бы задом-наперёд текст и испортил бы содержимое при undo).
- **Время**: `UNDO_SEAL_TIMER_ID` в `win_edit.c`, 1.5 с бездействия →
  `brd_doc_undo_seal()`. Также запечатывается на: движении каретки
  (стрелки/клик), переключении Insert/Overwrite.

**Overwrite** (`VK_INSERT`): `brd_doc_overwrite_char` на символе не в
конце строки записывается как DELETE+INSERT, обёрнутые в одну group
(`brd_history_begin_group`/`end_group`) — откатываются одним Ctrl+Z (см.
раздел Selection про историю этого конкретного бага — `seal` сам по
себе НЕ группирует, только блокирует коалесценцию, разные вещи). Insert-
каретка — тонкая черта; **overwrite-блок (полупрозрачный
прямоугольник) — TODO**, сейчас визуально не отличается от insert.

**Surrogate pairs** в `WM_CHAR`: Windows шлёт high/low surrogate двумя
последовательными сообщениями. `EditWindowState.pending_high_surrogate`
копит high, оба символа вставляются как два `do_insert_char` подряд —
history их всё равно коалесцирует в одну undo-группу (соседние колонки).

**Split-view cursor sync**: `BrdEditInfo {row, col, delta_rows, delta_cols,
split_col, is_range}` возвращается из каждой edit/undo/redo функции, ИЛИ
собирается вручную в `win_edit.c` (`is_range=true` — см. ниже). Форвардится
родителю через `SendMessageW(parent, WM_APP_DOC_CHANGED, source_hwnd, &ei)`
— **синхронно** (lParam — указатель на стек, `PostMessage` был бы use-
after-free). `win_main.c` применяет к **другим** панелям через
`edit_adjust_cursor`: если чужая каретка на той же строке правее места
правки — сдвигает col на `delta_cols`, клампит к границе правки.
`delta_rows == 0` (однострочные правки), `delta_rows == ±1`
(Enter/undo-Enter, merge/undo-merge — см. "Enter / line split" ниже) и
`is_range` (произвольный `|delta_rows|`, см. ниже) — все три случая
обрабатываются.

### Профиль показал: не redraw, а сам пересчёт позиции — квадратичная стоимость

**Первая версия фикса** (сейчас уже переделана, оставляю здесь как урок)
завела `WM_APP_DOC_CHANGED_QUIET` — тот же протокол, но `edit_adjust_cursor`
без `update_scrollbar`/`InvalidateRect`, только состояние. Гипотеза была:
`SetScrollInfo(...,TRUE)` в цикле по сотне+ merge-итераций
(`delete_selection` шлёт `notify_doc_changed` на КАЖДЫЙ внутренний merge)
— классическая win32-ловушка синхронного redraw. Это ЧАСТЬ правды, но не
вся: пользователь снял профиль (VS profiler), и узкое место оказалось
глубже — `notify_doc_changed(_quiet) → SendMessageW → edit_adjust_cursor →
goal_cell_of → d2d_col_to_x → ensure_row_cache → brd_dw_text_layout_hit_test_range`
съедало **92% CPU**, и это работало ДАЖЕ в "тихом" пути — `refresh` в
`edit_adjust_cursor` гейтил только `update_scrollbar`/`InvalidateRect`, а
не сам вызов `goal_cell_of`, который на структурных правках вызывался
безусловно. `row0` в `delete_selection` — аккумулятор, накапливающий на
себя ВСЕ смерженные строки; если чужая каретка (соседней панели)
оказывается на этой строке (что происходит уже после первого мерджа и
дальше не меняется), КАЖДЫЙ следующий вызов `goal_cell_of` заново гоняет
`ensure_row_cache`/DirectWrite hit-test по этой (растущей!) строке —
реальная O(n) стоимость на итерацию, O(n²) суммарно. Убрать только
`update_scrollbar` из цикла — не решение; решение — не звать
`edit_adjust_cursor` N раз вообще.

### Итоговая архитектура: одно комбинированное уведомление на всё действие

`WM_APP_DOC_CHANGED_QUIET` убран полностью — вместо "N тихих + 1 громкое"
теперь ровно ОДНО `WM_APP_DOC_CHANGED` на всё пользовательское действие,
что бы ни делалось внутри (сколько бы ни было промежуточных merge/split).

**`BrdEditInfo.is_range`** (новое поле, по умолчанию `false` — ни один
существующий вызов `brd_doc_*` его не трогает) — оставшиеся четыре поля
переинтерпретируются как границы диапазона, а не как одно-шаговая
правка: `row,col` = начало диапазона `(r0,c0)`; `delta_rows` = знаковое
число строк (может быть `|delta_rows| > 1`, в отличие от одношаговых
вызовов); `split_col` = `c1`, колонка на "дальнем" конце диапазона
(`row - delta_rows` при удалении, `row + delta_rows` при вставке).
`edit_adjust_cursor` разбирает три случая для чужой каретки `(sr,sc)`:
до диапазона — не трогать; внутри диапазона (только для delete) —
схлопнуть на `(row,col)`; после диапазона — сдвинуть на границу
(`sc = col + (sc - split_col)` при удалении, зеркально при вставке).
Insert и delete — зеркальные формулы, проверены вручную друг против
друга (сдвиг вперёд на delete должен быть ровно обратим сдвигом на
insert с теми же границами).

**`delete_selection`**: вместо `notify_doc_changed` на каждый merge —
`brd_doc_begin_group_range(doc, r0,c0,r1,c1, is_insert=false)` вместо
простого `begin_group`, весь цикл БЕЗ единого уведомления внутри, и
ровно один `notify_range_changed(...)` в самом конце, собранный из
исходных `r0,c0,r1,c1` (тех же переменных, что были ДО первого мерджа —
`delete_selection` их и так уже знает, вычислять заново не нужно).

**Undo/Redo этой же группы** — сложнее: к моменту Ctrl+Z исходные
`r0,c0,r1,c1` давно вышли из области видимости (`delete_selection` уже
вернулась). Решение — группа сама "помнит" свой диапазон:
`BrdHistory`/`BrdUndoOp` получили `has_range`/`range_row0..range_col1`/
`range_is_insert`, проставляемые `brd_history_begin_group_range()` на
ПЕРВУЮ (`group_start`) запись группы (см. "Explicit groups" в
`brd_history.h`). `brd_doc_undo`/`redo` репортят это через новый
параметр `BrdGroupRange *out_range` — на КАЖДОМ вызове, не только на
последнем: при undo (обход назад, LIFO) `group_start`-запись оказывается
последней по счёту вызовов; при redo (обход вперёд) — первой. Вызывающий
код в `win_edit.c` просто копит `out_range` по ходу всего цикла
(`if (range.has_range) { saw_range = true; seen = range; }`), и после
цикла шлёт одно `notify_range_changed`, если диапазон был замечен —
неважно, на каком именно шаге. Направление: `is_insert` в `BrdGroupRange`
— это ВСЕГДА исходное прямое действие группы (для `delete_selection` —
`false`, удаление), не зависит от того, undo это или redo. Undo —
обратное направление (`!seen.is_insert`), redo — то же самое
(`seen.is_insert`). Так специально, а не "undo = вставка, redo =
удаление" жёстко — когда появится многострочный paste (`is_insert=true`
группа), тот же код будет работать правильно без переделки: undo paste'а
= удаление, redo paste'а = вставка, ровно по формуле.

Группы без диапазона (`begin_group()` без `_range` — сегодня только
у Overwrite, 2 шага DELETE+INSERT в одной позиции) не затронуты: там
`out_range.has_range` всегда `false`, и код просто шлёт `ei` последнего
шага как раньше — двух дешёвых уведомлений на 2-шаговую группу вполне
достаточно, не стоит городить диапазон ради фиксированных 2 шагов.

### Баг: каретка после undo — в случайном месте (нашёл пользователь сразу после фикса выше)

**Симптом**: выделить строки 1-2 в `foo.txt` (Shift+Down дважды от
начала файла), Del, затем Ctrl+Z — каретка оказывается в конце первой
строки (`col=5` на "12345"), а не там, где реально стояла до удаления.

**Причина**: до этого фикса `win_edit.c` брал `nr,nc` из **последнего
обработанного шага цикла** — то есть из того, что вернул конкретный
`brd_doc_undo()`-вызов для ОДНОЙ внутренней операции. При undo обход
идёт LIFO (назад), так что последним обрабатывается `group_start` —
самый ПЕРВЫЙ по хронологии внутренний шаг `delete_selection`
(один из `BRD_OP_MERGE`). Его собственная позиция (`col` = граница
конкретного мерджа, например 5 — старая длина первой строки) —
случайная деталь РЕАЛИЗАЦИИ композиции, полностью бессмысленная для
пользователя: она никак не связана с тем, где реально начиналось
выделение.

**Фикс**: раз диапазон уже известен (`seen.row0, seen.col0` — то же
самое `(r0,c0)`, что и в `notify_range_changed`), каретка после
undo/redo диапазонной группы ставится именно туда, а `nr,nc` от
последнего внутреннего шага для ЭТОЙ цели игнорируются (они всё ещё
нужны и корректны — но только для передачи в `edit_adjust_cursor`/
`goal_cell_of`, не для финальной позиции каретки в ЭТОЙ панели). Одна и
та же точка `(r0,c0)` — что для undo (после удаления и восстановления
текста), что для redo (после повторного удаления, там это и так
естественная точка схлопывания) — то же самое место, куда
`delete_selection` сам ставит каретку на прямом пути. Специально не
стал делать это асимметричным (например, "restore на конец
восстановленного текста") без явного запроса — простое и предсказуемое
поведение важнее точного повторения места, где стоял курсор ДО
выделения (которое проект и не помнит — restore selection state тут
не делается вообще, см. Selection выше).

Заодно нашлась вторая, более мелкая избыточность (уже неактуальна для
самого горячего пути, раз он теперь ноль уведомлений в цикле, но
пригодится для любого будущего многошагового цикла): `update_line_count`
→ `invalidate_max_line_width` перезапускал фоновый скан самой длинной
строки с нуля при каждом вызове — теперь пропускает перезапуск, если
скан уже идёт (частичный скан безопасен только «в щедрую сторону», см.
раздел «Горизонтальная прокрутка» — перезапускать нечего чинить).

**Проверено и НЕ тронуто**: `BRD_GAP_GROW` (`brd_gap.c`) растёт
фиксированным шагом (256 wchar_t), не геометрически — при мердже
многих строк в одну (`row0` копит на себя весь выделенный текст)
это в теории O(n²) реаллокаций. Прикинул для конкретного случая
жалобы (~10 КБ, сотни строк): около 20 реаллокаций, суммарно
десятки-сотни КБ скопированных данных — микросекунды на фоне того, что
реально нашёл профайлер. Не трогал: геометрический рост — более
рискованное изменение (общий примитив, используется вообще везде),
а данных, что он реально нужен на практике встречавшихся размеров
файлов, пока нет.

## Enter / line split

**Модель**: Enter = split. Строка `row` делится в колонке `col` на две:
`row` сохраняет `[0,col)` и получает **новый** терминатор
(`doc->paste_eol` — тот же, что используется при paste); новая строка на
`row+1` получает `[col,end)` и **оригинальный** терминатор, который раньше
завершал `row`. Так и должно быть: разрыв строки создаёт новую границу
там, где её не было, а старая граница просто переезжает вместе с хвостом
текста, который эту границу продолжает завершать.

**`split_line_at` / `merge_lines_at`** (`brd_doc.c`, static) — пара
взаимно-обратных примитивов:
- `split_line_at(doc, row, col, new_head_eol)` — активирует строку,
  `brd_gap_extract` хвоста, `brd_gap_delete` в исходной, `flo_realloc`
  массива `BRDLINES(doc)` на +1 слот, `memmove` сдвигает всё после `row`
  на одну позицию вниз, новая `BrdLine` вставляется на `row+1` с
  собственным gap buffer (сразу `dirty=true` — у split-строки никогда
  не бывает `raw_off/raw_len`, это невозможно корректно вычислить без
  повторного кодирования UTF-8, поэтому она всегда "грязная" с рождения).
- `merge_lines_at(doc, row)` — обратная операция: дочитывает `row+1`
  через `brd_doc_get_line` (прозрачно работает и для чистых, и для
  грязных строк), дописывает в конец gap buffer `row`, забирает EOL
  строки `row+1`, освобождает её ресурсы, `memmove` сдвигает хвост
  массива вверх, `flo_realloc` на -1 слот. Написана достаточно общо,
  чтобы её же переиспользовать для будущего Backspace/Delete merge
  (TODO #1 в приоритетах) — не завязана на то, что `row+1` обязательно
  результат сплита.

**Undo/redo без текстового payload**: `BRD_OP_ENTER` — новый тип операции
в `BrdHistory`, `text_len=0`. Ключевое наблюдение: чтобы отменить split,
не нужно хранить содержимое хвоста — линейный (LIFO) undo-стек
гарантирует, что к моменту отмены конкретно этой Enter-операции все более
поздние правки на `row+1` уже отменены (они позже в стеке → отменяются
первыми), значит `row+1` гарантированно в том состоянии, в которое его
поставил split. Поэтому `undo` для `BRD_OP_ENTER` — это просто
`merge_lines_at(doc, op.row)`, `redo` — просто повторный
`split_line_at(doc, op.row, op.col, doc->paste_eol)`. Ни один из них не
трогает `op.text_handle` (он и не создаётся — `brd_history_push` вызывается
с `text=NULL, text_len=0`).

Побочный эффект `text_len=0`: коалесценция в `brd_history_push`
активируется только при `text_len > 0`, так что Enter **автоматически**
никогда не сливается с соседними правками — явный `brd_history_seal()`
после вызова добавлен просто для документирования границы, а не по
необходимости.

**Кросс-панельная синхронизация** (`edit_adjust_cursor` в `win_edit.c`)
теперь различает `delta_rows == 0` (старый путь, сдвиг колонки) и
`delta_rows != 0` (новый):
```
delta_rows > 0 (split at ei.row/split_col):
  caret_row >  ei.row              → caret_row += delta_rows
  caret_row == ei.row, col >= split_col
                                    → caret_row = ei.row + delta_rows
                                       caret_col -= split_col
  caret_row == ei.row, col < split_col → не трогаем (текст остался на месте)

delta_rows < 0 (merge, removed_row = ei.row + 1):
  caret_row >  removed_row         → caret_row += delta_rows  (т.е. -1)
  caret_row == removed_row         → caret_row = ei.row
                                       caret_col += split_col
```
Оба направления зеркальны и переиспользуют одну функцию. `line_count`
пересинхронизируется из `st->doc->line_count` (документ общий на обе
панели), `update_scrollbar` вызывается следом — диапазон скролла зависит
от числа строк.

Формулы выше считают `delta_rows` строго `±1` — так и есть для Enter и
его отмены (`is_range` не установлен). Обобщение на произвольный
`|delta_rows|` — для многострочного paste/Selection-правок — уже
реализовано отдельно, параллельно этим формулам, а не путём их
модификации: `BrdEditInfo.is_range` (см. «Горизонтальная прокрутка» →
«Итоговая архитектура» ниже) переключает `edit_adjust_cursor` на другую
ветку с той же идеей (до/внутри/после диапазона), но своими формулами —
формулы Enter/merge выше остались нетронутыми и по-прежнему обрабатывают
ровно тот же случай, что и всегда.

## Backspace/Delete merge строк

**Модель**: точное зеркало Enter. `BRD_OP_MERGE` — новый тип операции,
`text_len=0` как у `BRD_OP_ENTER` (та же гарантия — никогда не
коалесцируется, коалесценция в `brd_history_push` включается только при
`text_len > 0`).

```
BRD_OP_ENTER: forward = split,  undo = merge,  redo = split
BRD_OP_MERGE: forward = merge,  undo = split,  redo = merge
```

`merge_lines_at` (написана заранее, во время работы над Enter — см.
предыдущий раздел) переиспользуется без изменений: и как реализация
самого Backspace/Delete-merge, и как undo для `BRD_OP_ENTER`. `split_line_at`
переиспользуется как undo для `BRD_OP_MERGE`.

**Backspace на col=0, row>0**: сливает **текущую** строку с **предыдущей**.
Выживает `row-1`; join-колонка (точка стыка = будущая позиция каретки) —
длина `row-1` до слияния. `merge_lines_at(doc, row-1)`.

**Delete в конце строки, не последняя**: сливает **следующую** строку с
**текущей**. Выживает `row`; join-колонка = текущая позиция каретки
(Delete никогда не двигает каретку — в т.ч. и при слиянии). `merge_lines_at(doc, row)`.

**Почему нужен `merge_head_eol`, а не сразу undo-Enter'овский трюк
"перечитать состояние"**: для undo-Enter (`merge_lines_at`) EOL
восстанавливается автоматически — `merge_lines_at` копирует
`next->eol` в `cur->eol`, а `next->eol` был выставлен `split_line_at`
как раз в значение "того, что было у `row` до сплита". Красивый побочный
эффект, ничего дополнительно хранить не пришлось.

Для undo-MERGE ситуация обратная: чтобы **восстановить** состояние до
слияния, `split_line_at` должен присвоить голове **её собственный**
дозисный EOL — а слияние это значение уже перезаписало (`cur->eol =
next->eol`). Взять неоткуда, кроме как запомнить заранее. Поэтому:

- `BrdUndoOp.merge_head_eol` — новое поле в `brd_history.h`, используется
  только `BRD_OP_MERGE` (для всех остальных типов — `BRD_EOL_NONE`,
  игнорируется).
- `brd_history_push_merge(pool, hist, row, col, restore_head_eol, ...)` —
  тонкая обёртка над `brd_history_push` (даёт `text=NULL, text_len=0`,
  гарантированно новую запись без коалесценции), которая следом
  проставляет `merge_head_eol` в только что созданную запись — это
  безопасно ровно потому, что `text_len=0` гарантирует «свежую» запись
  на вершине стека, не слитую с чем-то предыдущим.

**Undo/redo диспетчеризация** в `brd_doc_undo`/`brd_doc_redo` — `BRD_OP_MERGE`
проверяется тем же способом, что `BRD_OP_ENTER` (спецветка до общего
`activate_line`+gap путей): undo → `split_line_at(doc, op.row, op.col,
op.merge_head_eol)`, redo → `merge_lines_at(doc, op.row)`.

**Platform-слой** (`win_edit.c`): `VK_BACK`/`VK_DELETE` теперь
синхронизируют `st->view.line_count = st->doc->line_count` и вызывают
`update_scrollbar` после правки (раньше это не требовалось — одна строка
никогда не меняла общее число строк). Кросс-панельная синхронизация
через `edit_adjust_cursor` не потребовала новых веток — `BrdEditInfo`,
которую строят `brd_doc_backspace`/`brd_doc_delete_fwd`/`brd_doc_undo`/
`brd_doc_redo` для merge-случаев, имеет ту же форму (`delta_rows = ±1`,
`split_col`), что уже была реализована для Enter.

## Детали мигающей каретки

`caret_visible` живёт в `EditorView`; `win_edit.c` управляет им.
`GetCaretBlinkTime() == 0` / `UINT_MAX` → таймер не создаётся (доступность).
`edit_set_view` сохраняет `caret_visible` при смене документа.

| Событие | Действие |
|---|---|
| `WM_SETFOCUS` | `start_caret_timer` |
| `WM_KILLFOCUS` | `stop_caret_timer` |
| `WM_ACTIVATEAPP(false)` → `edit_notify_app_active` | `stop_caret_timer` во всех панелях |
| `WM_ACTIVATEAPP(true)` → `edit_notify_app_active` | `start_caret_timer` только в сфокусированной |
| `WM_SETTINGCHANGE` → `edit_notify_settings_changed` | `KillTimer` + `SetTimer(GetCaretBlinkTime())` |
| Клавиша / клик | `reset_caret_blink` — цикл с начала, сразу видима |

Accelerators: `CreateAcceleratorTableW` + `TranslateAcceleratorW` в message loop.
`Ctrl+N` → `CMD_FILE_NEW`, `Ctrl+O` → `CMD_FILE_OPEN`, `Ctrl+S` → `CMD_FILE_SAVE`.
**Ctrl+Z / Ctrl+Y** — НЕ в accelerator table; обрабатываются в `WM_KEYDOWN`
самого edit-контрола (как в VS Code / Notepad++), т.к. undo специфично
для документа в сфокусированной панели.


## Детали клавиатурной навигации

- `WM_KEYDOWN`: Up/Down/Left/Right/Home/End/PgUp/PgDn, Ctrl+Home/End,
  Ctrl+A, Ctrl+Z/Y. Shift+любая из них — расширение selection (см.
  раздел «Selection» выше, там и про мышь).
- Left/Right **переносятся** через границу строки (wrap).
- Up/Down/PgUp/PgDn **прижимают** col к длине новой строки если та
  короче — но не насовсем, см. «goal column» ниже.
- `get_line_len(view, row)` — получает длину через `get_line` callback или
  `wcslen(lines[row])`. Для BrdDoc вызывает ленивый decode (кэшируется).
- `ensure_caret_visible(hwnd, st)` — вызывается после каждого движения;
  скроллит если каретка вышла за видимую область.
- `WM_LBUTTONDOWN`: `SetFocus` + клик → (row, col) через `px/cell_w`,
  `py/cell_h` (`pixel_to_row_col`, разделяемый с `WM_MOUSEMOVE` для drag).
  col снэпится к границе кластера (`pixel_to_col`), не сырым `cw`.

### Баг №1: Up/Down теряли исходную колонку на короткой строке («goal column»)

**Симптом**: каретка на длинной строке в колонке N; Down переводит на
короткую строку — `col` прижимается к её длине (короче N); следующий Up
возвращает на длинную строку, но каретка остаётся в прижатой (короткой)
колонке вместо исходной N — а не потому что кто-то явно попросил туда
пойти, а просто потому что предыдущий прижатый `col` был буквально
записан обратно в `caret_col` и других значений уже не было.

**Причина**: `col` — одна-единственная переменная, которая на каждом
Up/Down и читается (откуда двигаться), и перезаписывается (прижатым
результатом) — «исходное намерение» после первого же прижатия физически
нигде не хранится.

### Баг №2: тот же Up/Down ломался на широких кластерах (флаг/CJK) —даже без короткой строки

**Симптом** (нашёлся на `tests/assets/foo.txt`): каретка перед 🚀 на
строке "你 🚀" (`col=2` — между CJK-символом и пробелом), Down — и каретка
улетает в самое начало следующей строки "🇯🇵 好", перед флагом, а не
куда-то рядом.

**Причина** — первая версия фикса (просто перенести `col` через строки
как есть) наступила на **уже существовавший** до Selection баг в
`col_snap` (`d2d_col_snap` в `win_edit_renderer_d2d.c`, задействован
ТОЛЬКО через Up/Down/PgUp/PgDn): он документированно «snap backward to
cluster start». Флаг 🇯🇵 — это смёрженный RI-кластер на 4 UTF-16 юнита в
начале строки (`text_pos=0, length=4`). `col=2` (перенесённый с другой
строки) падает СЕРЕДИНОЙ этого кластера → `col_snap` откатывает его к
началу кластера, т.е. к 0. Раньше это было безобидно (Up/Down просто
клэмпили по длине строки, до RI/emoji руки не доходили) — с переносом
произвольного `col` между строками с совершенно разной кластеризацией
это стало систематически ломаться.

### Финальное решение обоих багов — sticky goal, в единицах ячейки, не пикселя и не wchar_t-индекса

Промежуточная версия хранила `goal_x` как **абсолютный пиксель**
(`col_to_x(row,col)`, реверс уже существующего `pixel_to_col`, тот же
принцип, что использует клик мышью) — это чинит оба бага выше, но
ломается на зуме: `cell_w` пересчитывается в `d2d_zoom`, и старый
абсолютный `goal_x` после Ctrl+колёсика указывает не на ту колонку что
раньше (потребовал бы отдельной инвалидации на каждый ресайз/зум/будущую
смену шрифта — легко забыть сделать в новом месте).

Итоговый `EditWindowState.goal_cell` (float) хранит **отношение
`pixel_x / cell_w`** — «во сколько ячеек от начала строки», без привязки
к тому, сколько DIP сейчас в одной ячейке:
- не wchar_t-индекс — почему нельзя, см. баг №2 выше (RI/CJK/эмодзи
  кластер ≠ количество wchar_t, попытка перенести индекс между строками с
  разной кластеризацией не соответствует видимой позиции);
- не абсолютный пиксель — почему нельзя, см. баг про зум выше;
- отношение переживает и то, и другое: `cell_w` в любой момент времени
  ОДНА И ТА ЖЕ для всего документа (в этом и есть моноширинность) — при
  записи (`goal_cell_of`) делим на текущий `cell_w`, при чтении
  (`resolve_goal_col`) умножаем на текущий `cell_w` (уже другой, если
  был зум) и прогоняем через `pixel_to_col` — то же реальное
  cluster-aware hit-тестирование DirectWrite, которым уже пользуется
  клик мышью, а не наивное деление. Не завязано на конкретный рендер-бэкенд
  особым образом — GDI fallback просто использует `col*8.0f`, тот же
  наивный уровень точности, что и у остальных GDI-заглушек.

Раньше существовавший `col_snap` (снап колонки «назад» к началу
кластера) убран из vtbl целиком — он был нужен только для Up/Down/PgUp/
PgDn (единственные вызовы), и именно его политика снапа «назад» и
провоцировала баг №2; `pixel_to_col` полностью его заменяет и работает
правильно.

Обновляется (`goal_cell_of(st, row, col)`) в **любом** месте, где
`caret_col` пишется напрямую по горизонтальной причине — клик, драг,
ввод символа, Enter, Backspace/Delete, Undo/Redo, Ctrl+A, схлопывание
selection на край, кросс-пейн синк (`edit_adjust_cursor`) — ~10 мест
(см. `git grep goal_cell`). Сами Up/Down/PgUp/PgDn (через
`resolve_goal_col(st, row)`) читают, но не пишут — иначе следующий
Up/Down в цепочке унаследует то, что осталось после прижатия/снапа,
вместо исходной позиции.

**Важный нюанс порядка** в местах, что редактируют текст (do_insert_char,
Enter, Backspace): `goal_cell_of` вызывается ПОСЛЕ `content_version++`,
не до — иначе `ensure_row_cache` (через который `col_to_x` считает
пиксель) может поймать проверку версии на ещё-не-инвалидированном кэше
предыдущего содержимого этой строки.

### Up/Down/PageUp/PageDown на границе документа — прыжок в начало/конец

**Было**: на первой строке Up ничего не делал (`row > 0` не проходит);
если каретка не в колонке 0 — до самого начала документа стрелкой Up
было физически не добраться (только Home/Ctrl+Home). Симметрично для
Down/конца документа. То же для PageUp/PageDown.

**Стало** — как в большинстве редакторов: «упёрлись — следующее
нажатие идёт до упора». `VK_UP`/`VK_PRIOR` на строке 0: если `col !=
0`, прыжок в `(0,0)`. `VK_DOWN`/`VK_NEXT` на последней строке: если
`col` не равен длине строки — прыжок в конец последней строки. Guard
на «уже там» (`col != 0`/`col != end`), чтобы повторное нажатие на уже
достигнутой границе было честным no-op, а не лишним сбросом selection.
PageUp/PageDown получили это тем же кодом, что и Up/Down — граничная
ветка (`row > 0`/`row < line_count-1`) обёрнута вокруг уже
существовавшей постраничной логики, а не добавлена отдельным путём.

`goal_cell` **обновляется** в этом случае (в отличие от обычного
движения) — флаг `boundary_jump`, проверяется в хвостовом `switch`
наравне с обычной горизонтальной клавишей (тот же `switch`, что уже
перечисляет `VK_UP/VK_DOWN/VK_PRIOR/VK_NEXT` для пропуска обновления —
теперь пропуск условный: только если `!boundary_jump`): попадание в
колонку 0/конец строки здесь — такое же осознанное позиционирование,
как Home/End, а не «то, что осталось после клэмпа», которое не должен
наследовать следующий Up/Down в цепочке.

Shift+любая из них получает то же самое бесплатно — flag не завязан на
`shift`, а обычный anchor/selection механизм уже умеет расширять
выделение до любой новой позиции каретки, откуда бы она ни взялась.

## Детали вертикального скролла

- `WS_VSCROLL` на HWND edit-контрола → стандартный Win32 скроллбар.
- `scroll_to(hwnd, st, new_top)` — clamp + `update_scrollbar` + `InvalidateRect`.
- `visible_rows(st)` — `client_height / cell_h`, `client_height` обновляется
  в `WM_SIZE`, `cell_h` через `vtbl->get_cell_size()`.
- `SPI_GETWHEELSCROLLLINES` — уважаем настройку пользователя (Control Panel).
  `WHEEL_PAGESCROLL` → скролл на страницу.
- `SB_THUMBTRACK` / `SB_THUMBPOSITION` используют `GetScrollInfo(SIF_TRACKPOS)`,
  а не `HIWORD(wp)` — корректно для файлов с > 65 535 строк.
- Sub-notch аккумулятор `wheel_scroll_accum` отдельно от `wheel_zoom_accum`.

---

## Баг: табы ломали col↔пиксель модель (клик/каретка мимо цели)

**Симптом**: клик мышью (и, шире, любая позиция после первого `\t` в
строке) не попадал на реальный символ — каретка вставала раньше конца
строки и дальше вправо не двигалась, хотя текст на экране продолжался.
Обнаружено на `.ninja_log` (формат с `\t`-разделёнными колонками), но
затрагивает **любой** файл с табами — в т.ч. код с табовой индентацией.

**Причина**: весь рендер-пайплайн (каретка, клик-хиттест, cross,
selection) построен на модели "1 символ = 1 ячейка", `x = col * cell_w`.
DirectWrite же по умолчанию разворачивает `\t` в **свой** tab-stop,
никак не связанный с `cell_w` — после первого таба визуальная позиция
глифов расходится с `col * cell_w`, и чем дальше по строке, тем сильнее
разъезжается. Клик по видимому символу вычисляет `col = px / cell_w` —
получает **не тот** столбец, потому что пиксель, где символ реально
нарисован, и пиксель, который наша формула ожидает для этого `col`, —
разные числа.

**Фикс**: `IDWriteTextFormat::SetIncrementalTabStop(cell_w)` —
`brd_dw_text_format_set_tab_stop` в `win_d2d_wrap.h/.cpp`, вызывается
из `measure_cell()` в `win_edit_renderer_d2d.c` сразу после измерения
`cell_w` (единая точка — `measure_cell` и так уже вызывается из всех
трёх мест, где пересоздаётся `text_format`: `create`/`set_dpi`/`zoom`,
так что фикс автоматически подхватывается везде, без риска забыть
починить четвёртое место в будущем).

**Почему именно `cell_w`, а не что-то другое**: при табе позиция курсора
DirectWrite всегда **строго больше** текущей до следующего кратного
`IncrementalTabStop`. Если весь предшествующий текст — монопространственный
(каждый символ ровно `cell_w`), то текущая x-позиция перед табом всегда
кратна `cell_w` — значит следующий таб-стоп это ровно `+1 cell_w`, т.е.
таб визуально занимает **ровно одну ячейку**, как и любой другой символ.
Работает и для нескольких табов подряд (`\t\t`) — каждый добавляет ровно
одну ячейку.

---

## Grapheme clusters — курсор/клик для CJK, emoji, суррогатных пар

### Проблема

Модель "1 символ (WCHAR-код) = 1 ячейка" ломается тремя независимыми
способами, все они есть в `tests/assets/foo.txt`:

| Что | Пример | WCHAR-юнитов | Визуально |
|---|---|---|---|
| Суррогатная пара | 🚀 U+1F680 | 2 | 1 глиф |
| CJK (BMP, не суррогат) | 你 U+4F60 | 1 | 1 глиф, но **широкий** |
| ZWJ-последовательность | 👩‍💻 (WOMAN+ZWJ+LAPTOP) | 5 | 1 глиф (лигатура) |
| Флаг (2 regional indicator) | 🇯🇵 | 4 | 1 глиф |

Рендер (DirectWrite `DrawTextLayout`, pass 5) уже шейпит всё это
правильно — глиф на экране корректен. Но клик/каретка/cross считают
пиксель формулой `x = col * cell_w`, которая не знает о кластерах —
клик после суррогатной пары или CJK-иероглифа попадает не туда.

### Решение — fast path / slow path, без потери скорости на обычном коде

Источник истины — сам `IDWriteTextLayout`. **Важная поправка** (найдено
через диагностическое логирование, см. ниже): изначально предполагалось
использовать `HitTestTextRange(0, len, …)` для получения списка
кластеров — **это неверно**. Эта функция возвращает не список
кластеров, а геометрию (прямоугольники) для подсветки **всего
запрошенного диапазона** — для однострочного текста без переноса и
смены bidi-направления она отдаёт **один** прямоугольник на весь
диапазон, независимо от того, сколько там кластеров.

**Итоговый правильный примитив — `GetClusterMetrics`** (не
`HitTestTextPosition`-walk, которым чинили изначально — тот работал, но
требовал по вызову DirectWrite на каждый кластер; нашли лучший вариант
по официальному сэмплу Microsoft, см. ниже). Один вызов возвращает
**весь** список кластеров строки сразу — `DWRITE_CLUSTER_METRICS
{width, length, isWhitespace, isNewline, …}`. `textPosition`/`left`
(абсолютная позиция и x) он не даёт — это просто накопленная сумма
`length`/`width` предыдущих кластеров, считаем сами по ходу массива:

```c
pos = 0; x = 0
for each cm in GetClusterMetrics():
    span = {text_pos: pos, length: cm.length, left: x, width: cm.width}
    pos += cm.length
    x   += cm.width
```

Один вызов DirectWrite **на всю строку**, не на кластер и не на code
unit — дешевле, чем предыдущая версия с циклом `HitTestTextPosition`, и
работает только на cache miss.

### Справочник — какой метод `IDWriteTextLayout` для чего

Четыре метода легко перепутать (тут был и мой баг с `HitTestTextRange`,
описанный выше) — таблица по итогам всех находок:

| Метод | Направление | Возвращает | Для чего у нас |
|---|---|---|---|
| `HitTestPoint` | пиксель → символ | индекс + `isTrailingHit` + `isInside` + геометрия | клик мыши (`d2d_pixel_to_col`) |
| `HitTestTextPosition` | символ → пиксель | `(x,y)` + метрики кластера; `isTrailingHit` выбирает левый/правый край | общий примитив позиционирования каретки — у нас нужен именно в конце строки, см. ниже почему |
| `HitTestTextRange` | диапазон → геометрия | прямоугольники **подсветки всего диапазона** (НЕ по кластерам!) | подсветка selection (когда реализуем) — не для перечисления кластеров |
| `GetClusterMetrics` | (без параметров) | **весь** список кластеров одним вызовом | построение кэша `ensure_row_cache` |

**Порог `0x1100`** (начало Hangul Jamo) — ниже него нет ничего, что
монопространщик рисует широким или клеит в кластеры (ASCII, латиница,
кириллица, greek, пунктуация). Однопроходная проверка без единого
вызова DirectWrite:

```c
static bool line_is_simple(text, len) {
    for (i in text) if (text[i] >= 0x1100) return false;
    return true;
}
```

- **simple → быстрый путь**: `col == WCHAR-индекс`, `x = col*cell_w`,
  как и было, ноль дополнительных затрат.
- **не simple → медленный путь**: один вызов `GetClusterMetrics` на
  layout строки (который и так создаётся для pass 5) — верхняя граница
  массива результатов `= line_len` (кластеров не может быть больше
  символов, retry-логика не нужна).

### `isTrailingHit` — общий смысл, не трюк для конца строки

Важное уточнение к таблице выше: `HitTestTextPosition` — это **общий**
примитив "позиция → пиксель", `isTrailingHit` — не специальный флаг
для каких-то краевых случаев, а обычный выбор **какую сторону символа
брать**: `isTrailingHit=FALSE` — левый (leading) край кластера,
`isTrailingHit=TRUE` — правый (trailing) край. Позиция 5 с
`isTrailingHit=FALSE` и позиция 4 (кластер длины 1) с
`isTrailingHit=TRUE` — один и тот же пиксель на экране, если между
ними нет других кластеров.

Наш `col` по построению **всегда** оказывается leading-edge какого-то
кластера — не потому что так задумано API, а потому что `col_step`
всегда возвращает либо начало следующего кластера (`span.text_pos`),
либо `line_len`. Значит `find_span(col)->left` — это ровно
`HitTestTextPosition(col, isTrailingHit=FALSE)`, просто взятый из кэша
вместо живого вызова. **Единственная** позиция, которая структурно не
совпадает ни с одним leading edge — конец строки: там нет "следующего"
кластера, leading edge которого можно было бы найти. Вот здесь и нужен
trailing edge — не как трюк "для конца строки", а как естественное
применение той стороны кластера, которая в этом единственном месте
доступна.

### Конец строки — на практике

Каретка в конце exotic-строки (`col == line_len`) не попадает ни в один
кэшированный span (все span'ы покрывают `[0, line_len)`, а `col ==
line_len` — уже "после" последнего). `col_to_x` падал в fallback
`col * cell_w` — формула для простых строк, к реальной ширине
exotic-глифов отношения не имеющая. Разница накапливалась
пропорционально длине строки: для одной эмодзи почти незаметно, для
длинной строки с несколькими флагами — курсор "улетал" далеко вправо.

Разобрал `Windows-classic-samples/PadWrite/TextEditor.cpp`
(официальный сэмпл Microsoft) — там `GetCaretRect` представляет
позицию каретки не плоским индексом, а парой `(базовая позиция,
isTrailingHit)`. Для конца строки: берём последний валидный `textPosition`
и вызываем `HitTestTextPosition(pos, isTrailingHit=TRUE, …)` — DirectWrite
сам возвращает правый край последнего кластера общим механизмом, без
специального кода под этот случай.

У нас архитектура на кэше spans (важно для производительности — см.
раздел про кэш ниже), поэтому применяем ту же идею **над кэшем**, не
живым вызовом: `last_span.left + last_span.width` математически равно
тому, что вернул бы `HitTestTextPosition` с `isTrailingHit=TRUE` для
этой же позиции — тот же результат, без лишнего обращения к DirectWrite:

```c
static float col_to_x(r, col) {
    if (!r->cache_spans) return col * r->cell_w;
    span = find_span(r, col);
    if (span) return span->left;          // leading edge — обычный случай
    // конец строки: нет leading edge следующего кластера — берём
    // trailing edge последнего (см. isTrailingHit выше)
    last = &r->cache_spans[r->cache_span_count - 1];
    if (col >= last->text_pos + last->length)
        return last->left + last->width;
    return col * r->cell_w;  // не должно происходить
}
```

### Tab size = 4 (пока хардкод, потом настройка)

`SetIncrementalTabStop(4 * cell_w)` вместо `1 * cell_w` — таб
выравнивается на следующую колонку, кратную 4 (традиционная
tab-stop-семантика: из колонки 2 таб ведёт в колонку 4 — это 2 ячейки
продвижения, не 4). DirectWrite это уже умеет "бесплатно": пока весь
предыдущий текст монопространственный (кратен `cell_w`), следующий
таб-стоп всегда оказывается кратен `cell_w` тоже.

**Побочный эффект**: при `TAB_SIZE_CELLS != 1` ширина таба становится
контекстно-зависимой (зависит от того, с какой колонки он начался) —
инвариант "1 символ = `cell_w`", на котором держится fast path, для
таб-содержащих строк больше не верен. `line_is_simple` теперь исключает
такие строки из fast path — они идут через кэш кластеров наравне с CJK
и эмодзи, хотя таб сам по себе `< 0x1100`.

### Regional Indicator пары — DirectWrite их не клеит сам


Эмпирически (тем же логированием) обнаружено: одиночные суррогатные
пары (🚀, 𠀀) и ZWJ-последовательности (👩‍💻) `HitTestTextPosition`
кластеризует верно — а вот **пары Regional Indicator, образующие
флаг** (🇯🇵, 🇺🇸, 🇨🇳) — нет. Каждый индикатор (2 code unit'а,
суррогатная пара) возвращается как **отдельный** кластер, хотя шрифт
рисует пару слитно, одним флагом. По UAX#29 смежная пара RI+RI —
единый extended grapheme cluster, но DirectWrite не реализует это
правило на уровне hit-test кластеризации (только в шейпинге глифов) —
разошлись "что склеил шрифт визуально" и "что вернул hit-test".
Результат — курсор останавливается на невидимой границе внутри
флага, ровно посередине.

**Фикс — постобработка** (`merge_regional_indicator_pairs` в
`win_edit_renderer_d2d.c`, сразу после сбора spans, до записи в кэш):
если два соседних кластера длиной 2 идут вплотную и оба — Regional
Indicator, склеиваем в один `length=4`. Regional Indicators (U+1F1E6–
U+1F1FF) как суррогатная пара всегда `high=0xD83C` (весь блок
умещается в одну ведущую суррогатную единицу), `low∈[0xDDE6,0xDDFF]` —
достаточно проверить эти два байта, полная UTF-16-декодировка не
нужна.

**TODO на будущее**: emoji с модификатором тона кожи (Fitzpatrick
modifiers, 👍🏽ит.п. — `Emoji_Modifier_Base + Emoji_Modifier`) —
архитектурно та же природа проблемы (два кодпоинта, лигатура на уровне
шрифта), но не проверено эмпирически (нет примера в
`tests/assets/foo.txt`). Если всплывёт баг того же вида — тот же
паттерн постобработки.

### Клик мимо кэша — тот же RI-баг, но в другом примитиве (нашёл пользователь)

**Симптом**: клик в правую половину флага (например 🇨🇳) визуально
ставит каретку ПЕРЕД флагом — выглядит корректно. Но Enter (или ввод
символа, Backspace, Delete) в этой позиции разрезает флаг пополам —
курсор был не там, где казалось.

**Причина**: `merge_regional_indicator_pairs` чинит только `cache_spans`
— кэш, которым пользуются `col_to_x`/`col_step`/рендер (pass 3/4/6). Но
`d2d_pixel_to_col` (клик мыши) кэш вообще не трогал — вызывал
`HitTestPoint` на **отдельном свежесозданном** `IDWriteTextLayout`
напрямую и возвращал сырой результат. DirectWrite hit-test на уровне
кодпоинтов (не знает про RI-пары, см. секцию выше) может вернуть
позицию РОВНО МЕЖДУ двумя RI-кодпоинтами одного флага (2 code unit'а из
4). Почему это не было видно раньше: `col_to_x`/PASS 6 рисуют каретку
через `find_span` — а для col, попадающего ВНУТРЬ смёрженного
4-юнитного span'а, `find_span` возвращает span целиком, так что
каретка визуально рисуется у его начала (перед флагом) — независимо от
того, что реальное сохранённое значение `col` было 2, не 0. Рендер
"прячет" некорректную позицию, но `brd_doc_enter`/`brd_doc_delete_fwd`
работают с сырым `col` напрямую, без такого прикрытия — отсюда разрез
посередине (Enter) и удаление только "второй половины" через Delete
(`count = col_step(+1) - col = 4 - 2 = 2`, удаляет юниты [2,4), не
[0,4) — от флага остаётся "половинка", ровно баг №4 из того же
отчёта).

**Фикс**: `d2d_pixel_to_col` снапается через тот же `cache_spans`/
`find_span`, что и остальные примитивы — не к началу span'а
безусловно, а к ближайшему краю (`px < left + width/2 ? text_pos :
text_pos+length`), тем же принципом, каким `isTrailingHit` уже выбирает
сторону кластера при обычном (не смёрженном) hit-test. `resolve_goal_col`
(Up/Down/PageUp/PageDown) вызывает тот же `pixel_to_col` — тот же фикс
закрывает и потенциальный баг при вертикальной навигации на строку с
флагом на похожей x-позиции, хотя отдельно это не проверялось (нет
конкретного отчёта).

### Кэш на одну строку — почему пересчёт не идёт на каждый кадр

Медленный путь пересчитывается **не на каждый paint**, а только когда
меняется: строка каретки (`row`), содержимое (`content_version`), или
zoom/DPI (шрифт другого размера — старые пиксели невалидны). Пока
каретка просто мигает — сравнение двух `int`, ни одного вызова
DirectWrite.

```c
struct EditRenderer {
    ...
    int             cache_row;              // -1 = невалиден
    uint32_t        cache_content_version;
    BrdClusterSpan *cache_spans;            // NULL = simple-строка
    int             cache_span_count;
};
```

`content_version` — новое поле в `EditorView` (`src/core/edit_view.h`,
портабельно — просто `uint32_t`, ни один платформенный тип). Бампается
`win_edit.c` на **каждой** content-changing операции (insert/backspace/
delete/enter/undo/redo), плюс безусловно в `edit_adjust_cursor` (правка
в соседней панели — грубая инвалидация вместо точного per-row трекинга,
проще и достаточно дёшево, т.к. кросс-панельные правки редки).

Кэш общий для трёх потребителей — рисования (pass 3 cross-column,
pass 6 caret) и ввода (клик, стрелки), потому что все они оперируют
**одной и той же** текущей строкой каретки в подавляющем большинстве
случаев. Клик может попасть на другую строку — тогда кэш просто
перезаписывается на неё (что даже полезно: если клик переносит туда
каретку, кэш уже тёплый к следующему paint).

**PASS 4 (selection) было решено сознательно не трогать в этом заходе** —
Selection тогда ещё не был интерактивен, реальным UI недостижим, чинить
мёртвый код рано. Позже, когда Selection реализовали (см. раздел
«Selection» выше), PASS 4 обновили тем же способом — `ensure_row_cache` +
`col_to_x`, как PASS 3/6.

### Новый примитив: `col_step` — общий для стрелок, Backspace, Delete

```c
int (*pixel_to_col)(r, view, row, px)   // клик → колонка, на границе кластера
int (*col_step)(r, view, row, col, dir) // ±1 кластер (не WCHAR!)
```

`col_step` — один примитив на три применения:
- `VK_LEFT`/`VK_RIGHT` — движение на кластер вместо WCHAR-юнита;
- **Backspace** — `count = col - col_step(..., -1)` — сколько WCHAR
  реально удалять, чтобы не оставить "половину" суррогатной пары;
- **Delete** — симметрично, `count = col_step(..., +1) - col`.

(Четвёртый примитив, `col_to_x` — реверс `pixel_to_col` — появился позже,
вместе с Selection и sticky goal column; там же выяснилось, что
изначальный `col_snap` — «произвольный `col` с одной строки → назад к
границе кластера на новой» — был не тем инструментом: снап «назад»
систематически ломался на широких кластерах в начале строки. Подробности
— раздел «Детали клавиатурной навигации» → «Баг №2».)

### Изменение сигнатуры `brd_doc_backspace`/`delete_fwd`

Добавлен параметр `count` (сколько WCHAR-юнитов составляет кластер под
кареткой) — вычисляется в `win_edit.c` через `col_step` **до** вызова в
core. `brd_doc`/`brd_gap`/`BrdHistory` не меняются в остальном — `count`
просто протекает как длина текста в `brd_gap_extract`/`brd_history_push`,
той же дорогой, что уже работала для многосимвольной коалесценции.
Merge-ветки (col=0 backspace, EOL delete) параметр игнорируют — это
структурная операция, не посимвольное удаление.

### Тестирование: `wchar_t` — не всегда UTF-16!

Важная методологическая находка при написании тестов: **на Linux
`wchar_t` — 4 байта (UTF-32)**, на Windows — 2 байта (UTF-16). Тест на
"суррогатную пару" с литералом `L"\xD83D\xDE00"` означает "одна пара"
**только** на Windows; на Linux (где реально гоняются наши тесты через
`posix_vmem`) это два независимых 32-битных кодпоинта — семантика
ломается молча, без ошибки компиляции.

Для core-тестов (`test_brd_doc.c`), которым важно только "N WCHAR-юнитов
как один атомарный undo", это неважно — `brd_doc`/`brd_gap` в принципе
не знают о Unicode, только о количестве. Тесты используют
платформо-нейтральные заглушки (`L"XY"` вместо настоящей суррогатной
пары) — что тестируется, то и означает буквально: "N единиц удаляются
как одна undo-группа", без утверждений о реальной Unicode-семантике.

**Само определение границ кластеров** (`col_step`, живёт в
`win_edit_renderer_d2d.c`) требует настоящего DirectWrite-устройства —
не тестируется автоматически в песочнице (нет Wine), верифицируется
только на реальной Windows-машине.

### tests/assets/foo.txt

Файл-регрессия для ручной проверки на Windows — покрывает все четыре
случая таблицы выше плюс таб перед флагом (комбинация двух багов сразу:
таб-фикс + кластер-фикс должны работать вместе).

---

## Selection

Полностью реализовано поверх уже существующего `has_selection`/
`sel_row0..sel_col1` в `EditorView` — новых полей в core не понадобилось,
всё в `win_edit.c` + `win_edit_renderer_d2d.c`.

### Модель: anchor + caret

`EditWindowState.anchor_row/col` — фиксированный конец выделения (там, где
началось Shift-выделение или drag); caret — всегда подвижный конец. И
мышь (`WM_LBUTTONDOWN` → `WM_MOUSEMOVE` пока зажата кнопка, через
`SetCapture`), и клавиатура (Shift+стрелки/Home/End/PgUp/PgDn) пишут в
один и тот же anchor и нормализуют через `set_selection()` — общий хелпер,
схлопывающий пустой диапазон (`anchor == caret`) обратно в
`has_selection = false`, а не оставляющий selection нулевой ширины.

### Плейн-стрелка при активном selection — коллапс на край, не «откуда каретка гналась»

Как в VS Code/Notepad: обычная стрелка (без Shift) при активном selection
не продолжает двигаться от текущей позиции каретки — она схлопывает
selection на нужный край. Left/Home/PgUp/Up → `sel_row0/col0`; Right/End/
PgDn/Down → `sel_row1/col1`. Для Left/Right это ВЕСЬ ход целиком (лишний
шаг не делается); для остальных — обычная логика движения продолжает
работать, но уже от края, а не от каретки. Реализовано как блок ДО
`switch(wp)`, переопределяющий стартовые `row`/`col` — сам `switch` не
менялся (кроме тел `VK_LEFT`/`VK_RIGHT`, которые в этом случае просто
ничего не делают).

### Удаление selection — существующие примитивы + новая group-семантика в BrdHistory

`brd_doc_delete_fwd(row, col, count)` при `col == line_len(row)` уже И ТАК
является структурным merge со следующей строкой (см. раздел про
Backspace/Delete merge выше) — этого достаточно, чтобы собрать удаление
**многострочного** selection без единой новой функции в `brd_doc.c`:

1. `(row1 - row0)` раз подряд вызвать `brd_doc_delete_fwd(row0, line_len(row0), 1)`
   — каждый вызов фолдит следующую строку в `row0`, не трогая текст.
2. Один финальный `brd_doc_delete_fwd(row0, col0, merged_col1 - col0)` —
   убирает сам выделенный диапазон.

Однострочный selection — тривиальный частный случай (`row0 == row1`,
шаг 1 не выполняется вовсе): один вызов, ничем не отличается от обычного
редактирования.

`merged_col1` — эквивалент старой позиции `(row1, col1)` в получившейся
единой строке — сумма ОРИГИНАЛЬНЫХ длин всех строк между `row0` и `row1`
(строго `row0..row1-1`), плюс сам `col1`. Финальная версия считает это
**одним проходом ДО начала мерджей** (`for row in row0..<row1: sum +=
line_len(row)`), а не пытается вывести по ходу цикла — на этом
конкретном месте нашлись подряд ДВА разных неправильных способа
это сделать по ходу дела, каждый по-своему тонко неверный:

**Баг №1** (нашли тесты, `MultiLineSelectionDeleteAcrossThreeRows`):
брать длину как `brd_doc_line_len(doc, row0)` — длину строки-АККУМУЛЯТОРА
ПЕРЕД мерджем — но начиная со ВТОРОЙ итерации это уже не длина одной
поглощённой строки, а НАКОПЛЕННАЯ длина всех предыдущих — каждая раньше
поглощённая строка считается ещё раз. Работало только для 2-строчного
selection (там всего одна итерация, накапливать ещё нечего).

**Баг №2** (нашёл пользователь руками: `foo.txt`, Shift+Down на первой
строке, Del — от строки остаётся хвост-символ): "исправление" бага №1
взяло длину как `brd_doc_line_len(doc, row0 + 1)` — длину строки, которая
ВОТ ЭТОЙ итерацией поглощается, измеренную ДО мерджа. Выглядит логично
(и даже устраняло симптом бага №1), но за весь цикл суммирует длины строк
`{row0+1 .. row1}` — а нужны `{row0 .. row1-1}`. Отличие ровно на одну
позицию: лишняя `row1` (не нужна — `col1` уже её учитывает) вместо
недостающей `row0`. Для 2-строчного (однократный мердж) selection это
означает: используется длина `row1` там, где нужна длина `row0`.

Оба теста (`MultiLineSelectionDeleteAcrossThreeRows` и его undo/redo
пара) в тот момент использовали `"hello"`(5)/`"big"`(3)/`"world"`(5) —
длины ПЕРВОЙ и ПОСЛЕДНЕЙ строки СОВПАДАЛИ (обе 5), так что баг №2 давал
численно тот же результат, что и правильный ответ, и тесты благополучно
зеленели, не отловив его. Добавлен отдельный тест с заведомо разными
длинами первой/последней строки
(`MultiLineSelectionDeleteWholeFirstLineAsymmetricLengths`, `"12345"`/`"ab"`,
именно сценарий пользователя) — **методологический урок**: тестовые
данные для такого рода арифметики должны быть намеренно асимметричны,
иначе совпадение чисел маскирует реальный сдвиг на позицию.

**Undo/redo как одно действие — group-семантика в `BrdHistory`**
(`brd_history_begin_group()`/`end_group()`, обёртки `brd_doc_begin_group()`/
`end_group()`; `delete_selection` конкретно использует
`begin_group_range()` — см. «Горизонтальная прокрутка» → «Профиль показал»
выше про диапазонную аннотацию и почему она понадобилась): вся
последовательность шага 1 (несколько `BRD_OP_MERGE`) + шага 2
(`BRD_OP_DELETE_FWD`) оборачивается в одну группу. `BrdUndoOp.group_start`
помечает хронологически ПЕРВУЮ запись группы; `brd_doc_undo()`/
`brd_doc_redo()` двигают ровно ОДНУ запись за вызов (нужно применить
КАЖДУЮ — это реальные изменения в `BrdLine`) и возвращают `out_more` —
вызывающий (`WM_KEYDOWN`'s Ctrl+Z/Ctrl+Y) крутит цикл, пока `out_more ==
true`. Cross-pane уведомление о правке (в отличие от самого применения
правки) при этом **не** шлётся на каждый шаг — копится `out_range` по
ходу цикла и уходит одним `notify_range_changed` после цикла целиком (см.
выше) — с точки зрения пользователя одно нажатие Ctrl+Z, и ровно одно
сообщение соседней панели, что бы ни делалось внутри.

Заодно тем же механизмом (`begin_group`, не обязательно `_range`)
починен **предсуществовавший** баг с Overwrite
(`brd_doc_overwrite_char` пишет DELETE+INSERT как два раздельных `seal`-а,
но `seal` только блокирует коалесценцию соседних пушей ОДНОГО типа — не
создаёт атомарную группу разных типов; тест `test_brd_doc.c` раньше
буквально назывался `OverwriteUndoRequiresTwoSteps` и фиксировал это как
факт). Теперь `OverwriteUndoIsOneUserAction` — один Ctrl+Z полностью
восстанавливает перезаписанный символ.

### Кросс-пейн: selection просто дропается, не двигается

`edit_adjust_cursor` (см. раздел про Split-view cursor sync выше) умеет
только сдвигать caret на `delta_rows ∈ {0, ±1}` для чужой правки в
соседней панели того же документа. Обобщать то же самое на ДВЕ точки
selection — это удвоение и без того не самой тривиальной арифметики ради
случая «в соседней панели активно выделение ИМЕННО когда прилетает чужая
правка» — довольно редкого. Вместо этого: любая правка в другой панели
безусловно сбрасывает `has_selection` в этой (`st->view.has_selection =
false` рядом с уже существующим безусловным `content_version++` —
комментарий в коде объясняет, почему оба решения намеренно
консервативны).

### Рендер (PASS 4) — та же кластер-осознанность, что у PASS 3/6

До этого PASS 4 рисовал прямоугольник выделения через сырое `col*cw`
(TODO с самого начала, поскольку `has_selection` тогда некому было
выставлять). Теперь — `ensure_row_cache` + `col_to_x` на каждую
затронутую строку, как PASS 3 (подсветка колонки под кареткой) и PASS 6
(сама каретка): край выделения после суррогатной пары/CJK/флага
попадает точно на границу глифа, а не «съедает» половину кластера.

### Select All (Ctrl+A) и явная очистка selection на Undo/Redo

Оба добавлены попутно, т.к. почти бесплатны при уже готовых примитивах:
`Ctrl+A` — `set_selection(0, 0, last_row, last_col)`; Undo/Redo —
`has_selection = false` на успехе (структурная правка документа могла
сделать старые `sel_row0..sel_row1` невалидными — `line_count` мог
уменьшиться).

### Проверено

`BrdHistory`/`brd_doc.c` (group-семантика выше) — core, портируемый:
собран и прогнан нативно в песочнице (gcc + `posix_vmem.c`), включая
`valgrind --leak-check=full --track-origins=yes` — 0 ошибок, 0 утечек.
21 тест в `test_brd_history` (9 новых — группы), 39 в `test_brd_doc`
(тест на 3-строчный selection закрепляет фикс бага накопления; тест на
group round-trip через `brd_doc_undo`/`redo` закрепляет атомарный undo;
`OverwriteUndoIsOneUserAction` заменил старый
`OverwriteUndoRequiresTwoSteps`, который документировал баг, а не фикс).

`win_edit.c` + `win_edit_renderer_d2d.c` + `win_edit_renderer.h`/
`win_edit_renderer_gdi.c` (Selection UI, goal_cell, vtbl `col_snap` →
`col_to_x`) — Windows-only, нельзя выполнить в песочнице. Проверено
кросс-компиляцией через `x86_64-w64-mingw32-gcc`/`g++` (`-std=c17 -Wall
-Wextra -DUNICODE -D_UNICODE`) — 0 предупреждений на изменённых файлах, и
**весь** `Bred4.exe` (все source-файлы проекта, линковка с `d2d1`/
`dwrite`/`comctl32`/`comdlg32`) собирается и линкуется без неразрешённых
символов. Это ловит опечатки/несовпадения сигнатур, но не заменяет
реальный прогон на Windows — поведенческая проверка (мышь/Shift+стрелки/
Up-Down по строкам с эмодзи/зум/undo многострочного selection) нужна от
пользователя.

---

## Горизонтальная прокрутка

### Модель координат — пиксель, не колонка

`EditorView.h_scroll_x` (int, px) — зеркало `scroll_top`, но в пикселях.
`col_to_x`/`pixel_to_col` остаются "чистыми" (без знания о скролле —
ровно как они уже сегодня не знают о `scroll_top`): сдвиг на
`h_scroll_x` — забота вызывающего кода (PASS 3/4/5/6 в рендере,
`pixel_to_row_col` в хит-тесте), не самих примитивов. Почему именно
пиксель, а не колонка (как в самой первой версии этой идеи — см. раздел
про длинные строки выше) — та же причина, что у `goal_cell`: колонка не
единица длины при широких кластерах (CJK/emoji/RI-флаги), а горизонтальный
скролл в первую очередь должен совпадать с тем, что реально нарисовано.

### Рендер (PASS 3/4/5/6) и хит-тест — просто вычесть/прибавить h_scroll_x

PASS 2 (подсветка строки под кареткой, на всю ширину) не тронута — она и
так на всю `vp_w`, скролл по x её не касается. PASS 3/4/6 вычитают
`h_scroll_x` из уже вычисленного `col_to_x(...)`. PASS 5 (сами глифы)
рисует с `origin.x = -h_scroll_x` вместо `0.0f`, maxWidth
constraint увеличен (999999 вместо `vp_w`) — word-wrap выключен, так что
на разбивку строк это не влияет, но full-length layout должен измеряться
на всю свою реальную ширину, а не обрезаться по `vp_w`, иначе то, что
должно быть видно после скролла вправо, никогда бы не измерилось. Про то,
что этот layout по-прежнему строится на ВСЮ строку (не срез) — см. раздел
выше про длинные строки, это отдельный, не решённый в этом заходе вопрос.

`pixel_to_row_col` (клик/драг мышью, `win_edit.c`) прибавляет
`h_scroll_x` к экранному `px` перед вызовом `pixel_to_col` — тот же
трюк, каким `row` уже сегодня получает `+ scroll_top`.

### Скроллбар — всегда виден, disabled когда не нужен

`WS_HSCROLL` на самом control HWND (как уже был `WS_VSCROLL`) —
`update_scrollbar` проставляет `SB_HORZ` с `SIF_DISABLENOSCROLL`, той же
идиомой, какой уже сегодня работает вертикальный (там это уже было
`SIF_DISABLENOSCROLL`, только не документировано явно как приём "always
visible, greyed if unneeded" — теперь используется целенаправленно и для
второго скроллбара). `nMax`/`nPage`/`nPos` — в пикселях
(`max_line_width`/`client_width`/`h_scroll_x`), та же арифметика с
"минус 1" на верхней границе, что и у вертикального (строки → пиксели).
`WM_HSCROLL` зеркалит `WM_VSCROLL` (`SB_LINELEFT/RIGHT` = ширина
символа, `SB_PAGELEFT/RIGHT` = ширина viewport, `THUMBTRACK` — напрямую
из `GetScrollInfo`). Shift+колесо мыши — горизонтальный скролл
(стандартная конвенция) — отдельный аккумулятор `wheel_hscroll_accum`,
**не** переиспользует `wheel_scroll_accum` вертикального колеса: общий
счётчик под-notch на две разные оси дал бы утечку доли notch между
осями при быстром переключении между обычным и Shift+колесом.

### Каретка всегда в видимой области по горизонтали

Расширена уже существовавшая `ensure_caret_visible` (а не заведена
отдельная функция) — она и так вызывается во всех местах, где каретка
может сдвинуться (~10 мест: ввод, Enter, Backspace/Delete, Undo/Redo,
клик, Ctrl+A, схлопывание selection). Логика симметрична вертикальной,
только в пикселях: `cx = col_to_x(caret)`; если `cx < h_scroll_x` —
скроллим влево до `cx`; если `cx >= h_scroll_x + client_width` —
скроллим вправо так, чтобы `cx` оказался у правого края (с отступом в
пару пикселей, чтобы сама каретка не рисовалась ровно на границе).

### Расчёт самой длинной строки — не блокируя ввод

Главная сложность: скроллбару нужен `max_line_width` (реальная ширина
самой широкой строки в пикселях) для диапазона, но пересчитывать это по
всему документу на каждое нажатие клавиши — реальный риск затормозить
печать в большом файле. Асимметричная стратегия: **расти —
синхронно и мгновенно, сжиматься — лениво и в фоне.**

- **Быстрый путь** (`track_line_width_growth`, вызывается из
  `ensure_caret_visible` — то есть на каждое движение каретки, бесплатно,
  без отдельных hook-точек): перемерить строку, на которой сейчас
  каретка; если она стала шире текущего `max_line_width` — расширить
  немедленно. Для "простой" строки (99% реального кода) это `len *
  cell_w` — O(1), тот же быстрый путь, которым уже пользуется
  кластерный кэш (`ensure_row_cache`/`col_to_x`). Печатаете длинную
  строку посимвольно — скроллбар расширяется в реальном времени, без
  задержки.
- **Инвалидация** (`invalidate_max_line_width`) — **никогда не уменьшает
  `max_line_width` сама**, только помечает "грязным" и (пере)запускает
  фоновый скан с нуля. Вызывается:
  - при структурных правках (`update_line_count` — заменил все прямые
    присваивания `st->view.line_count = ...`, сравнивает старое/новое
    значение) — после Enter/merge/multi-line delete/undo-redo индексы
    строк могли сдвинуться, старый `max_line_row` мог "уехать";
  - при зуме/смене DPI (`rescale_max_line_width`) — здесь **не** просто
    инвалидация: `cell_w` меняется для ВСЕХ строк разом, так что старое
    значение сразу же пересчитывается пропорционально
    (`max_line_width *= new_cw/old_cw`) — это не идеально точно
    (font hinting не строго линеен), но гарантирует, что скроллбар не
    станет временно УЖЕ, чем реальный контент, пока не подоспеет точный
    фоновый скан;
  - при подключении нового документа (`reset_max_line_width`,
    вызывается из `edit_set_view`) — здесь, в отличие от обычной правки,
    старое значение вообще не имеет смысла для другого файла, поэтому
    жёсткий сброс в 0, а не просто "грязный" флаг.

  Направление инварианта важно: диапазон скроллбара может на время
  оказаться **шире, чем нужно на самом деле** (безобидно — немного
  лишнего пустого места в конце скролла), но никогда — **уже**
  (это была бы настоящая проблема: не дать доскроллить до реального
  конца строки).

- **Фоновый скан** (`advance_line_width_scan`, таймер
  `HSCROLL_SCAN_TIMER_ID`, ~раз в кадр) — обрабатывает по `scan_next_row`
  вперёд, бюджет двойной: жёсткий потолок на число строк за тик
  (`HSCROLL_SCAN_LINE_CAP`, подстраховка) И по времени через
  `QueryPerformanceCounter` (`HSCROLL_SCAN_BUDGET_MS` ≈ 2 мс,
  реальный ограничитель — QPC проверяется не на каждой строке, а раз в
  `HSCROLL_SCAN_QPC_EVERY`, чтобы сам вызов QPC не стал заметной долей
  бюджета). Копит результат в `scan_max_w`/`scan_max_row` — публикует
  его как `max_line_width`/`max_line_row` только когда дошёл до конца
  документа целиком, никогда посередине (иначе временный "промежуточный"
  максимум мог бы быть МЕНЬШЕ настоящего — нарушило бы инвариант выше).
- **Видимое на экране — всегда точно и сразу**, не дожидаясь очереди
  фонового скана (`measure_visible_rows`, дёшево — десятки строк):
  вызывается при любом вертикальном скролле (внутри `scroll_to` — единая
  точка для колеса/скроллбара/клавиатурной навигации), при ресайзе окна
  (`WM_SIZE` — стало видно больше строк) и при открытии файла
  (`reset_max_line_width`, чтобы первый же кадр был примерно правильным,
  не дожидаясь ни одного тика таймера).
- **Split-view**: обе панели независимо считают свой `max_line_width` —
  избыточно (документ общий), но безвредно, тот же компромисс, каким уже
  сегодня у каждой панели свой кластерный кэш. Важная деталь: правка в
  ОДНОЙ панели должна мгновенно расширить `max_line_width` и у ДРУГОЙ
  панели того же документа, иначе split-view с одной длинной строкой,
  напечатанной в панели A, оставил бы скроллбар панели B временно
  "слишком узким" (нарушение того же инварианта) — `edit_adjust_cursor`
  теперь тоже вызывает `track_line_width_growth` на однострочных правках
  чужой панели, не только на структурных.

### Запас в конце прокрутки (scroll-past-end)

**Баг**: каретка в конце самой длинной строки оказывалась невидимой —
`h_scroll_x` клэмпился ровно по `max_line_width - client_width`, так что
`cx - h_scroll_x` для каретки в конце строки упирался точно в правый
край viewport'а (или за него) и не рисовался. Та же логика затронула бы
и последнюю строку по вертикали.

**Фикс**: `compute_max_scroll_top`/`compute_max_scroll_x` — общие
хелперы, теперь единственное место, где считается верхняя граница
скролла (раньше формула была продублирована в `scroll_to`/`scroll_to_x`
и в `update_scrollbar` по отдельности — реальный риск разъехаться,
как и вышло с этим багом). Добавляют запас (`V_SCROLL_MARGIN_ROWS` = 3
строки, `H_SCROLL_MARGIN_CHARS` = 4 символа) — **но только когда
прокрутка и так уже нужна** (`if (max_top > 0) max_top +=
margin`) — иначе документ, который и без того целиком помещается на
экран, обзавёлся бы "мнимой" прокруткой на пустом месте, и
`SIF_DISABLENOSCROLL` неверно показал бы скроллбар активным вместо
disabled.

### Проверено

`win_edit.c`/`win_edit_renderer_d2d.c`/`win_edit_renderer_gdi.c` —
Windows-only, core не менялся вовсе (кроме `edit_view.h` — чистый
заголовок, новое поле). Кросс-компиляция через mingw — 0 предупреждений
на изменённых файлах, полная линковка `Bred4.exe` дважды с нуля.
Поведенческая проверка (реальный тайминг фонового скана на большом
файле, визуальная точность скролла на широких кластерах, Shift+колесо)
нужна на настоящей Windows-машине.

---

## Тестовая инфраструктура

### Проблема и решение

До этого момента вся верификация шла через кросс-компиляцию mingw-w64 —
код собирался, линковался, но **ни разу не запускался** (Wine недоступен
в песочнице). Компиляция ловит опечатки и несовпадения сигнатур, но не
логические ошибки — а именно они опаснее всего в gap buffer/undo-стеке
(off-by-one при сдвиге gap, некорректное EOL при merge, утечка text_handle
в истории).

**Решение**: `VMemOps` — уже абстрактный vtable (`reserve/release/commit/
decommit`), `flo_pool.c` никогда не вызывает `VirtualAlloc` напрямую.
Значит можно подставить POSIX-бэкенд на `mmap`/`mprotect` и **реально
выполнять** весь стек тестов нативно на Linux, а не только
компилировать.

```
src/core/flo_pool.c            ← вызывает VMemOps, ничего не знает о платформе
    ├── src/platform/win32/win_vmem.c   VirtualAlloc/VirtualFree — прод
    └── tests/posix_vmem.c              mmap/mprotect — только тесты

tests/test_vmem.h  — выбирает бэкенд по платформе:
    #ifdef _WIN32   → win_vmem_ops()
    #else            → posix_vmem_ops()
```

### posix_vmem.c — нюанс выравнивания страниц

`mprotect()` требует **строго выровненный на страницу** адрес и падает
с `EINVAL` иначе. `VirtualAlloc(MEM_COMMIT)` в этом смысле снисходительнее
— молча округляет адрес вниз до границы страницы. `flo_pool.c` активно
пользуется этим послаблением (коммитит произвольные под-диапазоны
зарезервированной области — например, один `FloHeader` на невыровненном
смещении).

`posix_vmem.c` воспроизводит поведение Windows явно — `align_range()`
округляет `[addr, addr+size)` наружу до границ страниц перед каждым
`mprotect`/`madvise`. Без этого первый же `commit()` падал с ассертом
внутри `flo_pool.c` (поймано и исправлено в процессе, до этого тесты не
запускались вообще ни разу за всю историю проекта).

### Структура тестов

```
tests/
├── test_vmem.h           выбор VMemOps-бэкенда по платформе
├── posix_vmem.c/h        mmap-бэкенд, только для тестов
├── test_flo_pool.c        9 тестов — существующий, обновлён на test_vmem_ops()
├── test_brd_gap.c        18 тестов — gap buffer: move, insert, delete, grow, extract
├── test_brd_history.c    14 тестов — коалесценция, seal, undo/redo, redo-tail
└── test_brd_doc.c        33 теста — вся связка целиком: insert/overwrite/
                                       backspace/delete/enter/merge/undo/redo/
                                       clipboard range, через реальный BrdDoc API
```

78 теста, все выполняются нативно на Linux (через `posix_vmem`) и
кросс-компилируются через mingw (проверено — 4 бинарника собираются
чисто, `bred4_bench` на mingw пропускается отдельно, см. ниже).

CMake: `bred4_add_test(name extra_sources...)` — функция-хелпер,
регистрирует `add_executable` + `add_test`. Каждый `.c`-файл имеет
собственный `UTEST_MAIN()` (utest.h поддерживает мульти-файловые сьюты
через `UTEST_STATE()`, но здесь выбрана схема "один файл — один
бинарник" ради изоляции и понятного вывода `ctest`). Зависимости
минимальны на файл: `test_brd_gap` линкует только `brd_gap.c`,
`test_brd_history` — только `brd_history.c` (тип `BrdEol` берётся из
заголовка `brd_file.h`, без линковки `.c`).

### Найденные и исправленные баги

Первый реальный запуск тестов сразу окупился — три независимых находки,
ни одна не была бы поймана компиляцией:

1. **`ASSERT_NE(NULL, pool)` не компилируется** для `FloPool*` (opaque
   incomplete type) — `utest.h`'s `UTEST_AUTO` делает `typeof(x + 0)`,
   а арифметика на неполном типе — ошибка что для gcc, что для mingw
   g++. Заменено на `ASSERT_TRUE(pool != NULL)` (не делает
   typeof-арифметику).
2. **`ASSERT_STREQ` на `wchar_t*`** — молча компилируется (с
   предупреждением о несовместимых типах указателей), но `utest.h`'s
   `ASSERT_STREQ` — это `strcmp()`, не `wcscmp()`. На little-endian
   ASCII-символ в `wchar_t` (`L'a' = 0x00000061`) выглядит для `strcmp`
   как однобайтовая C-строка из-за нулевого старшего байта сразу после
   первого символа — сравнение реально проверяло только **первый
   символ**, а не всю строку. Все места с wide-строками переведены на
   явный `wcscmp()`/`wcsncmp()` внутри `ASSERT_TRUE`.
3. **`posix_vmem.c` без выравнивания страниц** — см. раздел выше,
   `commit()` падал на первом же нестраничном адресе.

Все 78 тестов дополнительно прогнаны под `valgrind --leak-check=full
--track-origins=yes`: **0 ошибок, 0 утечек**, все аллокации освобождены
(337 alloc/337 free только для `test_brd_doc`).

### Побочные находки (не связано с редактированием, но исправлено по пути)

- `bred4_bench` никогда не собирался — секция `Tests & Benchmarks` в
  `CMakeLists.txt` была ограничена `BRED4_TESTS AND WIN32`, а сам код
  бенчмарка имел независимо две проблемы: `ubench.h` использует голое
  `asm` (GNU-расширение, не ISO C17 — у проекта `CMAKE_C_EXTENSIONS
  OFF` глобально) и не хватало `-lm` для `sqrt` на Linux. Оба
  пофикшены точечно для таргета `bred4_bench` (`C_EXTENSIONS ON`,
  `target_link_libraries(... m)` при `NOT WIN32`).
- `ubench.h`'s таймер-бэкенд имеет ветки только под `_MSC_VER` /
  `__linux__` / `__APPLE__` — mingw (`__MINGW32__`) не попадает ни в
  одну, `QueryPerformanceCounter`/`LARGE_INTEGER` не резолвятся.
  Реальная Windows-сборка идёт через MSVC (там всё работает), поэтому
  `bred4_bench` на mingw просто пропускается с понятным сообщением —
  чинить сторонний vendored-заголовок ради dev-инструмента на
  промежуточном тулчейне не стоило времени.

---



Ниже — не спецификации, а фиксация ключевых развилок и взаимных зависимостей
для функций, которые пока не начаты. Цель: чтобы решения принимались осознанно,
когда до них дойдёт очередь, а не изобретались с нуля.

### 1. Word wrap

Сейчас длинная строка просто уходит за правый край (horizontal clipping,
скролла ещё нет). Word wrap заменяет это на перенос по словам/границам —
но тогда **номер строки документа ≠ номер видимой строки** (visual row).

Ключевая развилка — как `scroll_top` мапится в физическую строку:
- **Wrap-кэш**: массив точек переноса на каждую логическую строку,
  инвалидируется при правке этой строки, ресайзе окна, zoom (меняется
  `cell_w` → меняется где переносить). Нужен префиксный индекс
  (Fenwick tree / prefix sums по количеству visual-rows на строку) для
  seek за O(log n), иначе скролл к строке 500 000 станет O(n).
- Без кэша — full relayout на каждый скролл-тик. Неприемлемо для больших
  файлов.

**Взаимоисключение с long-line mode** (см. таблицу статуса, "Длинные
строки"): у минифицированного JSON в 10 МБ **одна** строка — word wrap на
неё means один logical line превращается в тысячи visual rows, что снова
требует построчного (а не по документу) кэша переносов. Обе стратегии
(h-scroll срез vs word-wrap) решают одну проблему по-разному; нужно
выбрать один режим на строку или на документ, не пытаться совместить.

### 2. Курсор за пределами строки (virtual space)

Разрешить `caret_col > line_length` — визуально каретка стоит правее
последнего символа. При вводе с такой позиции: либо дополняем строку
пробелами до `caret_col` (жёстко, VS Code-like), либо храним "virtual
column" отдельно от "real column" и материализуем пробелы только по
факту ввода.

Основной потребитель — **блочное выделение** (см. п.3): столбцовое
выделение по прямоугольнику неизбежно требует каретки правее конца
коротких строк в диапазоне.

### 3. Вертикальное (блочное) выделение

Текущая модель selection в `EditorView` — потоковая (`sel_row0/col0` →
`sel_row1/col1`, интерпретируется как непрерывный диапазон текста). Блочное
выделение — геометрически та же четвёрка чисел, но интерпретация другая:
для каждой строки в `[row0, row1]` выделены колонки `[col0, col1)`
**независимо от длины строки**. Нужен:
- `selection_mode` enum (`STREAM` / `BLOCK`) в `EditorView`.
- Клиппинг per-row в рендере (пасс 4) — сейчас предполагает одна
  непрерывная область, блочный режим рисует прямоугольник одинаковой
  ширины на каждой строке.
- Правки поверх блочного выделения (ввод символа → вставляется в каждую
  строку диапазона) — это **N отдельных вызовов** `brd_doc_insert_char`,
  которые должны отменяться одним Ctrl+Z. `brd_history_begin_group()`/
  `end_group()` для этого уже есть (реализовано вместе с потоковым
  Selection — см. раздел «Selection» выше, `BrdUndoOp.group_start` +
  `brd_doc_undo`/`redo`'s `out_more`) — здесь просто оборачивать N
  вызовов `insert_char` в `brd_doc_begin_group()`/`end_group()`, ничего
  нового в `BrdHistory` изобретать не придётся.

**Несовместимо с word wrap** (см. п.1): при переносе строк "колонка N"
перестаёт быть вертикально выровненной на экране (visual column ≠
logical column). Практический выход — блочное выделение работает только
в логических координатах и **отключается визуально** (или прячется из
меню) пока активен word wrap для соответствующей строки.

### 4. Поиск и замена

Поиск (v1) — линейный проход по `brd_doc_get_line` для всех строк,
регистронезависимость и "целое слово" как флаги. Инкрементальная
подсветка результатов по мере ввода — уже второй шаг, не обязателен для
v1 (найти/подсветить по Enter).

**Замена — существенно сложнее**, чем кажется:
- Замена может **схлопывать строки** (замена `"\r\n"` на `""` — это
  merge двух строк) или **разбивать** (замена `""` на `"\r\n"` — split).
  Это **прямая зависимость** от ещё не реализованных Backspace/Delete
  merge (TODO #2 в приоритетах) и Enter/line-split (TODO #1). Search &
  Replace не должен начинаться раньше, чем эти два TODO закрыты —
  иначе придётся реализовывать merge/split дважды.
- "Replace All" по всему документу — потенциально сотни правок за одну
  операцию, обязаны отменяться **одним** Ctrl+Z — `brd_history_begin_group()`/
  `end_group()` уже реализован (см. «Selection» выше), просто оборачивать
  весь цикл замен в одну пару вызовов.
- EOL при замене подчиняется тем же правилам, что paste (см. раздел
  "EOL в clipboard" выше): не смешанный файл → `paste_eol`; mixed EOL
  файл → не трогаем существующие терминаторы вне зоны замены.

### 5. Подсветка синтаксиса

Большая тема, здесь только форма, не содержание.

**Модель данных**: цвета — это view-слой, не должны жить в `BrdLine`
(это модель документа). Нужна параллельная структура: на каждую видимую
строку — список `(start_col, len, token_type)`, вычисляемый лексером,
кэшируемый отдельно от gap buffer.

**Инкрементальность обязательна**: полный релекс всего файла на каждое
нажатие клавиши неприемлем для файлов от сотен KB. Стандартный паттерн
(CodeMirror/Ace `mode`): лексер — конечный автомат с `(start_state) →
tokens[] → (end_state)`; при правке строки релексим только её, и если
`end_state` изменился — продолжаем вниз по документу, пока `end_state`
на очередной строке не совпадёт со старым (тогда ниже можно не трогать).
Актуально для C-style block comments `/* … */`, растянутых строк и т.п.

**Рендер per-token цвета** — сейчас пасс 5 рисует всю строку одним
`DrawTextLayout` с одной кистью (`brush_fg`). Правильный DirectWrite-путь
для многоцветного текста **внутри одного layout** (одна операция
shaping, не N отдельных вызовов на токен) — `IDWriteTextLayout::
SetDrawingEffect(range, brush)` per диапазон + кастомный
`IDWriteTextRenderer`, который в `DrawGlyphRun` достаёт effect-брэш и
рисует им. Кастомный `TextRenderer` — это COM-объект, реализуется в
`win_d2d_wrap.cpp` (единственный C++/COM файл проекта, см. раздел выше),
экспортируется наружу как ещё один `brd_dw_*` вызов, принимающий layout +
массив спанов.

Лексеры — per-language простые regex/state-machine (не full parser).
Приоритет языков определится по факту использования (C/C#/PHP исходя из
контекста Bred4-проектов).

### 6. Emoji / широкие кластеры — advance fallback-шрифта ≠ N×cell_w («таблицы плывут»)

**Симптом**: строки с эмодзи (и потенциально CJK) визуально шире/уже, чем
`N × cell_w` — колонки в моноширинных таблицах после такого кластера
расходятся между строками. Отличается от уже пофикшенного бага с табами
(там DirectWrite использовал свой tab-stop) — здесь layout корректен, просто
fallback-шрифт (Segoe UI Emoji и т.п.) не гарантирует, что advance его
глифов кратен `cell_w`, а наша модель "1 кластер = N ячеек" (частично уже
есть для RI-пар — `merge_regional_indicator_pairs`, но там мерджатся только
границы, не width) этого не предполагает.

**Рассмотренный и отклонённый вариант** — кастомный `IDWriteTextRenderer::
DrawGlyphRun`, переписывающий `glyphAdvances[i] = 2×W_mono` "на лету": не
работает по тайминг-причине. `IDWriteTextLayout::Draw()` вычисляет
`baselineOriginX` каждого glyph run'а **до** того, как начинает вызывать
рендерер — позиция run'а это результат layout-прохода на этапе
измерения/шейпинга, а не `Draw()`. Переписывание `glyphAdvances` внутри
`DrawGlyphRun` меняет только раздвижку глифов **внутри уже нарисованного
run'а** (у эмодзи run почти всегда один глиф — раздвигать нечего), но НЕ
двигает `baselineOriginX` следующего run'а, который DirectWrite уже
вычислил по исходному узкому advance. Итог буквальной реализации — либо
никакого видимого эффекта, либо (если центрировать offset) **нахлёст**:
эмодзи "растягивается" на старом месте, а следующий символ рисуется как
раньше, вплотную к старой узкой границе. Баг с "плывущими таблицами" не
решается — hit-test/курсор/клик всё равно читают `cache_spans`, которые
эта правка никак не трогает.

Единственный уровень DirectWrite, который **реально** резервирует
фиксированную ширину так, чтобы последующий layout её учёл —
`IDWriteInlineObject` (`SetInlineObject(range)` + `GetMetrics()`,
участвующая в построении layout, в отличие от `DrawGlyphRun`). Но нам эта
тяжёлая COM-обвязка (`GetOverhangMetrics`, `GetBreakConditionBefore/After`)
не нужна — у нас уже своя система координат (`cache_spans`/`col_to_x`),
не доверяющая внутреннему позиционированию `IDWriteTextLayout` (см.
разделы выше про `GetClusterMetrics`/fast-slow path).

**План** — расширение уже существующего механизма кэша кластеров, а не
новый COM-объект:

1. **Классификация "широких" кластеров по измеренной ширине**, не по
   шрифту (`IDWriteFontFace == Segoe UI Emoji`, как предлагалось изначально)
   — font fallback может отличаться между версиями Windows/локалями, а по
   ширине (`cells = max(1, round(cm.width / cell_w))`) классификация
   работает одинаково для эмодзи, CJK и любых будущих fallback-сюрпризов.
   RI-пары после существующего мерджа проходят ту же классификацию.
2. **`cache_spans` хранит coerced-ширину**: `span.width = cells * cell_w`,
   `left` — накопительная сумма coerced-ширин, не сырых `cm.width`. Чинит
   курсор/клик/selection/cross одним изменением — они уже все читают
   только `cache_spans`.
3. **Рендер (pass 5) для slow path — сегментами**, не одним `DrawTextLayout`
   на строку: подряд идущие "простые" кластеры — один вызов на сегмент
   (дёшево, это большинство текста); каждый широкий кластер — отдельный
   маленький `IDWriteTextLayout` на его текст, рисуется в
   `x = accumulated_cell_x + (cells*cell_w − natural_width)/2`
   (центрирование, **без `SetTransform`** — тот же принцип, что и в разделе
   Zoom: масштабирование после layout размывает ClearType).
   `accumulated_cell_x` — тот же coerced-накопитель, что и в `cache_spans`
   (п.2) — рендер и курсор используют одну арифметику, разъехаться не
   могут по построению.
4. Стоимость — только slow path (уже гейтится `line_is_simple`), и только
   строки с реально широкими кластерами.

**Открытый вопрос**: возможно, CJK уже "случайно" рисуется терпимо (реальный
CJK-шрифт может быть спроектирован ровно под 2× mono-ширину). Стоит сначала
залогировать реальные `cm.width` для CJK/эмодзи из `tests/assets/foo.txt` —
тем же эмпирическим методом, каким нашли баг с RI-парами — прежде чем
чинить оба случая одним патчем: порог округления может понадобиться разный.
