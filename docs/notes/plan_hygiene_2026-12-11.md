# План: низкоприоритетная гигиена (этап 6)

Дата: 2026-12-11. Источник: `docs/notes/handoff_stages5_6_2026-12-10.md`
§5. Ритм: план → независимый read-only аудит → реализация → гейты.

Редакция 2: закрыты блокеры аудита — filter-repo требует чистого
свежего клона/`--force`, `--strip-blobs-with-ids` удаляет файл из
старых деревьев (не заменяет пустым), filter-repo удаляет `origin`,
force-push тегов триггерит release-workflows. Уточнены: полный набор
lex-путей (пропущены `src/core/lex/types/brd_lex_a_tables_*.c`,
+28 МиБ), реальный пол pack (lex 91.5 МиБ, не-lex пол 38 МиБ),
кириллица в тестах/`tools/probes`, EOL по файлам, детали poll/waitpid,
SIGPIPE и PATH для clipboard.

## 1. Цель и границы

Закрыть последние пункты аудита: мёртвый код, кириллицу в
комментариях, тихий пропуск Swift/GUI в сборке, отсутствие таймаута у
`lp`/`lpstat`, shell-обвязку clipboard-инструментов и раздувание
истории git генерируемыми lex-таблицами.

LFS не включаем (решение автора после замера): LFS не дельтит, все
версии lex-таблиц — 559 МиБ распакованных (313 блобов, включая
пропущенную в ред. 1 группу `types/brd_lex_a_tables_*`); в pack lex
занимает 91.5 МиБ, остальной пол — 38 МиБ. Прунинг оставляет только
версии из HEAD (75 блобов, 28 МиБ распакованных) и даёт pack
ориентировочно 40–50 МиБ; LFS сделал бы клон тяжелее и добавил
зависимость на mac/Windows/CentOS 7/CI.

Не входит: новые приёмки, Release-прогоны, переписывание человеческой
истории/сообщений коммитов. Старые теги переписываются как следствие
прунинга; их source-архивы теряют генерируемые файлы (см. риск).

## 2. Решения

1. **Мёртвый код.**
   - `PrintJobContext` (`win_print.cpp`): удалить поля `:149 owner`,
     `:155 ascent`, `:156 font_px` и присваивания `:1977`,
     `:1983–1984`, `:2227–2228`. Локальные параметры `owner`/
     `font_px` и `asc` не трогать — они используются. Проверка —
     `grep -nE '(\.|->)(owner|ascent|font_px)\b'`, только
     присваивания.
   - `win_vmem.c:10–17`: два одинаковых четырёхстрочных комментария;
     удалить второй блок (`:14–17`).
   - `win_path_equal_canonical`: удалить определение
     `win_file_io.c:741–748` и объявление `win_file_io.h:138`,
     правило `tests/check_fs_policy.cmake:58–62`, упоминание
     `docs/ARCHITECTURE.md:238`. Тест `RecFixture.PathCanonicalEqual`
     переписать на прямой `win_path_canonical` + `wcscmp`
     (существующие пути канонизируются в on-disk регистр, поэтому
     case/slash/relative-проверки сохраняются); потеряется только
     case-insensitive сравнение несуществующих путей, которого тест
     не покрывает.

2. **Кириллица → английский.**
   - Production (`src/**`, 7 файлов): `brd_detect.c:32,41`,
     `brd_view.h:18,35,54`, `tty_keys.c:160`, `tty_keys.h:68`,
     `win_d2d_wrap.cpp:536`, `win_edit_renderer.h:27,28`,
     `win_edit_input.c:935`. `Т12/Т13/Т15` → `T12/T13/T15`, `Ё`/
     `й`/`ЙЦУКЕН` — словами (`CYRILLIC LETTER YO`, `JCUKEN`), без
     глифов.
   - Тесты: комментарии с кириллицей (`tests/test_edit_win32.c:5560`,
     `test_brd_codepages.c`, `test_brd_cluster.c:267`,
     `test_brd_detect.c:233–234`, `test_brd_eaw.c:14`,
     `test_brd_grid.c:672,696,721`, `test_brd_save.c:301`,
     `test_brd_search.c:335`, `test_brd_sesc.c:281,297`,
     `test_render_win32.c:471,566`, `test_tty_app.c`, `test_tty_decode.c:204`)
     перевести; строковые литералы-данные (кодировки, фикстуры,
     `test_edit_replay_data.c`) не трогать.
   - `tools/probes/wic_probe2.cpp:139` — комментарий перевести.
     `tools/tmparse.py` (отчётные строки), `gen_encoding_samples.py`/
     `gen_acceptance_assets.py` (данные) — не комментарии, оставить.
   - Гейт: скан `src/**` пуст; по tests/tools — только явно
     перечисленные data-литералы (не «пустой grep по всему»).

