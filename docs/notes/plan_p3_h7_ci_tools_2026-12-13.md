# План: P3-гигиена, пакет H7 — CI/релиз и инструменты (2026-12-13)

Вход: `docs/notes/audit_2026-12-11.md` (P3-кластеры «CI/релиз» и
«Инструменты/прочее»), рабочие заметки аудита `%TEMP%\bred4_audit\notes.md`
(E10-4..E10-14; K3-1..K3-12), план этапа в шапке
`plan_p3_h1_docs_dead_2026-12-13.md`, handoff
`handoff/handoff-2026-12-13-211650.md`, скилл
`.agents/skills/release-windows-tag/SKILL.md` (намеренный формат релиза).
Независимый аудит плана — `audit_plan_p3_h7_ci_tools_2026-12-13.md`
(approve-with-changes: ZWJ в `gen_foo3.py` испорчен — путь менять недостаточно;
`profile.bat` ссылается на несуществующий ассет; `-KeepOut` без `Test-Path`
падает на первом прогоне; `pdf-printer` — имя, не `True`; `linux-core` уже с
таймаутом; остаток E10-4, E10-5 и K3-5 не были назначены). Ритм: план →
аудит → правки плана → коммит «план+аудит» → реализация двумя срезами → гейт →
memo.

Состояние policy-кластера на момент плана: E10-2/E10-3 и Debug-часть E10-7
закрыты `0e1fb245` (`11c69bf0`); E10-5 (hermetic-список) и остаток E10-4
(подстрочный `win_path_canonical`, нет `SHGetKnownFolderPath`/`ShellExecuteW`)
— **в этом пакете**, пункты 16 и 18. Полноты policy-списков (E10 gaps) пакет не
обещает — вынесено в «Не входит».

**Разделение среза.**

- **H7A — CI и скрипты сборки:** workflow'ы (`timeout-minutes`, инъекция
  версии через `env`, пины actions по SHA, job-level permissions, фиксация
  намеренных решений), `build.bat` (алиас `Asan`), `profile.bat`
  (`setlocal`/пути/ассет).
- **H7B — инструменты и приёмка:** `run-acceptance.ps1` + `guest/run.ps1` +
  `capture_dxgi.cpp` (K3-2/3/5/12), `sandbox_run.py` (K3-6),
  `sim_session_end.ps1` (K3-11), `gen_edit_replay.py` (K3-10),
  `probes/gen_foo3.py` (K3-9), `check_generated_tables.cmake` + `--check`
  генераторов (K3-8), mc-скрипты (K3-1/4/7).
- **H7C — policy-проверки:** `check_test_hermetic.cmake` (E10-5),
  `check_fs_policy.cmake` (остаток E10-4).

