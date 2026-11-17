# Журнал: macOS (bred4)

Только записи этой машины; новые — в конец файла.

## 2026-11-17 — установка Serena MCP

**Что сделано:** uv поставлен официальным инсталлятором astral.sh в `~/.zcode/tmp/uv-install.sh` → `sh`; Homebrew-путь отклонён — на macOS 14 brew без бутылок, `brew install uv` тянет сборку rust+llvm из исходников (часы), процесс убит на этапе скачивания. Затем `uv tool install -p 3.13 serena-agent` → Serena 2.1.0 (79 пакетов, executables: serena, serena-agent, serena-hooks). Смоук-тест `serena start-mcp-server --context=zcode` — сервер поднялся (53 инструмента загружено; v2 по умолчанию REPL-интерфейс, экспонирует `activate_project`, `initial_instructions`, `serena_repl`), завершение чистое (exit 0). Сервер добавлен в `~/.zcode/cli/config.json` → `mcp.servers`, JSON валидирован `python3 -m json.tool`.

**Ограничения/известное:** на момент записи bred4 был не git-репозиторием и без `.serena/project.yml`, поэтому `--project-from-cwd` не активировал проект автоматически — проект активировать из чата (`activate_project`). clangd: `/usr/bin/clangd` есть, LSP-бэкенд для C++ готов. Классический набор per-operation инструментов вместо REPL: добавить `--agent-interface tools` в args.

## 2026-11-17 — отключение web-дэшборда Serena

**Что сделано:** в `~/.serena/serena_config.yml` установлено `web_dashboard: false` — глобально, действует на все запуски; флаг `--enable-web-dashboard` в args ZCode не добавлялся. Проверка смоук-тестом `serena start-mcp-server --context=zcode`: в логе отсутствуют строки запуска дэшборда (порт 24282) и tray-менеджера, сервер стартует и завершается чисто (exit 0).

## 2026-11-17 — Karabiner-Elements: раскладка по Ctrl+Shift

**Что сделано:** Karabiner-Elements 16.3.0 готов к установке: dmg с GitHub release скачан в `~/.zcode/tmp/karabiner-dmg/` (внутри тот же `.pkg`; `brew install --cask karabiner-elements` тоже требует sudo — у агента нет TTY для пароля, поэтому установку выполняет пользователь: `sudo installer -pkg ~/.zcode/tmp/karabiner-dmg/Karabiner-Elements.pkg -target /`). Конфиг подготовлен заранее: `~/.config/karabiner/karabiner.json` (профиль Default, правило вживлено, JSON валидирован) + копия в assets для GUI-импорта.
**Правило:** Ctrl+Shift нажать-отпустить → переключение EN↔RU через `select_input_source` по language (без эмуляции Ctrl+Space — нет конфликта с IDE); Ctrl+Shift+клавиша работает как обычные модификаторы; левый/правый Ctrl/Shift, оба порядка нажатия. Требование: в системе ровно раскладки EN+RU. Осталось пользователю: sudo-команда установки, разрешения Karabiner (Input Monitoring/Accessibility), проверка переключения.

## 2026-11-18 — Karabiner: доводка правила Ctrl+Shift

**Симптом-эволюция:** «не работает» → «1 раз из 10» → работает. **Причины** (все видны в `/var/log/karabiner/core_service.log`, grep по `error`): (1) тестовые маркеры писались как `"space"` — невалидный key_code (правильно `spacebar`), ошибка отбрасывала весь `to_if_alone`; (2) тестовое правило без условия по модификаторам (`from left_shift` без `mandatory`) матчилось на любое нажатие Shift, включая Shift в составе Ctrl+Shift, и съедало событие у основного правила; (3) в первой версии условия направления переключения были привязаны к порядку нажатия (покрыт только ABC+Ctrl-первый и RU+Shift-первый) — при естественном порядке пользователя правило не матчилось. **Итог:** 8 манипуляторов (Shift|Ctrl × левый|правый × cond unless/if Russian), направление определяется только текущей раскладкой (`input_source_id`: `com.apple.keylayout.Russian`/`ABC`), to_if_alone timeout поднят до 1500ms через `parameters`. **Известное ограничение:** to_if_alone срабатывает при отпускании второй нажатой клавиши первой (release-first-key-first не перехватывается — from матчится только на key down). Пробелы-маркеры убраны; при правке karabiner.json мышкой — не оставлять висячие запятые (daemon пишет `parse error` и откатывается на предыдущий конфиг).