3. **Сборка: предупреждение о пропуске Swift/GUI.**
   - `CMakeLists.txt` — авторитетное предупреждение при
     `APPLE AND NOT BRED4_MAC_SWIFT` (нет Ninja или иной генератор):
     не собираются `bred4_mac`, `bred4_mac_smoke`, `test_*_mac`,
     `test_perf_mac(_strict)`, и ctest-счётчики будут меньше.
     Для санитайзер-деревьев (Swift отключён намеренно) — `STATUS`,
     не `WARNING`.
   - `build.sh`: если `ninja` не найден и `uname` = Darwin — короткий
     warning в stderr с теми же последствиями. Это прокси, основную
     гарантию даёт CMake.

4. **tty exec: таймаут и PATH без shell.**
   - `tty_print_exec.c`: один дедлайн на чтение и ожидание.
     Ребёнок — `setpgid(0,0)`; родитель читает `poll`-циклом
     (POLLIN/POLLHUP/POLLERR/POLLNVAL, EINTR), после EOF не делает
     блокирующий `waitpid`, а ждёт `WNOHANG` до того же дедлайна;
     по истечении — close read-end, `kill(-pid, SIGKILL)`, reap,
     `exit_code = 124`, в `out` — `"timed out"`. Таймаут по умолчанию
     30 000 мс (медленный CUPS), override
     `BRED4_TTY_EXEC_TIMEOUT_MS` для диагностики. Хвост пайпа
     дочитывается/дренируется, иначе ребёнок встанет на полном
     пайпе; waitpid тоже с EINTR-циклом.
   - `tty_clip_exec.c`: убрать `popen` и командные строки; таблица
     фиксированных argv (`pbpaste/pbcopy`, `xclip -o/-i ...`,
     `xsel ...`), fork + `execvp` (PATH-поиск делает execvp), проба —
     read-side (неразрушающая), write — pipe в stdin. Дедлайн тот же
     (10 000 мс); `write` циклом с EINTR/partial, SIGPIPE на время
     записи игнорируется, stderr ребёнка — `/dev/null`, статус
     проверяется через `WIFEXITED/WEXITSTATUS`. Read-ветка читает
     stdout и дренирует до EOF.
   - Обновить `tty_clip_exec.h` (комментарии про popen), имена
     `s_popen_*`/`popen_*`, policy-исключение
     `check_fs_policy_tty.cmake` и `memo/facts-common.md` (popen-
     фолбэк больше не существует).
   - Hermetic-тесты спавн запрещают: автоматического теста таймаута
     нет; остаются fake-швы `tty_print_exec_set_backend`/
     `tty_clip_exec_set_backend`, их кейсы обязаны быть зелёными;
     таймаут/дедлайн — code review + ручная проверка при следующей
     живой приёмке.

