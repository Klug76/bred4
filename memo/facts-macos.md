# Факты: macOS (bred4)

Новый доп-target: на не-Windows хосте собирается только ядро (портативный
C17) и портативные тесты; GUI остаётся Win32-слоем.

## Сборка и тесты

```sh
cmake -G Ninja -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure
```

- Платформенный слой (`src/platform/win32`, приложение `bred4`, edit/render,
  clipboard и recovery-тесты) включается только при `WIN32`.
- `VMEM_SRC` на не-Windows — `tests/posix_vmem.c` (mmap/mprotect/madvise).
- Страница пула `FLO_PAGE_SIZE` привязана к ОС: 16 КиБ на Apple Silicon
  (`__APPLE__ && __aarch64__`), иначе 4 КиБ — guard-страницы и decommit-единицы
  не должны делить страницу с живыми данными.
- `test_render_glyphs` — чистый C с core-заголовками, собирается и на macOS;
  policy-тесты (`core_pure`, `fs_policy`, `test_hermetic`) сканируют исходники
  и ОС-независимы.
- Флаги `/W4 /utf-8 /WX` и MSVC-runtime — только MSVC; на clang/gcc включены
  `-Wall -Wextra` без `-Werror` (включать после чистки предупреждений).
- CI: `.github/workflows/macos-core.yml` — macos-latest, Debug, ctest без perf.
- `-Werror` включён для своего кода: `bred4_warnings_as_errors` добавляет `-Werror` для не-MSVC (MSVC уже имел `/WX`); вендорный `ubench.h` (bench-цели) от проверок освобождён, как и раньше.

- **Флейк параллельной Swift-сборки:** при одновременной линковке нескольких Swift-таргетов swiftc 6.0.2 периодически падает `error: cannotResolveTempPath(<target>-1.swiftmodule)` (весь модуль компилируется в link-команде). Линковка Swift-таргетов сериализована Ninja-пулом `bred4_swift_link=1` (`JOB_POOLS` + `JOB_POOL_LINK`), но флейк изредка повторяется — тогда `cmake --build build -j 1`. После сбоя залежавшийся `build/CMakeFiles/<target>.dir/Debug/<target>.priors` ломает инкрементальную сборку того же таргета (удалить этот файл и собрать заново).

## Инструменты и окружение машины

- **Serena MCP** (глобально, user scope): uv 0.13.9 → `~/.local/bin/uv|uvx`, Serena 2.1.0 → `/Users/gladiator/.local/bin/serena` (`serena-hooks` рядом). PATH на `~/.local/bin` подключён через `~/.zshrc:6` → `. "$HOME/.local/bin/env"`; сессия терминала, открытая до правки, файл не видит — `source ~/.zshrc` или новая вкладка. Конфиг ZCode MCP: `~/.zcode/cli/config.json` → `mcp.servers.serena` (stdio, `--context=zcode --project-from-cwd`, timeout 60s). Конфиг Serena: `~/.serena/serena_config.yml` (web-дэшборд отключён: `web_dashboard: false`). Статус сервера: Settings → MCP в ZCode; после правки конфига — перезапуск сессии. Для bred4 `.serena/project.yml` нет — проект активировать из чата (`activate_project`); clangd: `/usr/bin/clangd` есть, LSP-бэкенд для C++ готов.

- **Computer Use (mac, приёмка GUI):** CUA не привязывается к консольному исполняемому файлу без bundle id — AX-дерево читается, но `typeText`/`click` отказывают, window-capture пуст (`has_image: false`). Обход: минимальный .app в temp-каталоге (`Info.plist` с `CFBundleIdentifier` и `CFBundleExecutable`, копия бинаря в `Contents/MacOS`, `open -n App.app --args <file>`). На этой машине CUA-ограничения: модификаторные аккорды доходят без модификатора (`cmd+z` печатает `z`), координатные клики смещены на origin окна (локальные координаты отрицательные → попадание в (0,0)); AX-клики по пунктам меню ненадёжны (пункт может не сработать, enabled-состояние в дереве бывает устаревшим). Для приёмки годятся печать/стрелки/Home/End/Backspace; действия меню проверять временной debug-клавишей без модификаторов (так проверены undo/redo). Снимки: `screencapture -x -R x,y,w,h` (полный экран и `-l <window_id>` падают, регион работает); снимок CUA для bundled-приложения — обычный.

- **Serena и CRLF:** правка файла с CRLF-окончаниями (в репо это `CMakeLists.txt`) через Serena `replace_content` перезаписывает его целиком в LF — `git diff` показывает весь файл. После правки проверить `git diff --numstat`; вернуть окончания: `perl -pi -e 's/\r?\n/\r\n/' CMakeLists.txt`.

