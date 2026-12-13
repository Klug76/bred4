# Аудит плана P3-H7 (CI/релиз и инструменты) (2026-12-13)

**Вход:** `docs/notes/plan_p3_h7_ci_tools_2026-12-13.md`.
**Метод:** независимый read-only аудит отдельным агентом; сверены четыре
workflow'а, `build.bat`/`test.bat`/`profile.bat`, acceptance-скрипты
(host/guest), `capture_dxgi.cpp`, `sandbox_run.py` + `wsb_lock`, `sim_session_end.ps1`,
`gen_edit_replay.py`, `gen_foo3.py`, генераторы и `check_generated_tables.cmake`,
mc-скрипты, policy-файлы. Рабочие файлы не менялись.
**Вердикт: approve-with-changes** — пять пунктов в исходной формулировке не
работали (два испортили бы цель), два findings были назначены H7 без work item.

## Blocker

1. **#13: `gen_foo3.py` собирает skin-tone ZWJ неверно.** `ZWJ([base, skin,
   laptop])` вставляет U+200D между базой и модификатором; корректно
   `base + skin + ZWJ + laptop`. Текущий генератор даёт 679 байт против 673 в
   трекнутом `assets/render/foo3.txt` (первое расхождение — байт 306); смена
   только пути перезаписала бы корректный fixture испорченным и затронула
   render-тесты (`test_render_win32.c:322,614,731`). **Правка:** починить обе
   последовательности, затем регенерировать и подтвердить 673 байта.
2. **#6: `profile.bat` ссылается на несуществующий ассет.** `012c866d` перенёс
   `assets/sample_minified.js` в `assets/perf/sample_minified.js`; предложенный
   `%~dp0assets\sample_minified.js` всё равно не существует. **Правка:**
   `%~dp0assets\perf\sample_minified.js`.
3. **#8: `-KeepOut` с `Remove-Item ... -ErrorAction Stop` без `Test-Path`
   падает на первом прогоне** (`ItemNotFoundException`), а при таймауте до
   записи `result.txt` — на любом. Механизм «файл занят живой песочницей»
   неверен: `result.txt` пишется `Set-Content` и закрыт; живость ловит
   проверка процессов (`:171-175`). **Правка:** `if (Test-Path $oldResult)`;
   последующий `if (Test-Path $result) { throw }` удалить.
4. **#9: `pdf-printer` — имя принтера, не `True`.** Гость пишет
   `pdf-printer=` + имя или пусто (`guest/run.ps1:495`). Условие
   «при `pdf-printer=True`» никогда не срабатывало бы. **Правка:** непустая
   проверка поля.
5. **#1: `linux-core.yml` уже имеет `timeout-minutes: 30`.** Дубликат ключа —
   в лучшем случае no-op, в худшем ошибка валидации. **Правка:** только три
   job'а release.yml (version/windows/publish).

## Major

6. **#2: пропущены два in-`run:` сайта** — `release.yml:70` (`Stage artifact`,
   pwsh) и `macos-release.yml:43` (`Configure`), поэтому цель «без выражений в
   `run:`» не достигалась. Плюс пример `printf` был двусмыслен на tag-пути:
   писать надо выбранное локальное значение (`version="${GITHUB_REF_NAME#v}"`),
   иначе verify сравнит тег с `0.0.0-dev`. Выражения в
   `with:`/`if:`/`files:`/`body:` не трогать; в pwsh —
   `"bred4-${env:VERSION}-windows-x64.exe"`.
7. **#7: неверные счёта и второй не-ASCII.** В host **два** EAP-сайта
   (`:259-264`, `:283-294`), после удаления мёртвой `Invoke-WinappUi` остаётся
   один; в guest два (`:408-412`, `:426-430`). Не-ASCII — `:177` и **`:367`**
   (оба надо заменить, иначе файл не ASCII). Мёртвость `Invoke-WinappUi`
   подтверждена.
8. **#10: terminate/kill на Windows — не ступенчато.** Оба —
   `TerminateProcess`; убийство `powershell.exe` обходит `finally`-уборку
   песочницы (`:365-392`) и оставляет VM при возврате 5, ломая single-instance
   lock. `wsb_lock.release()` токен-безопасен, но уборка — нет. **Правка:**
   дослушать харнесс (уборка в `finally`) и вернуть 5; `heartbeat()` — одиночный
   сигнал, возможна транзиентная потеря.
9. **#11: 5 с — не «заведомо больше».** Обработчик `WM_QUERYENDSESSION`
   синхронно пишет recovery (`win_main.c:1331-1336`), объём до ~768 МБ
   (`win_recovery.c:43`); на медленном диске больше 5 с → ложный `exit 3`.
   **Правка:** `-TimeoutMs` с дефолтом 60000, `SetLastError=true` и
   `GetLastWin32Error` для отличия таймаута от легитимного 0.
10. **Проверка синтаксиса ps1 написана неверно:** `[ref]$e` без
    инициализации даёт `[ref] cannot be applied...` и печатает `0`, т.е.
    молчаливый успех. Инициализировать `$e = $null`. PyYAML и actionlint
    локально отсутствуют — валидация YAML фактически только после push
    (`gh workflow view`).
11. **Scope: E10-5 и K3-5 не имели work item.** E10-5 назначен H7, но
    `check_test_hermetic.cmake` не был в плане (нет `GetForegroundWindow`,
    `GetKeyboardState`, `GetCursorPos`, real-time API). K3-5
    (`capture_dxgi.cpp`: NULL `bits`, неchecked `dev.As`) — тоже.
12. **«Policy-кластер закрыт» неточен.** E10-2/E10-3 и Debug-часть E10-7
    закрыты `0e1fb245`/`11c69bf0`, не `5fd2e4c7`/`05eff58e`; E10-4 закрыт не
    полностью: `check_fs_policy.cmake:157` — подстрочный `FIND`, нет
    `SHGetKnownFolderPath`/`ShellExecuteW`.
13. **Permissions не минимизированы:** `contents: write` на весь release.yml
    (`:14-15`) — build-jobs с чужими actions получают write; пины это
    смягчают, но не убирают. **Правка:** workflow-level read, write только у
    `publish`; явный read в linux/macos-core.

## Minor

14. Ссылки: `version` job — `:18-44`; EAP `:259-264`; не-ASCII `:177`/`:367`;
    `gen_edit_replay.py` код — `:317-322`; `sim_session_end.ps1 -List` без
    bred4 → `exit 1` до ветки (ожидание проверки).
15. #8: throw после удаления становится мёртвым; #9: `*-app=False` возможен от
    холодного старта (warmup 10 с + Wait-MainWindow 20 с) — в риски.
16. #10: `--lock-wait=120` не поддерживается (задокументировать); `NaN/inf`
    не валидируются (`inf` ждёт вечно); код 5 свободен.
17. #14: побайтное сравнение для бинарных фикстур, LF-нормализация для текста;
    текущие выходы совпадают (533243/131078/959/264117 байт); gen_width_table
    исключён легитимно (fontTools, Consola).
18. #15: zsh-детект — `case "${ZSH_EVAL_CONTEXT:-}" in *:file)`;
    POSIX `sh`-сорсинг не детектируется — документировать bash/zsh;
    `cat >` применить и к rc-перезаписи; `grep -xF` не матчит CRLF.
19. #4: комментарии ставить **над** `files:`/`body:`, иначе попадут в заметки.
20. #5: старый `build\Asan` не удаляется — проверка на чистом дереве;
    #6: `call profile.bat` запускает exe — не «код-онли» проверка, нужен
    явный разрешённый запуск (в план — только чтение и пути).

## Без находок

- #1: единственные job'ы без таймаутов — release `version`/`windows`/`publish`;
  5/60/15 разумны.
- #2: `env`-индирекция и `GITHUB_REF_TYPE`-ветвление корректны для tag и
  dispatch; `$GITHUB_OUTPUT`-формат верный.
- #3: все пять SHA резолвятся в названные теги (`git ls-remote`), других
  третьих actions нет.
- #4: скилл фиксирует два ассета, inline-body и mac artifact-only; комментарии —
  правильное закрытие.
- #5: расхождение `build.bat Asan`/`test.bat Asan` реально; алиас совпадает с
  `test.bat:14` и AGENTS.md.
- #6: `setlocal` и `%~dp0` — верный паттерн (путь ассета — blocker 2).
- #7: `build_capture.bat` без проверки кода; `Invoke-WinappUi` мёртв.
- #9: guest всегда `exit 0`; host даёт только 0/2/3; набор ключей `result.txt`
  подтверждён.
- #11: семантика `WM_QUERYENDSESSION` (0 = veto) и `SMTO_ABORTIFHUNG` верны;
  `-List` сохраняем.
- #12: help не соответствует `rev-list --reverse --max-count N+1`.
- #13: hardcoded-путь и порядок `""`→`render/` подтверждены; fixture трекнут.
- #14: четыре генератора детерминированы и совпадают с файлами.
- #15: bash-only детект, `.bak` и потеря метаданных `mv` реальны; точные строки
  для `--clean-rc` подтверждены.

## Внесено в план

Блокеры 1–5, major 6–13, minor 14–20 внесены в
`plan_p3_h7_ci_tools_2026-12-13.md`: переписаны пункты #1, #2, #3, #6, #7, #8,
#9, #10, #11, #13; добавлены #16 (E10-5 hermetic), #17 (K3-5 capture_dxgi),
#18 (остаток E10-4); уточнены проверки (инициализация `$e`, post-push
`gh workflow view`, чистый `build\DebugAsan`, `-List` → exit 1) и риски.
План после правок реализуем как есть.
