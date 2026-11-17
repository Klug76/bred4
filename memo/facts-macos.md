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

## Инструменты и окружение машины

- **Serena MCP** (глобально, user scope): uv 0.13.9 → `~/.local/bin/uv|uvx`, Serena 2.1.0 → `/Users/gladiator/.local/bin/serena` (`serena-hooks` рядом). PATH на `~/.local/bin` подключён через `~/.zshrc:6` → `. "$HOME/.local/bin/env"`; сессия терминала, открытая до правки, файл не видит — `source ~/.zshrc` или новая вкладка. Конфиг ZCode MCP: `~/.zcode/cli/config.json` → `mcp.servers.serena` (stdio, `--context=zcode --project-from-cwd`, timeout 60s). Конфиг Serena: `~/.serena/serena_config.yml` (web-дэшборд отключён: `web_dashboard: false`). Статус сервера: Settings → MCP в ZCode; после правки конфига — перезапуск сессии. Для bred4 `.serena/project.yml` нет — проект активировать из чата (`activate_project`); clangd: `/usr/bin/clangd` есть, LSP-бэкенд для C++ готов.

- **Karabiner-Elements 16.3.0** (установлен и работает): переключение EN/RU по Ctrl+Shift — правило (8 манипуляторов, `select_input_source` по `input_source_id`) вживлено в `~/.config/karabiner/karabiner.json`; копия для GUI-импорта: `assets/complex_modifications/ctrl-shift-layout.json`. Нюанс: срабатывает при отпускании второй нажатой клавиши первой. Диагностика: `/var/log/karabiner/core_service.log`, CLI `/Library/Application Support/org.pqrs/Karabiner-Elements/bin/karabiner_cli` (`--list-connected-devices`, `--lint-complex-modifications`). Имена клавиш Karabiner: пробел = `spacebar`.

- **CMake 4.5.0**: официальный universal-бинарь в `~/.local/opt/CMake.app` (релизный tar.gz в `~/.zcode/tmp/cmake-dl/`, SHA-256 сверен с `cmake-4.5.0-SHA-256.txt`), симлинки `cmake` и `ctest` → `~/.local/bin`; рядом `ninja` 1.13.2 (релизный zip ninja-build, официальных checksums у релиза нет — HTTPS GitHub + смоук-запуск). brew не использован (macOS 14 без бутылок → сборка из исходников). В неинтерактивных shell агента — полный путь. Mac-сборка ядра и Swift-таргеты — только генератором Ninja.

- **Swift-тулчейн**: полный **Xcode 16.1** уже установлен (`xcode-select` → `/Applications/Xcode.app`, macOS SDK на месте); Swift **6.0.2** (swiftc из CLT, target `arm64-apple-macosx14.0`). Ночная установка Xcode не требуется.

- **gh (GitHub CLI) 2.104.0**: бинарный install в `~/.local/bin/gh` (brew не использован — на macOS 14 без бутылок тянет сборку из исходников, прецедент uv; релизный zip в `~/.zcode/tmp/gh-dl/`, SHA-256 сверен с официальными checksums). Авторизован: аккаунт Klug76, HTTPS, токен в keyring (scopes: repo, workflow, gist, read:org). В интерактивном терминале — `gh`; в неинтерактивных shell агента — полный путь.

- **Свежее переклонирование в занятый каталог**: `git clone` требует пустой каталог — вынести в `~/.zcode/tmp/bred4-keep/` незакоммиченное, при необходимости очистить каталог, клонировать, вернуть. Для уже склонированного репо вместо переклонирования: `git fetch` + `git reset --hard origin/main` + `git clean -fd` (сносит незакоммиченное — осторожно). Корневой `memo.md` версионируется — при очистке не удалять, вернётся с клоном.

- **Git-процесс (пожелание пользователя):** коммиты пушить в origin сразу после создания, в ответах не предлагать и не обсуждать push; сообщения коммитов — на английском (AGENTS.md). Identity: `user.name` = `user.email` = `oleg.bulychov@gmail.com` (глобально на Mac — как в истории репо с Windows).

- **macOS GUI (M9, линия возобновлена):** заморозка из `handoff_state_2026-11-18.md` снята решением автора 18.11 (Mac-сессия). Стек: Swift + AppKit + CoreText (выбор автора; ObjC/SwiftUI/сторонние тулкиты отвергнуты — мотивация в плане). План — `docs/notes/plan_macos_ui_2026-11-18.md` (карта соответствия Win32→macOS, рецепт CoreText-рендера, этапы M9.0–M9.8, риски). Правила линии: весь mac-код только в `src/platform/mac/`, Windows-файлы не трогать, рендер без C-vtable.

- **M9.0.1 — Swift-проводка (выполнено 18.11):** паттерн подтверждён спайком `~/Documents/work/cpp/bred4-spike/` (вне репо, пробные проекты — отдельный каталог уровнем выше): Swift находит `module.modulemap` в `-I` путях, CMake сам транслирует `target_include_directories` в Swift-INCLUDES; AppKit линкуется из консольного таргета. В репо: `enable_language(Swift)` строго при `APPLE AND CMAKE_GENERATOR STREQUAL Ninja` (`BRED4_MAC_SWIFT`); мост `src/platform/mac/bridging/` (module `Bred4Core`, umbrella `bred4core.h`); смок `bred4_mac_smoke` — Swift создаёт пул (`posix_vmem_ops`) → `brd_doc_new` → insert → чтение строки → validate → `brd_width_cells(0x4F60)=2` → NSApplication; в ctest не включён (NSApplication на headless-CI не проверялся). Грабль: глобальные `-Wall -Wextra` CMake протягивал в swiftc — ограничены `$<COMPILE_LANGUAGE:C>`. CI `macos-core` переведён на `-G Ninja` (на Makefiles Swift-таргеты просто не создаются — поведение прежнее). Локальный `build/` пересоздан под Ninja; ctest 35/35.