5. **Прунинг истории git (без LFS).**
   - Паттерны (все refs): `src/core/lex/types/brd_lex_vm_blob_*.c`,
     `src/core/lex/types/brd_lex_vm_tables_*.c`,
     `src/core/lex/types/brd_lex_a_tables_*.c`,
     `src/core/lex/types/brd_lex_tables_*.c`,
     `src/core/brd_lex_a_tables_*.c`, `src/core/brd_lex_tables_*.c`.
     Keep-set — **все** блобы HEAD, чьи пути матчатся (75: 31 blob +
     44 small tables); их ID исключаются из strip-файла. Остальные
     313−75 блобов идут в strip.
   - `git-filter-repo` 2.47 (brew), `--strip-blobs-with-ids file
     --preserve-commit-hashes --prune-empty=never`.
     Семантика strip: изменённый file-change **удаляется**, файл в
     старом дереве отсутствует (не пустой). Старые теги/архивы
     неbuildable — это принятая цена; release-бинарники не
     затрагиваются.
   - Порядок: сначала весь код/доки этапа закоммичены, дерево чистое.
     Записать `OLD_MAIN`, `OLD_TREE=$(git rev-parse HEAD^{tree})`,
     SHAs тегов. Backup: `git bundle create
     /tmp/bred4-pre-prune-2026-12-11.bundle --all` + `git bundle
     verify`.
   - Rehearsal: `git clone --no-local . /tmp/bred4-prune` (не
     локальный hardlink-клон), прогон filter-repo в нём; проверки:
     `HEAD^{tree}` == OLD_TREE, `git rev-list --objects --all` не
     содержит strip-ID, `git cat-file -e <id>` для strip-ID падает,
     `git fsck --full`, размер pack, сборка/тесты из клона.
   - Рабочий репозиторий: filter-repo не запускаем — после rehearsal
     пушим из `/tmp/bred4-prune` (там filter-repo уже удалил
     `origin`; добавить заново). Затем рабочий репо: `git fetch
     --tags --force`, `git reset --hard origin/main`, удалить старые
     локальные теги, `git reflog expire --expire=now --all`, `git gc
     --prune=now` (или re-clone).
   - Перед push тегов — **временно отключить tag-triggered
     release-workflows** (`gh workflow disable` для `release.yml` и
     `macos-release.yml`), иначе старые теги запустят сборку
     неbuildable-деревьев; после push — включить обратно. Проверить
     tag protection.
   - Force-push — **только после явного подтверждения автора**
     (AskUserQuestion): `git remote add origin
     https://github.com/Klug76/bred4.git`; `git push
     --force-with-lease=main:$OLD_MAIN origin main`; теги —
     `--force-with-lease=refs/tags/v0.2.0:$OLD_TAG0` и т.д.
   - Ожидание: pack ≈38 МиБ не-lex пола + сжатые HEAD-lex (замерить
     на rehearsal), т.е. ~45 МиБ вместо 130; `.git` ~50 МБ. Точную
     цифру зафиксировать в facts после прогона. `git archive` HEAD
     остаётся рабочим (HEAD не тронут).

6. **Доки/факты.** `memo/facts-common.md` — итог прунинга (размер,
   re-clone/reset, старые теги, отключение release-workflow на время
   push), новый clipboard-путь; `docs/BUILD_LINUX.md` — обязательный
   re-clone/reset после force-push для старых клонов; `memo/log-macos.md`
   — запись этапа.

## 3. Файлы

| Файл | Изменение |
|---|---|
| `src/platform/win32/win_print.cpp` (LF) | −`ctx->owner`/`ascent`/`font_px` и поля |
| `src/platform/win32/win_vmem.c` (LF) | −дубль-комментарий (:14–17) |
| `src/platform/win32/win_file_io.{c,h}` (CRLF/LF) | −`win_path_equal_canonical` |
| `tests/test_recovery_win32.c` (CRLF) | тест на прямой `win_path_canonical` |
| `tests/check_fs_policy.cmake` (LF) | −правило `win_path_equal_canonical` |
| `docs/ARCHITECTURE.md` (CRLF) | −упоминание helper'а (строка 238) |
| `src/core/brd_detect.c` (LF), `brd_view.h` (CRLF) | кириллица → английский |
| `src/platform/tty/tty_keys.{c,h}` (LF/LF) | кириллица → английский |
| `win_d2d_wrap.cpp`, `render/win_edit_renderer.h`, `win_edit_input.c` (CRLF) | кириллица → английский |
| `tests/test_*.c` (CRLF/LF по файлу) | комментарии-кириллица |
| `tools/probes/wic_probe2.cpp` (LF) | комментарий |
| `CMakeLists.txt` (CRLF) | warning о выключенном Swift |
| `build.sh` (LF) | warning без Ninja на Darwin |
| `src/platform/tty/tty_print_exec.c` (LF) | poll/дедлайн, setpgid, SIGKILL, reap |
| `src/platform/tty/tty_clip_exec.{c,h}` (LF) | fork+execvp, таймаут, SIGPIPE |
| `tests/check_fs_policy_tty.cmake` (LF) | −popen-исключение/комментарии |
| `memo/facts-common.md` (CRLF) | прунинг, clipboard, re-clone |
| `docs/BUILD_LINUX.md` (LF) | re-clone/reset после force-push |
| `memo/log-macos.md` (LF) | запись этапа |
| история git | strip старых lex-блобов, force-push (по подтверждению) |