## 2026-11-18 — установка gh и клонирование репозитория

**Что сделано:** пользователь просил «поставить dh» — уточнением установлено, что имелся в виду gh (GitHub CLI). Brew-путь отклонён (macOS 14 без бутылок → сборка из исходников, прецедент uv): скачан официальный релизный zip `gh_2.104.0_macOS_arm64.zip` (v2.104.0, 2026-11-12) в `~/.zcode/tmp/gh-dl/`, SHA-256 сверен с официальным `gh_2.104.0_checksums.txt`, бинар перенесён в `~/.local/bin/gh`. Старая сессия терминала не видела gh (env-строка в `~/.zshrc` добавлена позже её запуска) — лечится `source ~/.zshrc` или новой вкладкой. Авторизация: `gh auth login` веб-flow (одноразовый код из терминала вводился в браузере на другой машине) → аккаунт Klug76, HTTPS, токен в keyring.

**Клонирование:** репозиторий `Klug76/bred4` приватный (анонимно 404, git ls-remote запрашивал учётные данные) — клонирован после авторизации: memo вынесен в `~/.zcode/tmp/bred4-keep/`, каталог очищен, `gh repo clone Klug76/bred4` в этот каталог, memo возвращён. В корне репо обнаружены собственные `memo.md` (инструкция журнала) и `memo/` — по правилу «не затирать» локальный memo смержен: Дежурное → `memo/facts-macos.md` (раздел «Инструменты и окружение машины»), записи журнала 17–18.11 → `memo/log-macos.md`; прежний локальный memo.md сохранён как бэкап в `~/.zcode/tmp/bred4-keep/memo.md`. Изменения `memo/` не закоммичены — закоммитить при следующем удобном шаге (сообщения коммитов — на английском).

## 2026-11-18 — сборка ядра на macOS

**Что сделано:** CMake отсутствовал в системе (только clang/make из Xcode CLT) — поставлен официальный universal-бинарь 4.5.0: tar.gz скачан в `~/.zcode/tmp/cmake-dl/`, SHA-256 сверен (первая попытка checksums по URL `cmake-4.5.0-SHA256.txt` дала 9-байтовый 404 — правильное имя asset `cmake-4.5.0-SHA-256.txt`, с дефисом), `CMake.app` перенесён в `~/.local/opt/`, симлинки `cmake`/`ctest` → `~/.local/bin` (симлинк работает, `cmake --version` ок). Дальше сборка по схеме из facts-macos (совпадает с CI macos-core.yml): конфигурация `cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug` (AppleClang 16.0.0) — ок; `cmake --build build --parallel` — 100%, все цели собраны; `ctest --test-dir build -LE perf --output-on-failure --no-tests=error` — **35/35 passed, 21.5s** (core 31, policy 3, glyph 1; slow `test_brd_doc_stress` — 13.5s). Perf-метки на mac не собираются (Win32-слой) — отдельный perf-прогон здесь невозможен и не требовался.

**Известное:** на clang остаётся ~6 уникальных предупреждений (unused functions, missing field initializers, `-Wcomment`) — перечислены в facts-macos.md, не блокируют (на MSVC `/WX`, на clang `-Werror` отложен до чистки).

## 2026-11-18 — чистка предупреждений clang и включение -Werror