## H7A. CI/релиз и скрипты сборки

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 1 | `.github/workflows/release.yml:18-44` (`version`), `:46-77` (`windows`), `:117-127` (`publish`) | у этих трёх jobs нет `timeout-minutes`; зависший раннер держит job до 360 мин дефолта | `linux` (`:84`), `macos-release` (`:23`), `macos-core` (`:28`), `linux-core` (`:28`) таймауты уже имеют | `timeout-minutes: 5` (version), `60` (windows; MSBuild ReleaseStatic), `15` (publish) |
| 2 | `.github/workflows/release.yml:26-34` (`Resolve version`), `:36-44` (`Verify tag version`), `:68-70` (`Stage artifact`, pwsh), `:103-113` (`Package`); `.github/workflows/macos-release.yml:28-35`, `:40-44` (`Configure`), `:52-55` (`Package`) | `${{ inputs.version }}`/`${{ steps.version.outputs.version }}`/`${{ needs.version.outputs.version }}` подставляются прямо в `run:`-строки; значение приходит из `workflow_dispatch`-входа или имени тега | подстановка происходит до шелла: спецсимволы в версии ломают/интерполируют команду (release.yml с `contents: write`) | версию передавать через `env:` шага/job'а и в `run:` использовать `"$VERSION"`; выбор ветки — в bash: `if [ "${GITHUB_REF_TYPE}" = "tag" ]; then version="${GITHUB_REF_NAME#v}"; else version="$VERSION"; fi`, затем `printf 'version=%s\n' "$version" >> "$GITHUB_OUTPUT"`. Валидировать значение (`case "$version" in *[!0-9A-Za-z.+-]*\|"") exit 1;; esac`) до записи. В pwsh — `"bred4-${env:VERSION}-windows-x64.exe"`. Выражения в `with:`/`if:`/`files:`/`body:` остаются |
| 3 | все workflow'ы: `release.yml:24,51,54,73,87,109,123,130`, `macos-release.yml:26,58`, `linux-core.yml:31,43`, `macos-core.yml:31` | actions запинены подвижными мажорными тегами при `contents: write`; `permissions: contents: write` задан на весь release.yml (`:14-15`), т.е. и build-jobs с чужими actions получают write | мутабельный тег может быть перевешен (supply-chain); build-jobs write не нужен | пины по полному SHA с комментарием версии: checkout `11d5960a326750d5838078e36cf38b85af677262 # v4`, upload-artifact `ea165f8d65b6e75b540449e92b4886f43607fa02 # v4`, download-artifact `d3f86a106a0bac45b974a628896c90dbdf5c8093 # v4`, setup-msbuild `6fb02220983dee41ce7ae257b6f4d8f9bf5ed4ce # v2`, action-gh-release `3bb12739c298aeb8a4eeaf626c5b8d85266b0e65 # v2`. Job-level permissions: release.yml — workflow-level `contents: read`, у `publish` — `contents: write`; `linux-core`/`macos-core` — явный `contents: read`. Обновление пинов — вручную, с ревью |
| 4 | `.github/workflows/release.yml:134-136` (`files:`), `:137-157` (`body:`); `.github/workflows/macos-release.yml:17-18` | аудит E10-9/E10-10: mac-zip не в release, заметки захардкожены | намеренный процесс: скилл `release-windows-tag` фиксирует два ассета (Windows exe + Linux tarball), курируемый inline-body и mac artifact-only (`SKILL.md:9-13,166-167,233-234`) | поведение не менять; комментарии **над** `files:` и **над** `body:` (внутрь `body: |` нельзя — попадёт в заметки): список ассетов и блок «In this build» обновляются вручную по скиллу |
| 5 | `build.bat:13-19` | `build.bat Asan` → `BUILDDIR=build\Asan`, `CMAKE_BUILD_TYPE=Asan` (неизвестный тип, `BRED4_ASAN` не включён), а `test.bat Asan` читает `build\DebugAsan` (`test.bat:14`) — сборка и прогон расходятся | документированный путь — `build.bat DebugAsan` + `test.bat ... Asan` (AGENTS.md) | `/I "%CFG%"=="Asan"` → тот же путь, что `DebugAsan` (`BUILDTYPE=Debug`, `BUILDDIR=build\DebugAsan`, `ASANOPT=-DBRED4_ASAN=ON`); неизвестные конфиги по-прежнему получают свой каталог. Проверка — на чистом дереве (старый `build\Asan` не удаляется) |
| 6 | `profile.bat:1-3` | нет `setlocal` (`BRED4_PROFILE=1` остаётся в вызывающем шелле); запуск `.\build\bred4.exe` зависит от cwd; **ассет `.\assets\sample_minified.js` не существует** — он переехал в `assets\perf\sample_minified.js` (`012c866d`) | аудит E10-14 + B2 | `setlocal`; абсолютные пути от `%~dp0`: `"%~dp0build\bred4.exe" "%~dp0assets\perf\sample_minified.js"`. Код-онли: запуск `bred4.exe` требует явного разрешения (AGENTS.md) |

## H7B. Инструменты и приёмка