EOL сверять с `git ls-files --eol`; Serena с `line_ending: crlf`
LF-файлы переворачивает — LF-файлы править Edit/Write, после правок
`git diff --numstat`.

## 4. Проверка

- `./build.sh Debug`; `ctest -LE perf` — 75/75 + strict perf (~44 с
  `generated_lex_vm` входит в прогон); отдельно `test_tty_clip`,
  `test_print_tty`, `test_tty_app`.
- DebugAsan `ctest -LE perf` — 64/64.
- Кириллица: `git grep -n -P '[\x{0400}-\x{04FF}]' -- src/**` пуст;
  по tests/tools — только явно перечисленные data-литералы
  (`test_brd_codepages` и т.п.), комментариев нет.
- Мёртвый код: `grep` по `ctx->owner|ctx->ascent|ctx->font_px` и
  `win_path_equal_canonical` (в компилируемых исходниках/policy)
  пуст; `test_recovery_win32` зелёный.
- `tty_clip_exec.c` без `popen(`; `fs_policy_tty`/`test_hermetic`
  зелёные; fake-тесты clip/print проходят; code review
  poll/waitpid/SIGPIPE/partial-write.
- Warning Swift: конфиг без Ninja/с Makefiles печатает предупреждение;
  с Ninja — не печатает (Swift собирается).
- Прунинг rehearsal: `HEAD^{tree}` == OLD_TREE; strip-ID отсутствуют
  в `rev-list --objects --all`; `cat-file -e` падает; `fsck --full`
  чисто; bundle verify; сборка/тесты из `/tmp`-клона; размер pack.
- После force-push: `git ls-remote` совпадает с локальными SHA;
  старые клоны — reset/re-clone; `git status` чистый.
- `git ls-files --eol`/`git diff --numstat` — без переворотов EOL.

## 5. Гейты

- Debug `ctest -LE perf` + strict perf.
- DebugAsan; UBSan/TSan — по желанию (tty-код общий).
- Windows: после pull — `test.bat fast` и `gate.bat`; отдельно
  `test_print_win32`, `test_recovery_win32` (удалённые поля/helper).
- Force-push, отключение release-workflows и re-clone — только с
  подтверждением автора.

## 6. Риски

| Риск | Мера |
|---|---|
| strip заденет HEAD | keep-set всех HEAD-блобов; rehearsal + сравнение `HEAD^{tree}` |
| старые теги неbuildable | принято: файлы отсутствуют; бинарники релизов целы; release-workflows на время push выключены |
| filter-repo удалит origin/сбросит worktree | гоняем в `--no-local` клоне; origin добавляем заново; рабочий репо обновляем reset'ом |
| force-push ломает клоны | re-clone/reset после подтверждения; заметка в BUILD_LINUX/facts |
| filter-repo перепишет сообщения/пустые коммиты | `--preserve-commit-hashes --prune-empty=never` |
| poll/wait оставит зомби или зависнет | единый дедлайн, WNOHANG+EINTR, close до kill, kill группы |
| clipboard fork без shell сломает pbcopy/xclip | фиксированные argv, read-проба, SIGPIPE-игнор, stderr в /dev/null; fake-тесты |
| 15/30 с мало для медленного CUPS | default 30 с + env override |
| Windows-only правки не собраны на mac | гейт на Windows после pull; правки — удаления/комментарии |
| EOL/Serena | per-file EOL, Edit/Write для LF, `git diff --numstat` |

## 7. Приёмка

- [ ] `PrintJobContext` без мёртвых полей; дубль-комментарий,
      `win_path_equal_canonical` и его policy-правило удалены; тест
      канонизации адаптирован.
- [ ] Кириллицы в комментариях кода нет (production + tests comments +
      tools/probes); data-литералы не тронуты.
- [ ] CMake/build.sh предупреждают о пропуске Swift/GUI/tests и
      влиянии на ctest.
- [ ] `lp`/`lpstat` с общим дедлайном, kill группы, reap,
      `timed out`; clipboard — fork+execvp, PATH, без shell, с
      таймаутом и SIGPIPE-защитой.
- [ ] История: pack ~45 МБ, HEAD-tree не изменён, strip-ID нет,
      fsck чистый; release-workflows отключались; force-push после
      подтверждения; клоны обновлены.
- [ ] Debug/Asan зелёные; Windows — после pull.
