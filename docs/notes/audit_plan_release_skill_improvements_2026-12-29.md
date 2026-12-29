# Аудит плана: улучшения release-skill

Предмет: `docs/notes/plan_release_skill_improvements_2026-12-29.md`
(ред. 1). Дата: 2026-12-29.
Вердикт: **approve-with-changes** (P1 — 2, P2 — 9, P3 — 3).
Все пункты §3 учтены в плане ред. 2 и реализованы 2026-12-29.

## 1. Что проверено

План сверен с `.agents/skills/release-windows-tag/SKILL.md`,
`.github/workflows/release.yml`, `.github/workflows/macos-core.yml`,
`.github/workflows/macos-release.yml`, `tests/check_*.cmake`,
`tests/check_policy_selftest.cmake`, регистрацией ctest в `CMakeLists.txt`,
`AGENTS.md` (Release-гейты), `docs/ARCHITECTURE.md` и `memo/`.

## 2. Находки

### P1-1. Порядок «что нового» и гейтов противоречив

- **Где:** план S1 (checklist/§4/§5), `SKILL.md` 16–30, 71–125.
- **Суть:** пункт «What's New» ставится до `gate.bat release`, но текст
  требует черновик «после успешных гейтов», а тело `release.yml` нельзя
  менять до утверждения. В итоге `release_notes` проверяет старые notes,
  а финальные — только CI после тега (или не проверяются).
- **Правка:** зафиксировать один порядок: preflight/tails → версия →
  черновик What's New и утверждение пользователем → правка тела
  `release.yml` → `release_notes` check → гейты → commit/push main →
  macOS preflight (если нужен) → tag.

### P1-2. `release_notes` должен проверять `body: |`, а не весь YAML

- **Где:** план S4; `release.yml:170,185–206`.
- **Суть:** поиск маркеров по всему `release.yml` пройдёт, если маркеры
  лежат в YAML-комментарии/вне `body: |`; опубликованный релиз окажется
  без notes.
- **Правка:** скрипт извлекает скаляр `body: |` (по отступу) и проверяет
  маркеры/секцию только в нём; отдельно падает, если маркеры есть только
  вне body; добавить selftest с маркерами в комментарии.

### P2-1. Факты про macOS-workflow и покрытие

- **Где:** план S2; `macos-release.yml:6–15,43–55`,
  `macos-core.yml:43–55`.
- **Суть:** `macos-release.yml` имеет `workflow_dispatch` (не «только
  после тега»), а `macos-core` — Debug-only (не Release-паритет).
- **Правка:** писать точно: `macos-core` — Debug preflight; Release
  покрывает post-tag `macos-release` или локальный mac `./build.sh
  Release`; не обещать «Release parity» от Debug-прогона.

### P2-2. macOS preflight не привязан к коммиту и не выбирает run

- **Где:** план S2.
- **Суть:** `gh workflow run` не печатает run id; проверка `<id>` может
  взять старый run; §1 выполняется до bump-коммита; regex путей неполон
  (`build.sh`, `tools/gen_*`).
- **Правка:** запускать `macos-core` на `main` **после push релизного
  коммита и до тега**; id брать через
  `gh run list --workflow macos-core.yml --branch main --limit 1 --json databaseId,headSha`;
  требовать `headSha == HEAD` и success; пути включить
  `build.sh|tools/gen_`.

### P2-3. Матрица selftest тонкая

- **Где:** план S4; `check_policy_selftest.cmake:19–49`.
- **Суть:** нет duplicate/no-bullet/no-file/outside-body/reversed/CRLF
  кейсов; общий `run_case` с одной подстрокой может пропустить
  ошибочную причину.