| # | Место | Сейчас | Факт | Правка |
|---|---|---|---|---|
| 7 | `tools/accept_print/run-acceptance.ps1:73`, `:254-267` (`Invoke-WinappUi`), `:259-264`/`:283-294` (EAP), `:177`/`:367` (не-ASCII), `tools/accept_print/guest/run.ps1:408-412`, `:426-430` | `build_capture.bat` вызывается без проверки кода возврата; `Invoke-WinappUi` не вызывается нигде; `$ErrorActionPreference` восстанавливается без `try/finally` (2 места в host, после удаления мёртвой функции остаётся 1; 2 в guest); комментарии `:177` («howto В§4») и `:367` («§3/§4») не-ASCII в BOM-less ps1 (PowerShell 5.1 читает ANSI) | K3-12 | проверять `$LASTEXITCODE` после `build_capture.bat` (`throw` с кодом); удалить `Invoke-WinappUi`; обернуть вызовы с подменой EAP в `try { ... } finally { $ErrorActionPreference = $old }`; заменить не-ASCII на `section 4`/`section 3/4` — файл остаётся ASCII |
| 8 | `tools/accept_print/run-acceptance.ps1:52-64` | при `-KeepOut` старый `out\result.txt` не удаляется, и `if (Test-Path $result) { throw }` валит повторный прогон | K3-2; `result.txt` пишется `Set-Content` и закрыт (`guest/run.ps1:259`), живую песочницу ловит отдельная проверка процессов (`:171-175`), а не этот throw | при `-KeepOut`: `if (Test-Path $oldResult) { Remove-Item $oldResult -Force -ErrorAction Stop }` — с `Test-Path`, иначе первый прогон падает на отсутствующем файле; последующий `if (Test-Path $result) { throw }` убрать (становится мёртвым) |
| 9 | `tools/accept_print/guest/run.ps1:473-510` (`Invoke-Smoke`), `:495` (`pdf-printer=` + имя), `tools/accept_print/run-acceptance.ps1:355-364`, `:393` | guest всегда `exit 0`; флаги пишутся в `result.txt`; host печатает файл и выходит 0, если файл свежий | K3-3: smoke не может провалиться. Поле `pdf-printer=` содержит имя принтера или пусто — **не** `True` | host в `-Smoke` разбирает `result.txt`: `winrt-app=False`/`gdi-app=False` → предупреждение и `$failCode = 4`; при непустом `pdf-printer=` — `cli-winrt-ok=False`/`cli-gdi-ok=False` → `$failCode = 4` (нет принтера → CLI-пропуск легитимен). `*-print-ui` остаётся информационным (тайминг холодного старта) |
| 10 | `tools/accept_print/sandbox_run.py:37-52`, `:54-64` | `--lock-wait` без значения/нечисловой → `IndexError`/`ValueError`; потеря heartbeat'а только печатается, прогон продолжается без лока | K3-6; `heartbeat()` при потере возвращает False (wsb_lock.py:237-254), `release()` токен-безопасен (:256-267) | `--lock-wait` поддерживает только форму «флаг + значение» (равенство документировать как неподдерживаемое); парсить `try/except`, отвергать отсутствие значения, `NaN`/`inf`/отрицательные → stderr + `return 2`. Потеря heartbeat'а: запомнить `lock_lost` и **дослушать** харнесс (его `finally` закрывает песочницу; `TerminateProcess` на Windows оставил бы VM и нарушил single-instance lock), затем вернуть `5` с сообщением; код 5 дописать в docstring |
| 11 | `tools/sim_session_end.ps1:41-44`, `:100-121` | `SendMessage` без таймаута (зависшее окно вешает скрипт), результаты отброшены (`WM_QUERYENDSESSION` может вернуть 0) | K3-11; recovery-запись синхронна в обработчике (`win_main.c:1331-1336`) и может быть большой (~768 МБ, `win_recovery.c:43`) — 5 с недостаточно | `SendMessageTimeout` (`SMTO_ABORTIFHUNG`, `SetLastError=true`, `out IntPtr lpdwResult`) с `-TimeoutMs` (по умолчанию 60000): вызов не удался/таймаут → сообщение + `exit 3`, отличать от легитимного 0 по `GetLastWin32Error`; `WM_QUERYENDSESSION` вернул 0 → предупреждение + `exit 3`; `-List` не трогать (нет окон → `exit 1` до ветки, как сейчас) |
| 12 | `tools/gen_edit_replay.py:317-322` (код), `:410-412` (help) | help `--revs`: «edit steps per case, starting at the oldest commit that touches the file»; код берёт `rev-list --reverse --max-count N+1 HEAD -- path` — **последние** N+1 коммитов, а `--from-sha` — окно вперёд от указанного коммита | K3-10 | переписать help: `--revs` — число шагов; база — самый старый из последних `revs+1` коммитов, касающихся файла; `--from-sha` — начать окно с этого коммита (окно вперёд) |
| 13 | `tools/probes/gen_foo3.py:3`, `:24-27` | пишет `assets/foo3.txt` по абсолютному пути (затеняет `assets/render/foo3.txt`: `test_asset_paths.h:19-22` ищет `""` раньше `render/`); **и собирает skin-tone ZWJ неправильно**: `ZWJ([base, skin, laptop])` вставляет ZWJ между базой и модификатором; корректно `base + skin + ZWJ + laptop` | K3-9 + B1: текущий генератор даёт 679 байт против 673 в трекнутом файле (первое расхождение — байт 306); render-тесты читают `assets/render/foo3.txt` (`test_render_win32.c:322,614,731`) | исправить обе последовательности (`"\U0001F469\U0001F3FB\u200D\U0001F4BB"`, `"\U0001F9D1\U0001F3FE\u200D\U0001F4BB"`), путь — `probes/gen_foo3.py` → `parents[2]/"assets"/"render"/"foo3.txt"`; после прогона `git status` чист (673 байта), прогнать render-тесты |
| 14 | `tests/check_generated_tables.cmake:23-32`; `tools/gen_schemas.py`, `tools/gen_encoding_samples.py`, `tools/gen_perf_assets.py`, `tools/gen_test_font.py` | `generated_tables` проверяет 6 генераторов; не проверяются gen_schemas/gen_encoding_samples/gen_perf_assets (нет `--check`), gen_test_font (есть `--check`, не подключён); gen_width_table намеренно вне ctest (fontTools + `%WINDIR%/Fonts/consola.ttf`) | K3-8; все четыре выхода детерминированы и сейчас совпадают с трекнутыми (проверено: 533243/131078/959/264117 байт) | добавить `--check` в три генератора: собрать результат в память, сравнить с файлом (текст — с LF-нормализацией, бинарные фикстуры — побайтно), `exit 1` при расхождении; в `generated_tables` подключить все четыре; комментарий об исключении gen_width_table |
| 15 | `mc_br4_setup.sh:8-16`; `mc_mcedit_setup.sh:65-75`; `:47-64`/`:40-63` | sourced-детект только `BASH_SOURCE`: в zsh `sourced=0` → `set -eu` остаётся в интерактивном шелле и `EDITOR` не экспортируется (K3-1); каждый re-run перезаписывает `.bak`, `mv` заменяет inode/mode/владельца/symlink (K3-4); `--clean-rc` удаляет любую строку, содержащую `export EDITOR=br4`, и оставляет добавленную `export PATH="$HOME/.local/bin:$PATH"` (K3-7) | скрипты запускаются через `sh` и сорсятся из bash/zsh; точные добавленные строки — `export EDITOR=br4` и `export PATH="$HOME/.local/bin:$PATH"` (`:66-72,100-102`) | sourced-детект: `BASH_SOURCE`/`$0` для bash + `case "${ZSH_EVAL_CONTEXT:-}" in *:file) sourced=1;; esac` для zsh; POSIX `sh`-сорсинг не детектируется — задокументировать «bash/zsh» в шапке. `.bak` — только если нет (`[ -f ] \|\| cp -p`). Запись — `cat tmp > ini` + `rm -f tmp` (in-place: symlink/mode/owner сохраняются) для ini **и** для rc-файлов. `--clean-rc` — `grep -vxF` по двум точным строкам; CRLF-строки не матчатся — записать в шапке |
| 16 | `tests/check_test_hermetic.cmake:22-54` | после `0e1fb245` запрещены QPC/Sleep/буфер обмена, но нет `GetForegroundWindow`, `GetKeyboardState`, `GetCursorPos` и реального времени (`time(`, `clock_gettime`, `gettimeofday`, `GetTickCount(64)`); комментарий обещает «test_now_ms — единственный wall-clock seam» | E10-5 | добавить фокус-API в `forbidden`; real-time — в `clock_forbidden` с identifier-boundary (`(^\|[^A-Za-z0-9_])time\\(` и т.п.), владельцы-исключения: `test_timing.h`, `utest.h`, `ubench.h`, `probe_*` (уже исключаются по имени), `test_edit_replay_data.c` (data-only). Прогнать `test_hermetic`; ложные хиты в probe-файлах не ловятся (они под именем `probe_`) |
| 17 | `tools/accept_print/guest/capture_dxgi.cpp:77-92`, `:168-170` | `CreateDIBSection` может вернуть NULL — `bits` разыменовывается без проверки; `dev.As(&dxgi_dev)` не проверен, `dxgi_dev->GetAdapter` идёт следом | K3-5 | проверять `bits == NULL` → сообщение + `return`/`exit 1`; проверять `FAILED(dev.As(...))` до `GetAdapter` |
| 18 | `tests/check_fs_policy.cmake:157` (`string(FIND ... win_path_canonical)`), `:68-...` (deny-list) | подстрочный поиск `win_path_canonical` ловит и комментарий/похожее имя; в списке нет `SHGetKnownFolderPath`/`ShellExecuteW` | остаток E10-4 | canonical-проверка через `policy_calls_in` (identifier-boundary, как остальные API); добавить `SHGetKnownFolderPath(`, `ShellExecuteW(`, `ShellExecuteExW(` в `fs_api_calls`; прогнать `fs_policy` |

