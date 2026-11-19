# Handoff: macOS M9.8 закрыт, M9.9 backlog-полировка — 19.11.2026

Закрывающий снимок mac-линии: M9.8 выполнен полностью (bundle,
иконка, native-меню, перф-гейты, tag-сборка) плюс внеплановый фикс
cell-first каретки; поверх — первый срез backlog-полировки M9.9.
Windows-файлы не трогались; общий `PLAN.md` не менялся (в нём нет
mac-раздела — мастер-план линии живёт в `plan_macos_ui_2026-11-18.md`).

## 1. Что готово

- **M9.8, срез 1 — bundle** (`plan_macos_m9_8_2026-11-19.md`):
  `MACOSX_BUNDLE` → `build/bred4.app`, свой `Info.plist.in`
  (`com.bred4.app`, 0.1.0/1, min macOS 14.0, HiDPI), иконка
  `res/bred4_1024.png`/`res/bred4.icns` из `tools/make_icon_mac.swift`,
  native app-меню (About, Settings…, Services, Hide, Quit), меню Tools
  расформировано.
- **M9.8, срез 2 — перф и release** (`plan_macos_m9_8b`):
  `test_perf_mac` + `test_perf_mac_strict` (h/v-scroll, ввод,
  paste/undo, lex-скан; `BRED4_STRICT_TIMING`), версия из
  `BRED4_APP_VERSION`/`BRED4_APP_BUILD`, workflow
  `.github/workflows/macos-release.yml` (теги `v*`/вручную, Release,
  zip `.app`, upload-artifact).
- **Cell-first фикс** (`plan_macos_caret_unknown_cells`): отказ
  line-map больше не трактуется как EOL; `brd_grid_col_of_cell` без
  unbounded-счёта, `colOfCell` optional, `setCaretCell` не двигает
  каретку при неизвестном счёте.
- **M9.9 — backlog-полировка** (`plan_macos_m9_9`):
  - File → Close по responder chain: `⌘W` закрывает Settings/панель,
    окно документа остаётся;
  - Save As: popup кодировок (`brd_enc_list`) и BOM; UTF-16
    принудительно с BOM, legacy-кодировки без; `MacSession.save`
    принимает override и усыновляет метаданные;
  - autoscroll при протяжке мышью: таймер 0.05 с, вертикально и
    горизонтально, выделение/BLOCK тянется за край viewport; тестовые
    швы `debugAutoscrollStep`/`debugEndDrag`.

## 2. Проверка

- Debug: `cmake --build build --parallel`, `ctest -LE perf` — **44/44**;
  `ctest -L perf` — strict perf зелёный (1.5 с).
- Release: отдельный `build-release`, сборка 334 шага без
  предупреждений, `ctest -LE perf` — 44/44, strict perf 0.45 с;
  каталог удалён.
- Новые тесты: `test_session_mac` (UTF-16 BOM round-trip, cp1251
  байты, усыновление кодировки/BOM/path), `test_view_mac`
  (autoscroll: viewport двигается, выделение растягивается, внутри
  области скролла нет).
- GUI-приёмка 19.11 (по разрешению автора, `sample_lang.json`):
  Settings открывается, `File → Close` при ключевом Settings закрывает
  его, документ остаётся; Save As показывает Encoding (UTF-8) и
  Write BOM; autoscroll живьём не подтверждён — CUA-драг короче тика
  таймера, поведение покрыто headless-тестом. Приложение закрыто через
  Quit, PID не остался.

## 3. Инварианты

- Тесты без окон и без системного clipboard; autoscroll в тестах
  идёт явным seam'ом, реальные таймеры не крутятся.
- Save As меняет кодировку только по явному выбору; после записи
  сессия живёт с новой кодировкой/BOM, язык пересчитывается.
- `⌘W` — native responder chain; dirty-флоу документа остаётся в
  `windowShouldClose`.
- Cell-first при неизвестном счёте клеток: не EOL, а byteCol/окно/отказ.

## 4. Точки в дереве

- `src/platform/mac/app/AppController.swift` — Close через
  `performClose:`, аксессуар Save As, `write(...encoding:bom:)`.
- `src/platform/mac/app/MacSession.swift` — save с override и
  усыновлением метаданных.
- `src/platform/mac/edit/EditView.swift` — drag autoscroll,
  `mouseUp`, `stopAutoscroll`, `autoscrollStep`.
- `src/platform/mac/edit/EditView+Debug.swift` —
  `debugAutoscrollStep`/`debugEndDrag`.
- `tests/test_session_mac.swift`, `tests/test_view_mac.swift`.
- `src/core/brd_grid.c/.h` — контракт `UINT32_MAX` и bounded
  cell-of-column (из фикса cell-first).

## 5. Что осталось

1. **IME:** отмена состава оставляет нетто-нулевую undo-запись;
   `replacementRange`/autocorrect вне состава; подсветка клаузул;
   живьём не проверены dead keys/IME (на машине нет IME/раскладки с
   dead keys).
2. **Backlog:** per-type diag tips; split с одним range пиннинга
   tier-A; autoscroll живьём (нужен удерживаемый drag); live-проверка
   `⌃`+колесо и overwrite-paste на CJK/эмодзи.
3. **`lineCells`** сохраняет unbounded fallback для edit-путей
   (clipboard/axis/history); навигация его не использует.
4. **Win32 cell-first fallback** (`set_caret_cell`) — пункт
   Windows-линии, не менялся.
5. **Release workflow** ни разу не запускался удалённо; проверить
   `workflow_dispatch` или тегом, когда будет решение о релизе.
6. **CI:** push/PR-триггеры `macos-core` по-прежнему отключены;
   Windows `release.yml` — только теги.

## 6. Верификация

```sh
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure --no-tests=error
ctest --test-dir build -L perf --repeat until-pass:3 --output-on-failure
```

Полные пути: `/Users/gladiator/.local/bin/cmake`, `ninja`.

## 7. Git

Ветка `main`, дерево чистое после docs-коммита с этим снимком; тегов
нет.
