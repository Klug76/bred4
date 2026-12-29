# План улучшений release-skill по итогам ретро 2026-12-29

Статус: ред. 2 — реализовано 2026-12-29 (после аудита
`docs/notes/audit_plan_release_skill_improvements_2026-12-29.md`:
approve-with-changes, P1 2 / P2 9 / P3 3).
Основание: ретро сессии `v0.4.0` — handoff текста «Что нового»,
механическая проверка update-notes, macOS preflight до тега, handoff
интерактивной подписи.

## 1. Цель и границы

Доработать `.agents/skills/release-windows-tag/SKILL.md`, добавить policy-тест
маркеров `bred4:update-notes` и обновить durable-доки. Код приложения
(`src/**`) не меняется; версия/тег `v0.4.0` и релиз не перевыпускаются.
Бюджет skill: ориентир ≤340 строк / ≤15,5 КБ (сейчас 295 строк / 12 924 Б).

## 2. Изменения

### S1. Порядок релиза и «Что нового» (release skill)

`.agents/skills/release-windows-tag/SKILL.md`:
- Зафиксировать порядок в `## Checklist` и нумерации разделов:
  1. Preflight/tails → 2. Версия → 3. Что нового (черновик и утверждение
  пользователем) → 4. Версия/`release.yml` и проверка `release_notes` →
  5. Гейты → 6. Commit/push `main` → macOS preflight (если нужен) → tag →
  7. Проверка CI/релиза → 8. Подпись (user handoff) → 9. Memo.
- `## Checklist`: добавить `[ ] Check blocking tails`, `[ ] Draft short
  What's New and get user approval`, `[ ] Validate release_notes after the
  body edit`, `[ ] macOS preflight before tag if needed`; пункт про
  `release.yml` помечен «only with user-approved What's New».
- `## 1. Preflight`: определить блокирующие хвосты: чистое дерево
  (`git status --short`), `main == origin/main`, тег отсутствует, ключ
  подписи на месте; открытые блокеры в последнем `handoff/*` и текущем
  `memo/log-windows.md` — стоп; красные workflow учитывать только на
  текущем `HEAD`/`main` и релевантные релизу; отсутствие manual-only run —
  не красный. При блокере — остановиться и сообщить.
- `## 4. What's New (user review gate)` (перед правкой `release.yml`):
  - после preflight/выбора версии написать короткий user-facing блок
    (3–5 пунктов, с платформенной пометкой, без внутренних терминов);
    можно приложить русский перевод **только для ревью**;
  - **остановиться и передать управление пользователю** на правку/утверждение;
  - в `release.yml` вставляется только дословно утверждённый **английский**
    текст (перевод в body не попадает) в `**In this build**` между
    `<!-- bred4:update-notes -->` и `<!-- /bred4:update-notes -->`;
  - сразу после правки запустить `release_notes` check (см. S4) до гейтов:
    `cmake -DBRED4_SOURCE_DIR=<root> -P tests/check_release_notes.cmake`
    (или `ctest -R '^release_notes$'`).
- `## Definition of done`: добавить «пользователь утвердил What's New» и
  «`release_notes` зелёный после правки body».

### S2. macOS preflight до тега (release skill)

`.agents/skills/release-windows-tag/SKILL.md`:
- После `## 6. Commit and push main` и **до** создания тега добавить
  подшаг:
  ```sh
  git diff --name-only vPREV..HEAD | grep -E '^(src/platform/(tty|mac)/|src/core/|tests/|CMakeLists\.txt|build\.sh|tools/gen_)'
  ```
  Если вывод не пуст (или менялись feature-макросы/POSIX-тесты) — запустить
  `gh workflow run macos-core.yml --ref main`; выбрать новый run:
  ```sh
  gh run list --workflow macos-core.yml --branch main --limit 1 \
    --json databaseId,headSha,status,conclusion
  ```
  проверить `headSha == HEAD`, затем `gh run watch <id> --exit-status`.
  При падении — чинить и пушить `main` до тега.
- Указать честно: `macos-core` — **Debug-only** preflight; Release-паритет
  даёт `macos-release.yml` (post-tag, имеет `workflow_dispatch` с `version`)
  или локальный mac `./build.sh Debug`/`Release` + `ctest`; `macos-release`
  после тега не заменяет pre-tag проверку.
- В Pitfalls: «`macos-release.yml` не preflight; Darwin-регрессию ловить
  `macos-core` до тега».

### S3. Handoff интерактивной подписи (release skill)

`.agents/skills/release-windows-tag/SKILL.md`, `## 8. Sign the update
manifest`:
- Явно: скрипт читает пароль через `Read-Host -AsSecureString`; агент не
  может ответить на prompt. Передать пользователю точную команду
  (`powershell -ExecutionPolicy Bypass -File tools/sign_release.ps1 -Version X.Y.Z`)
  для запуска в его терминале; **не просить и не принимать пароль в чате**,
  не передавать его аргументом/файлом.