## Тесты и проверки

- **YAML workflow'ов:** PyYAML и actionlint локально отсутствуют (проверено);
  валидация — после push через `gh workflow view release.yml|macos-release.yml|linux-core.yml|macos-core.yml`
  (серверный парсер GitHub отклоняет битый YAML); фактический прогон — на
  следующем теге. Дополнительно: `gh api repos/<o>/<r>/git/commits/<sha>` для
  всех пяти пинов (все резолвятся в названные теги).
- **Дубликат ключа:** после правки `timeout-minutes` в `linux-core.yml` не
  дублировать (там он уже есть с `0e1fb245`/исходного файла); проверить
  `grep -c timeout-minutes` по каждому job.
- **build.bat Asan:** на чистом дереве (без `build\Asan`)
  `MSYS_NO_PATHCONV=1 cmd /c build.bat Asan` создаёт только
  `build\DebugAsan` (с `BRED4_ASAN=ON`), затем `test.bat core Asan` зелёный.
- **profile.bat:** код-онли — запуск `bred4.exe` требует явного разрешения
  (AGENTS.md); проверяется чтением (пути от `%~dp0`, ассет существует:
  `assets\perf\sample_minified.js`).
- **PowerShell-скрипты:** синтаксис без исполнения —
  `powershell -NoProfile -Command "$e=$null; [void][System.Management.Automation.Language.Parser]::ParseFile('<path>',[ref]$null,[ref]$e); $e.Count"`
  (переменную инициализировать до `[ref]`) для `run-acceptance.ps1`,
  `guest/run.ps1`, `sim_session_end.ps1`; `sim_session_end.ps1 -List` — только
  `EnumWindows` (без bred4 ожидается `exit 1`). Полный прогон sandbox-приёмки —
  на машине автора, не в гейте.