- **Karabiner-Elements 16.3.0** (установлен и работает): переключение EN/RU по Ctrl+Shift — правило (8 манипуляторов, `select_input_source` по `input_source_id`) вживлено в `~/.config/karabiner/karabiner.json`; копия для GUI-импорта: `assets/complex_modifications/ctrl-shift-layout.json`. Нюанс: срабатывает при отпускании второй нажатой клавиши первой. Диагностика: `/var/log/karabiner/core_service.log`, CLI `/Library/Application Support/org.pqrs/Karabiner-Elements/bin/karabiner_cli` (`--list-connected-devices`, `--lint-complex-modifications`). Имена клавиш Karabiner: пробел = `spacebar`.

- **CMake 4.5.0**: официальный universal-бинарь в `~/.local/opt/CMake.app` (релизный tar.gz в `~/.zcode/tmp/cmake-dl/`, SHA-256 сверен с `cmake-4.5.0-SHA-256.txt`), симлинки `cmake` и `ctest` → `~/.local/bin`; рядом `ninja` 1.13.2 (релизный zip ninja-build, официальных checksums у релиза нет — HTTPS GitHub + смоук-запуск). brew не использован (macOS 14 без бутылок → сборка из исходников). В неинтерактивных shell агента — полный путь. Mac-сборка ядра и Swift-таргеты — только генератором Ninja.

- **Swift-тулчейн**: полный **Xcode 16.1** уже установлен (`xcode-select` → `/Applications/Xcode.app`, macOS SDK на месте); Swift **6.0.2** (swiftc из CLT, target `arm64-apple-macosx14.0`). Ночная установка Xcode не требуется.

- **gh (GitHub CLI) 2.104.0**: бинарный install в `~/.local/bin/gh` (brew не использован — на macOS 14 без бутылок тянет сборку из исходников, прецедент uv; релизный zip в `~/.zcode/tmp/gh-dl/`, SHA-256 сверен с официальными checksums). Авторизован: аккаунт Klug76, HTTPS, токен в keyring (scopes: repo, workflow, gist, read:org). В интерактивном терминале — `gh`; в неинтерактивных shell агента — полный путь.

- **Свежее переклонирование в занятый каталог**: `git clone` требует пустой каталог — вынести в `~/.zcode/tmp/bred4-keep/` незакоммиченное, при необходимости очистить каталог, клонировать, вернуть. Для уже склонированного репо вместо переклонирования: `git fetch` + `git reset --hard origin/main` + `git clean -fd` (сносит незакоммиченное — осторожно). Корневой `memo.md` версионируется — при очистке не удалять, вернётся с клоном.

- **Git-процесс (пожелание пользователя):** коммиты пушить в origin сразу после создания, в ответах не предлагать и не обсуждать push; сообщения коммитов — на английском (AGENTS.md). Identity: `user.name` = `user.email` = `oleg.bulychov@gmail.com` (глобально на Mac — как в истории репо с Windows).

- **macOS GUI (M9, линия возобновлена):** заморозка из `handoff_state_2026-11-18.md` снята решением автора 18.11 (Mac-сессия). Стек: Swift + AppKit + CoreText (выбор автора; ObjC/SwiftUI/сторонние тулкиты отвергнуты — мотивация в плане). План — `docs/notes/plan_macos_ui_2026-11-18.md` (карта соответствия Win32→macOS, рецепт CoreText-рендера, этапы M9.0–M9.8, риски). Правила линии: весь mac-код только в `src/platform/mac/`, Windows-файлы не трогать, рендер без C-vtable.

- **M9.0.1 — Swift-проводка (выполнено 18.11):** паттерн подтверждён спайком `~/Documents/work/cpp/bred4-spike/` (вне репо, пробные проекты — отдельный каталог уровнем выше): Swift находит `module.modulemap` в `-I` путях, CMake сам транслирует `target_include_directories` в Swift-INCLUDES; AppKit линкуется из консольного таргета. В репо: `enable_language(Swift)` строго при `APPLE AND CMAKE_GENERATOR STREQUAL Ninja` (`BRED4_MAC_SWIFT`); мост `src/platform/mac/bridging/` (module `Bred4Core`, umbrella `bred4core.h`); смок `bred4_mac_smoke`; в ctest не включён. Грабль: глобальные `-Wall -Wextra` CMake протягивал в swiftc — ограничены `$<COMPILE_LANGUAGE:C>`. CI `macos-core` переведён на `-G Ninja`. Локальный `build/` пересоздан под Ninja.

- **M9.3 — файловый контур (выполнено 18.11):** `MacSession` (`src/platform/mac/app/MacSession.swift`) — владелец `pool → file → doc`, пути, кодировки/BOM/EOL; `EditView` заимствует сессию (`attach`/`detachSession`), `AppController` владеет сессией, меню и диалогами. File-меню: New ⌘N, Open… ⌘O, Open Recent ▸, Save ⌘S, Save As… ⇧⌘S, Close ⌘W; панели — `NSOpenPanel`/`NSSavePanel.runModal`, dirty-флоу — `windowShouldClose`/`applicationShouldTerminate` (Save/Cancel/Don’t Save, `closeConfirmed` от двойного вопроса). Сохранение: `brd_doc_serialize` с кодировкой и BOM файла, `BRD_EOL_NONE` (EOL как есть), `Data.write(.atomic)`, статистика замен — алертом; Save As кодировку не меняет. Заголовок — имя файла/Untitled, `representedURL`, `isDocumentEdited`. MRU — `MruStore` (`~/Library/Application Support/Bred4/mru.ini`, `brd_mru_*`, Open Recent + Clear Menu, touch на open/save). `fs_policy_mac` (`tests/check_fs_policy_mac.cmake`): чтение — только `DocLoader.swift`, запись — `MacSession.swift`, панели — только `AppController.swift`, app state — `MruStore.swift`.