**Что сделано:** вычищены все 6 уникальных предупреждений AppleClang: (1) `sch_kind_of` в `src/core/diag/brd_schema.c` — мёртвая функция (использований нет), удалена; (2) `-Wcomment` в шапке `src/core/diag/brd_schema_data.c` — `/*` внутри блочного комментария (последовательность из `tools/schemas/*.json`); шапка переведена на `//`-комментарии синхронно в генераторе `tools/gen_schemas.py` (константа HEADER) и в самом сгенерированном файле — без перегенерации данных; (3) missing field initializer `sub_state` в `tests/test_brd_lex_a.c` — в `BrdLexVmCapMap`-инициализаторы дописаны нулевые значения; (4) `comp_cells` в `tests/test_brd_cluster.c` — инициализатор заменён на designated `{ .kind = 0xFF }`; (5) unused helpers `make_file`/`open_doc`/`open_doc_bytes`/`doc_bytes_eq`/`type_text` и макрос `ASSERT_ESCAPES` из общего `tests/test_brd_doc_common.h` перенесены в `test_brd_doc.c` (единственный потребитель; в общем заголовке остались fixture, `line_eq`, `count_broken_lines` — их использует и стресс-бинарь). По плану из комментария CMakeLists («включать после чистки») в `bred4_warnings_as_errors` для не-MSVC добавлен `-Werror`; MSVC-путь (`/WX`) и освобождение bench-целей с вендорным `ubench.h` не изменились.

**Проверка:** полная пересборка при активном `-Werror` — 100%, ноль предупреждений; `ctest -LE perf` — 35/35 passed.

## 2026-11-18 — план macOS GUI (M9): стек Swift + AppKit

**Контекст:** линия macOS была заморожена handoff'ом Windows-машины (`handoff_state_2026-11-18.md`, решение автора 18.11: «-Werror после чистки предупреждений, затем обсуждать GUI-порт отдельно») — автор (в Mac-сессии) снял заморозку и заказал план UI. Предписанный порядок выполнен: `-Werror` включён утром 18.11.

**Изучено:** `docs/ARCHITECTURE.md` (слои, сетка-истина раскладки, рендер за vtable, пул-правила), `docs/research/d2d_comparison.md` (рецепт d2d_two_lines1 — переносим на CoreText), `docs/PLAN.md` (нумерация M-линий → mac-линия M9), README (macOS = core-only), handoff. Ключевой вывод: рендер опрашивает ядро (не наоборот) → на mac рендерер может быть обычным Swift-кодом, C-vtable не нужен; `win_edit_glyphs.c` уже компилируется на macOS — переиспользуется как есть.

**Решения:** стек Swift + AppKit + CoreText (выбор автора; рассматривались ObjC — рекомендация агента, Swift+AppKit — принято, SwiftUI и сторонние тулкиты — отвергнуты с мотивацией). Весь mac-код — `src/platform/mac/` (зеркало правила «весь Win32 — в win32»), Windows-линию не трогаем, правки аддитивны. Состояние — `~/Library/Application Support/Bred4/` в тех же INI-форматах (парсер `brd_ini` из core). IME/русский ввод (`NSTextInputClient`, marked text) — отдельный этап M9.6. Хранение плана — по конвенции stage-планов в `docs/notes/` (PLAN.md разделом M9 дополним при старте M9.1, чтобы не конфликтовать с правками Windows-машины).

**План:** `docs/notes/plan_macos_ui_2026-11-18.md` — де-рискинг спайком смешанной сборки CMake(Ninja)+Swift (M9.0.1, первое занятие), walk skeleton (M9.1), каркас правки (M9.2), файлы/INI/fs_policy (M9.3), паритет-волна wrap/split/find/темы (M9.4), подсветка+диагностика (M9.5), клавиатура/IME + keymap-док (M9.6), тесты по герметичной методологии (M9.7), bundle/полировка (M9.8). Риски зафиксированы: toolchain Swift в CMake (спайк первым), IME, дублирование командной логики win_edit_edit.c (debt v1), pointer-дисциплина пула в Swift.