- **sandbox_run.py:** `python -I tools/accept_print/sandbox_run.py --lock-wait`
  → код 2; `--lock-wait abc`, `--lock-wait nan`, `--lock-wait 1e999` → код 2
  (без захвата лока). `--lock-wait=120` документированно не поддерживается.
- **Генераторы:** `python -I tools/gen_schemas.py --check`,
  `gen_encoding_samples.py --check`, `gen_perf_assets.py --check`,
  `gen_test_font.py --check` зелёные; `ctest -R 'generated_tables'` зелёный;
  `python -I tools/probes/gen_foo3.py` — `git status` чист (673 байта),
  затем `test_render_win32` (Debug) зелёный.
- **mc-скрипты (WSL, Ubuntu-24.04):** `HOME=$(mktemp -d)`;
  `bash -c '. ./mc_br4_setup.sh; echo $-'` — без `e`, `EDITOR=br4`;
  `zsh -c '. ./mc_br4_setup.sh'` — то же (K3-1); повторный запуск не
  перезаписывает `.bak` первой версии; `mc_mcedit_setup.sh --clean-rc`
  удаляет только точные строки (проверить, что `export EDITOR=br4vim`
  остаётся); после `cat tmp > ini` symlink/режим ini сохранены.
- **Policy:** `ctest -R 'core_pure|core_layers|fs_policy|test_hermetic'`
  (Windows: `fs_policy`; tty/mac-варианты — `gate.bat` preflight); после
  добавления токенов убедиться, что текущий код чист.
