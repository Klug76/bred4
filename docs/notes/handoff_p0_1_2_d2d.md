# Handoff: следующая задача — P0 1.2 (D2D device-loss)

> Статус: **закрыто 2026-10-30** — см. запись в `memo.md`; приёмка §4 выполнена
> (ctest 29/29, классификатор покрыт тестом, аудит исправлен). Ниже — снимок
> состояния до работы; очередь следующих задач — §5.

Дата: 2026-10-30. Предыдущая задача: 1.1 (wrap double free) закрыта.
Код приложения не менялся в этой задаче; создаётся только handoff.

## 1. Текущее состояние

- **1.1 сделана.** В `src/core/brd_wrap.c` очищается хвостовой слот `breaks` при
  удалении строки; `block_breaks_free()` освобождает только слоты `< count`.
  Добавлены три теста в `tests/test_brd_wrap.c`.
- **Проверки:** Debug-сборка чистая; `test_brd_wrap` — 26/26; полный `ctest -j1` —
  29/29, 53.89 s. Отдельно `test_edit_win32` 111/111, `test_monkey_split` 1/1.
- **Изменённые файлы 1.1:** `src/core/brd_wrap.c`, `tests/test_brd_wrap.c`,
  `memo.md`. SVN не трогался, коммитов нет.
- **Аудит:** `docs/notes/audit_2026-10-30.md` содержит устаревший пункт P0 2.2
  про `D2DERR_RECREATE_TARGET` (см. §2); его нужно исправить в рамках 1.2.
- **Правила:** `bred4.exe` не запускать без явного разрешения автора; только
  тестовые exe. Сборка — `build.bat Debug` из корня. Полный ctest — ручной гейт,
  лучше `-j1` (параллельный прогон с ручными тестами давал флейк окна/фокуса).

## 2. Установленные факты по D2D (не перепроверять с нуля)

**Хардкод в `win_d2d_wrap.h:28-30` — мёртвый fallback.**

```c
#ifndef D2DERR_RECREATE_TARGET
#define D2DERR_RECREATE_TARGET ((HRESULT)0x88990001L)
#endif
```

- `win_d2d_wrap.h:4` включает `<windows.h>`;
  `windows.h:176` → `<winbase.h>`; `winbase.h:8181` → `<winerror.h>`
  (безусловно, вне `WIN32_LEAN_AND_MEAN`).
- `winerror.h:59996` определяет `D2DERR_RECREATE_TARGET = 0x8899000C`.
  `0x88990001` — это `D2DERR_WRONG_STATE` (`winerror.h:59897`).
- Поэтому `#ifndef` всегда пропускается, и `win_edit_renderer_d2d.c:1117`
  сравнивает с **правильным** SDK-значением `0x8899000C`. Это подтверждено
  препроцессингом и дизассемблером существующего `.obj` (cmp ..., 8899000Ch).
- `d2derr.h` **не является** источником этой константы: он определяет только
  `D2DERR_UNSUPPORTED_PIXEL_FORMAT`, `D2DERR_INSUFFICIENT_BUFFER`,
  `D2DERR_FILE_NOT_FOUND` и говорит, что D2D-коды живут в `winerror.h`.
  Поэтому «включить d2derr.h» — не решение.

**Реальные дефекты рядом:**

1. В C-заголовке остался неверный, хотя и мёртвый, литерал; при смене include-порядка
   или выносе заголовка он станет активным. Его нужно удалить, а знание SDK-кода
   держать в C++ TU.
2. После `release_device_resources(r)` (`win_edit_renderer_d2d.c:1118`) нет
   `InvalidateRect`: даже при корректном распознавании device-loss панель ждёт
   случайной перерисовки. `d2d_draw` умеет лениво пересоздать target
   (`:1130-1134`), но нужен явный invalidate.
3. Прочие `FAILED(hr)` от `EndDraw` молча игнорируются; нет диагностики.

## 3. Задача 1.2 — шаги

### 3.1. Убрать хардкод

- Удалить `#ifndef ... 0x88990001` из `src/wrap/win_d2d_wrap.h`.
- Не добавлять `winerror.h`/`d2derr.h` в C-заголовок ради константы.

### 3.2. Классификация device-loss в C++ TU

- В `src/wrap/win_d2d_wrap.h` объявить C-функцию без `bool` (чтобы не зависеть от
  include-order `stdbool.h`):
  `int brd_d2d_hresult_is_recreate(HRESULT hr);`