- **Правка:** по одному negative-кейсу на правило с уникальной
  подстрокой ошибки; good-фикстуры с отступом `body: |` и CRLF;
  разрешить `- ` и `* ` (как парсер updater'а).

### P2-4. Команда прямой проверки неверна

- **Где:** план S5.
- **Суть:** `cmake -P script -D...` не парсит `-D` после `-P`.
- **Правка:** `cmake -DBRED4_SOURCE_DIR=<root> -P tests/check_release_notes.cmake`
  (и так же для selftest).

### P2-5. `git diff --check` и CRLF

- **Где:** план S5; `CMakeLists.txt` хранится CRLF.
- **Суть:** обычный `git diff --check` ругается на добавленную CRLF-строку
  `CMakeLists.txt`; новые файлы должны быть LF.
- **Правка:** `git -c core.whitespace=cr-at-eol diff --check`; проверить
  `git ls-files --eol` для `CMakeLists.txt`/нового `check_release_notes.cmake`.

### P2-6. Проверка регистрации/счётчиков и untracked

- **Где:** план S5.
- **Суть:** «записать фактический счётчик» не ловит отсутствие теста;
  `git diff --name-only` не видит untracked файлы (новый скрипт/аудит).
- **Правка:** `ctest -N -R '^release_notes$'` в Debug/ReleaseStatic/WSL;
  ожидать +1 блокирующий тест (85→86 Windows, 68→69 WSL Release) и
  `policy` label; scope-check через `git status --short` + staged diff.
  В нашем прогоне реализации — только Debug-дерево (`gate.bat`, WSL
  Debug policy), без Release-гейта.

### P2-7. Release-гейт без разрешения

- **Где:** план S5; `AGENTS.md` «Сборка/Тесты».
- **Суть:** Release-сборка/`gate.bat release` — только по явному указанию
  пользователя; изменение policy-теста не требует Release-гейта.
- **Правка:** для реализации плана — `gate.bat` Debug + WSL Debug
  policy/release_notes; Release-гейт не запускать без отдельного go.

### P2-8. Handoff подписи недоопределён

- **Где:** план S3.
- **Суть:** не сказано, что пароль нельзя вводить/передавать в чат; «wait
  for output» не наблюдаемо; «verify four assets» не задаёт сверку.
- **Правка:** дать точную команду для пользователя; пользователь
  сообщает только факт завершения; агент сам проверяет 4 имени ассетов,
  размер/версию/sha256 манифеста против скачанного exe и размер `.sig`
  64 Б.

### P2-9. Tails и утверждение текста неопределены

- **Где:** план S1/S4.
- **Суть:** «open handoff/audit leftovers» и «wait for approval» не имеют
  критериев; можно вставить русский перевод в английское тело.
- **Правка:** определить tails (чистое дерево, main==origin, последний
  handoff/актуальный memo без открытых блокеров; красные только релевантные
  runs на текущем HEAD; отсутствие manual-run — не красный). Утверждение:
  пользователь утверждает/правит **точный английский блок**; русский
  перевод — только для ревью и в body не попадает.

### P3-1. Размер skill и структурная проверка

- **Где:** план S1–S3; `SKILL.md` 295 строк / 12 924 Б.
- **Правка:** держать добавления компактными (ориентир ≤340 строк /
  ≤15,5 КБ), в S5 проверить заголовки/пункты `rg`.

### P3-2. Durable docs: ARCHITECTURE и facts

- **Где:** план S5; `docs/ARCHITECTURE.md:823–836`,
  `memo/facts-windows.md:23`.
- **Правка:** добавить `release_notes` в список policy-тестов
  `ARCHITECTURE.md` и короткий факт в `memo/facts-windows.md` (в scope
  whitelist включить оба файла).

### P3-3. Мелочи CMake/путей

- **Где:** план S4/S5.
- **Правка:** `cmake_minimum_required(VERSION 3.28)`, понятная ошибка
  `file(EXISTS)`/нечитаемости, кавычки вокруг
  `"-DBRED4_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"` в `add_test`.

## 3. Что менять в плане (ред. 2)

1. Зафиксировать порядок: preflight/tails → версия → What's New
   (утверждение) → `release.yml` → `release_notes` check → gates →
   commit/push → macOS preflight → tag.
2. S4: парсер `body: |`, маркеры только в body, полная матрица selftest,
   уникальные ошибки, CRLF, `- ` и `* `.
3. S2: честно про Debug-only `macos-core`; запуск после push коммита,
   выбор run по `headSha`, полный список путей.
4. S3: команда для пользователя, никакого пароля в чате, независимая
   проверка 4 ассетов/манифеста/подписи.
5. S5: корректные `cmake -D ... -P`, CRLF-aware diff, scope с untracked,
   `ctest -N`, ожидаемые +1 счётчики, Debug-гейт вместо Release.
6. Добавить `docs/ARCHITECTURE.md` и `memo/facts-windows.md` в scope и
   проверку структуры/размера skill.