- Пользователь сообщает только факт завершения. Агент сам проверяет:
  `gh release view vX.Y.Z --json assets` — ровно четыре имени
  (`bred4-X.Y.Z-windows-x64.exe`, `bred4-X.Y.Z-linux-x86_64.tar.gz`,
  `bred4-win64.manifest`, `bred4-win64.manifest.sig`); манифест
  version/size/sha256 совпадает со скачанным exe; размер `.sig` = 64 Б;
  после этого записывает поля в memo.
- Checklist: пункт подписи — «user runs, agent verifies four assets».

### S4. Механический policy-тест update-notes

- Новый `tests/check_release_notes.cmake` (`cmake_minimum_required(VERSION
  3.28)`, `BRED4_SOURCE_DIR`):
  - `file(EXISTS)`/читаемость `.github/workflows/release.yml` с понятной
    ошибкой `release notes: workflow file not found/unreadable`;
  - нормализует CRLF (`\r` убирается), ищет скаляр `body: |` (по
    отступу `body:` + `|`/`|-`/`|+`) и извлекает только его содержимое;
    ошибки: `publish body: | block not found`;
  - в извлечённом body (и дополнительно в файле целиком) считает маркеры:
    `release notes: update-notes begin marker must appear exactly once
    (found N)`, `... end marker ...`, `release notes: markers exist
    outside the release body` (если в файле есть, а в body нет/иначе);
  - `release notes: begin marker must precede end marker`;
  - секция между маркерами: `release notes: update-notes section is
    empty`, `release notes: update-notes section has no list items`
    (принимаются `- ` и `* ` на строке после отступа; bullet без текста
    не считается).
- `CMakeLists.txt` (CRLF сохранить): после `test_hermetic`:
  ```cmake
  add_test(NAME release_notes
           COMMAND ${CMAKE_COMMAND}
                   "-DBRED4_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_release_notes.cmake)
  set_tests_properties(release_notes PROPERTIES TIMEOUT 30 LABELS "fast;policy")
  ```
- `tests/check_policy_selftest.cmake`: кейсы с уникальными ожидаемыми
  подстроками: good-индентированный `body: |`; good CRLF; good с `* `;
  bad missing file; bad no body; bad missing begin; bad missing end; bad
  duplicate begin; bad outside body (маркеры в YAML-комментарии); bad
  reversed; bad empty section; bad no bullet.
- `docs/ARCHITECTURE.md`: добавить `release_notes` в список policy-тестов
  (район 823–836). `memo/facts-windows.md`: в факт «Версия и релиз»
  добавить короткую фразу, что маркеры update-notes защищены policy-тестом
  `release_notes`.

### S5. Проверка и фиксация

1. Direct: `cmake -DBRED4_SOURCE_DIR=/mnt/e/cpp/work/bred4 -P
   /mnt/e/cpp/work/bred4/tests/check_release_notes.cmake` (WSL, порядок
   `-D ... -P`) — pass; selftest: `ctest` policy в Debug-дереве.
2. Windows: `MSYS_NO_PATHCONV=1 cmd /c gate.bat` (Debug-гейт; **не**
   Release, Release-гейт только по отдельному указанию).
3. WSL Debug: переконфигурировать `/home/admin/b4-tty` и прогнать
   `ctest -R '^(release_notes|policy_selftest)$'`; проверить
   `ctest -N -R '^release_notes$'` и метку `policy`.
4. Счётчики: ожидать +1 блокирующий тест (Windows Debug 85→86; WSL
   Release 68→69; в Debug-дереве WSL — соответствующий +1). Записать
   фактические числа.
5. Scope: `git status --short` (включая новый untracked
   `tests/check_release_notes.cmake` и план/аудит) ⊆ {`.agents/skills/
   release-windows-tag/SKILL.md`, `CMakeLists.txt`, `tests/check_release_notes.cmake`,
   `tests/check_policy_selftest.cmake`, `docs/ARCHITECTURE.md`,
   `memo/facts-windows.md`, `memo/log-windows.md`, план, аудит}; `git diff -- src`
   пуст; `git -c core.whitespace=cr-at-eol diff --check` чистый;
   `git ls-files --eol CMakeLists.txt tests/check_release_notes.cmake` —
   CMakeLists CRLF, новый файл LF.
6. Проверка содержания skill: `rg` на `What's New`, `blocking tails`,
   `macos-core`, `Read-Host`, `release_notes`; `wc -l -c` в бюджете.
7. `memo/log-windows.md` — запись с планом/аудитом/изменениями/проверками;
   коммит на английском, push.

## 3. Не входит

- Перевыпуск/правка `v0.4.0`, тега и ассетов.
- Включение push-триггеров `macos-core.yml` (только preflight-инструкция).
- `gate.bat release`/ReleaseStatic-прогон без отдельного разрешения.