- В `src/wrap/win_d2d_wrap.cpp` реализовать:
  - сравнение с `D2DERR_RECREATE_TARGET` (доступна через `d2d1.h`/`windows.h`);
  - `static_assert(D2DERR_RECREATE_TARGET == 0x8899000CL, "...");` — ловит
    несовпадение SDK;
  - возврат 1/0.
- `brd_d2d_target_end_draw` (`win_d2d_wrap.cpp:898-902`) не менять по сигнатуре;
  классификатор — отдельная функция. Все шесть целей, компилирующих
  `win_d2d_wrap.cpp`, получат символ автоматически.

### 3.3. Renderer

- В `src/render/win_edit_renderer_d2d.c:1116-1118`:
  ```c
  HRESULT hr = brd_d2d_target_end_draw(r->rt);
  if (FAILED(hr)) {
      if (brd_d2d_hresult_is_recreate(hr)) {
          release_device_resources(r);
          InvalidateRect(r->hwnd, NULL, FALSE);
      } else {
          win_log(WIN_LOG_ERROR, "EndDraw failed: 0x%08lX", ...);
      }
  }
  ```
- Проверить, что `InvalidateRect` не вызывает рекурсию: paint просто вернётся,
  следующий кадр пересоздаст target через `d2d_draw`.
- При желании проверить `brd_d2d_target_begin_draw`/`resize` HRESULT, но это уже
  не обязательная часть 1.2.

### 3.4. Тест

- Добавить unit-тест классификатора: `0x8899000C` → true;
  `0x88990001`, `S_OK`, `E_POINTER` → false.
- Куда: `tests/test_render_win32.c` (уже линкует `win_d2d_wrap.cpp`) или отдельная
  маленькая цель, если не хочется тянуть renderer. Достаточно `#include
  "wrap/win_d2d_wrap.h"` и `UTEST`.
- Настоящую потерю устройства в CI не эмулировать; классификатор + static_assert
  покрывают константу, остальное — code review.
- Проверить grep: `0x88990001` в `src/` отсутствует.

### 3.5. Документация

- Исправить `docs/notes/audit_2026-10-30.md`:
  - P0 2.2 переклассифицировать: «мёртвый неверный fallback + нет
    InvalidateRect/диагностики», а не «активный неверный HRESULT»;
  - поправить summary/приложение, где утверждается, что device-loss не работает
    из-за константы.
- В `memo.md` добавить короткую запись об уточнении (лог хронологический; старую
  запись не переписывать). После 1.2 записать фактические тесты/сборку.

## 4. Проверка

```
cd E:/cpp/work/bred4
MSYS_NO_PATHCONV=1 cmd /c build.bat Debug
```

Полный ctest (из `build/`):

```
"C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/ctest.exe" --output-on-failure -j1
```

Целевые: `test_render_win32`, `test_edit_win32`, при изменении общего wrapper —
`test_edit_matrix_win32`, `test_monkey_win32`, `test_monkey_split_win32`.
Ожидание: 29/29 (плюс новый тест-кейс, не новая цель), `/W4` без новых
предупреждений.

**Приёмка 1.2:**

- в `src/` нет литерала `0x88990001`;
- `brd_d2d_hresult_is_recreate` использует SDK-макрос и покрыт тестом;
- после device-loss вызывается `InvalidateRect`;
- прочие ошибки `EndDraw` логируются;
- ctest 29/29, Debug-сборка чистая;
- аудит/memo исправлены.

## 5. После 1.2 — очередь P0

Порядок из плана, если не изменится:

1. **1.5 Empty paste undo barrier** — самый маленький фикс; platform early return +
   core no-op; тесты undo с выделением и без.
2. **1.3 Recovery fan-out** — вынести цикл в тестируемую функцию, break на ошибке
   spawn, не терять `.brd`; тест с fake-spawn.
3. **1.4 Atomic save** — temp + `ReplaceFileW` (сохраняет named streams, включая
   MOTW); hardlinks через fallback на in-place; тест ADS/MOTW.
4. **1.6 Pool guard** — 512 МБ не менять; preflight по `line_count` и `flo_avail`,
   отказ с сообщением вместо `abort`.

**Вне этого захода:** объединение `DocMeta`/`BrdFile`/`BrdDoc` — следующая отдельная
задача по решению автора; P1-систематика OOM/history — после P0.

## 6. Полезные ссылки

- План: `docs/notes/audit_2026-10-30.md` (P0 1.2) — с поправкой из §2.
- Аудит: `docs/notes/audit_2026-10-30.md`.
- Предыдущий handoff M6: `docs/notes/handoff_m6_wrap.md`.
- Лог: `memo.md` (последняя запись — 1.1; перед 1.2 добавить запись о начале).