- **Windows-гейт:** `MSYS_NO_PATHCONV=1 cmd /c build.bat Debug` +
  `test.bat fast`; в конце `gate.bat` (74 blocking + skip-check + perf 4/4).
  C-код не меняется, но гейт обязателен по ритму.

## Не входит в H7

- **E10-1/E11-3** (жёсткие wall-clock assert'ы в fast-тестах) — H8.
- **Реплей-корпус** (8 кейсов/43 шага, undo_check=0 на 22 шагах, нет
  `REPLAY_SELECT_BLOCK`/`REPLAY_UNDO`) — H8.
- **Gaps CI** (нет job'ов для slow/perf/sanitizer, замороженные push-триггеры
  linux-core/macos-core) — осознанно; в handoff.
- **Полнота policy-списков** (E10 gaps: «lists have no completeness check»,
  `make_lex_a_golden --check` вне ctest) — отдельный пакет, в handoff.
- **gen_width_table.py --check** — fontTools + Consolas, Windows-only, ручная
  регенерация (`facts-common.md`).
- **Полный прогон Windows Sandbox acceptance** — на машине автора; здесь только
  code-only правки с парсер-проверкой.

## Риски

- #2: `env`-индирекция меняет только способ передачи строки; формат
  `$GITHUB_OUTPUT` и шаг verify сохраняются. Валидация версии отсекает
  переводы строк/пробелы; легитимные значения (`0.2.5`, `0.0.0-dev`) проходят.
- #3: пины на SHA фиксируют текущие версии; обновление — вручную с ревью.
  Job-level `permissions: contents: read` не меняет поведение build-jobs.
- #9: политика smoke-гейта строгая к `*-app`; холодный первый проход может дать
  ложный провал — это видно и повторяемо (smoke — ручной инструмент).
  `PrintUi` не гейтится; CLI гейтится только при непустом `pdf-printer=`.
- #10: потеря heartbeat'а при TTL 45 мин/интервале 5 мин означает длительную
  остановку или захват лока — прогон дослушивается ради `finally`-уборки
  песочницы, но код возврата 5 сигнализирует о невалидном прогоне.
- #11: таймаут 60 с покрывает синхронную запись recovery вплоть до ~768 МБ;
  параметр `-TimeoutMs` позволяет поднять вручную.
- #13: исправление ZWJ меняет только probes-генератор; трекнутый fixture
  остаётся байт-в-байт (673 байта) — проверяется `git status`.
- #15: `.bak` «только если нет» может сохранить старую копию с прошлого
  запуска (осознанно); `cat >` теряет атомарность rename, но сохраняет
  symlink/mode/owner, что важнее для rc/ini; CRLF-строки `grep -xF` не матчит.