- **M9.2 — каркас правки (выполнено 18.11):** состояние правки — core `BrdView` (каретка/нормализованное stream-выделение/скролл) + Swift `EditState` (`src/platform/mac/edit/EditState.swift`: якоря выделения, goal-колонка в клетках, dirty, undo-снапшоты); пиксельная раскладка — `EditGeometry.swift` (поля 4 px слева / 3 px сверху как PAD_* в D2D, hit-test, rect'ы каретки/выделения, поля прокрутки 3 строки / 4 клетки). `EditView` — AppKit-шелл: first responder, `keyDown` (стрелки/Cmd/Option, Cmd+Z, Cmd+A, Backspace/Delete/Enter/Tab), мышь (клик → клетка, Shift+клик, drag), таймеры мигания 500 мс и undo-seal 1.5 с. Ввод — `brd_doc_insert_external_bytes`; Backspace/Delete — шаг по кластерам (`brd_doc_col_step`); undo/redo восстанавливает выделение через `BrdOpSelSnap` (ручная LE-упаковка 52 байт). Поля — статические `GridMetrics.padLeftPx/padTopPx`, единый источник для painter'а и hit-test. Меню: AppKit-меню строится кодом (Quit + Edit с Undo/Redo/Select All через responder chain, `NSMenuItemValidation` по `canUndo`/`canRedo`); основные биндинги Cmd+Z/Shift+Cmd+Z/Cmd+A, Windows-алиасы Ctrl+Z/Ctrl+Shift+Z/Ctrl+Y в `keyDown`; буквы сочетаний ищутся по produced character с fallback на ANSI-код клавиши для нелатинских раскладок, Cmd/Ctrl-аккорд в ввод символа не проваливается. Тест `test_edit_mac` (37-й в ctest, headless) + пиксельная проверка overlay в `test_render_mac`. План — `docs/notes/plan_macos_m9_2_2026-11-18.md`.

- **M9.1 — walk skeleton (выполнено 18.11):** раскладка mac-исходников: `src/platform/mac/{app,edit,render,io}/` + `bridging/` + `smoke/`; mac-тесты — в общем `tests/` как Swift-файлы (`mac_harness.swift` мини-харнесс + `test_render_mac.swift` через `@main`), CMake-хелпер `bred4_add_test_mac` (Swift-исходники рендера компилируются в тестовый таргет отдельно — Swift-таргеты не делятся типами). Таргеты: `bred4_mac` (окно+рендер файла из argv[1]), `test_render_mac` (36-й тест в ctest, headless-безопасен — без NSApplication). Рендер: `GridMetrics` (Menlo 13, cell_w = 12×'M'/12, снап 1/3 px), `RowSource` (brd_grid_ensure_map → brd_grid_slice → win_edit_glyphs_build, буферы с capacity-retry), `RowPainter` (один CTLine на слайс, позиции глифов из карты кластеров, отрисовка `CTFontDrawGlyphs` per-run), `DocLoader` (последовательность win_doc_build_from_mem). PNG-дамп: `BRED4_MAC_PNG=<path> build/test_render_mac` (offscreen CGContext). Проверено PNG: кириллица, CJK, цветные emoji, таб-стопы на сетке.

- **Swift↔C импорт (факты для всей линии M9):** opaque typedef (`FloPool`) НЕ импортируется как тип — в Swift это `OpaquePointer` (функции принимают/возвращают его); `BrdDoc`/`BrdFile` (определённые структуры) импортируются нормальными типами. Кейсы C-enum (`BrdEncHint`) импортируются как **глобальные константы** (`BRD_HINT_NONE`), не члены типа. Expression-макросы (`BRD_MAX_FILE_SIZE`, `BRD_DETECT_SLICE`) не импортируются — дублируются Swift-константами. `CTRunGetFont` не экспортирован — шрифт рана брать из `CTRunGetAttributes` → `kCTFontAttributeName`. `CGContextShowGlyphs` рисует CGFont в em-юнитах (размер CTFont игнорирует) — для ручного позиционирования использовать `CTFontDrawGlyphs`. Владение `raw_buf` в `brd_file_from_mem*`: буфер принадлежит файлу и на успехе, и на отказе (внутри `file_from_decoded`); `free` на отказе = double free. Хвостовой EOL файла даёт trailing empty line (test_brd_doc.c:537). `max_cells` после `brd_cells_max_prime` — верхняя оценка (байты+slack), точная приходит фоновым сканом.

