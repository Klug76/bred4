# Аудит плана C1 (CI-джобы slow/perf/sanitizer) (2026-12-14)

**Вход:** `docs/notes/plan_c1_ci_gates_2026-12-14.md`.
**Метод:** независимый read-only аудит отдельным агентом; сверены
`.github/workflows/{linux-core,macos-core,macos-release,release}.yml`,
`CMakeLists.txt` (санитайзер-блоки, регистрация тестов, метки), локальные
ctest-деревья `build`, `build/DebugAsan`, `build/TSan`, `build/UBSan`,
`tests/test_timing.h`, `tests/test_brd_doc.c`, `tests/mac_perf.swift`,
`gate.bat`, `build.sh`, `docs/BUILD_LINUX.md`, `memo/facts-*.md`,
состояние GitHub (`gh workflow list --all`, `gh run list/view`, логи
последнего прогона) и образы раннеров. Рабочие файлы не менялись.
**Вердикт: approve-with-changes** — разбиение по меткам, команды ctest,
санитайзер-конфиги и включение workflow в целом верны; но валидация может
прогнать старый YAML, `continue-on-error` выбран на неверном уровне,
mac-часть трижды пересобирает Swift-дерево, а обновление фактов не
покрывает `facts-common`/`BUILD_LINUX` и уже устаревшие CI-факты.

## Blocker

Не найдено: C1A/C1B реализуемы, метки и санитайзер-флаги сходятся с
репозиторием.

## Major

1. **C1C не гарантирует, что dispatch увидит новый YAML.** `gh workflow run
   linux-core.yml --ref main` исполняет файл с `origin/main`, а C1C
   (`plan_c1_ci_gates_2026-12-14.md:56-68`) не требует push и сверки ref.
   Локальный `main` сейчас **позади** `origin/main` на 2 коммита
   (`c0691a0`, `006432c`; `git status -sb` → `behind 2`), поэтому правка,
   сделанная без pull/push, либо не запушится, либо validation пойдёт по
   старому workflow (один `core`-джоб, `-LE perf`) и «подтвердит» не то.
   **Правка:** перед правками `git pull --ff-only`; после реализации —
   commit + push; затем сверить `git rev-parse HEAD` с `git rev-parse
   origin/main` (или `gh api repos/Klug76/bred4/contents/.github/workflows/linux-core.yml?ref=main`)
   и только после этого `gh workflow enable` + `gh workflow run`. В C1C
   добавить явный шаг «push и сверка ref».

2. **`continue-on-error: true` на job-уровне не даёт «жёлтый perf» и
   маскирует падение configure/build.** `plan:32,65` ставит
   `continue-on-error` на job. По семантике GitHub job-level превращает
   провал job в успех **workflow**, но сама job остаётся failure (красной);
   кроме того, job-level гасит и падение cmake-конфигурации/сборки в
   perf-джобе, хотя локальный гейт (`gate.bat:17`) делает non-blocking
   только сам ctest-проход после успешной сборки. **Правка:** оставить
   job блокирующим, а `continue-on-error: true` поставить на шаг
   `ctest -L perf` (при желании — с `if: always()`, если perf должен
   отрабатывать после падения других шагов того же job); добавить
   `--output-on-failure` (в плане его нет ни в одной команде, а в текущих
   workflow он есть: `linux-core.yml:53`, `macos-core.yml:46`); в C1C
   ожидать красный шаг/зелёный job и зелёный run, а не «жёлтый perf».

3. **C1D обновляет не все CI-факты; часть уже устарела.** План правит
   только `facts-macos` (`plan:71-77`), но те же CI-факты лежат в
   `memo/facts-common.md` и `docs/BUILD_LINUX.md`, а счётчики не совпадают
   с текущим деревом:
   - `memo/facts-macos.md:41`: «46/46 passed» неверно уже для прогона
     46071027558 (27.11) — в логе `100% tests passed out of 47`,
     ctest 23.62 с, job 1m10s; `ubuntu-latest` там же назван «24.04», а лог
     прогона показывает `ubuntu26`/`cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0`;
     строка «выгружает артефакт» должна уточнить, что артефакт остаётся
     только у `core`-джоба.
   - `memo/facts-macos.md:40`: mac core больше не `-LE perf`; описать
     `core` (без perf/slow), `slow`, `perf` и non-blocking perf. Там же
     «Windows CI ... 0 запусков (тегов нет)» неверно: ручной
     `workflow_dispatch` release.yml 48772027200 (11.12) был и прошёл
     (`version` 6 с, `windows` 3m36s, `linux` 3m4s).
   - `memo/facts-macos.md:452-453`: санитайзер-деревья «64/64» устарели;
     на mac свежий sanitizer-набор — **66** (включая `fs_policy_mac`;
     62 core + 3 slow + 1 perf), на Linux — **64** (61 core + 3 slow;
     `fs_policy_mac` не регистрируется, perf исключён). Локальные
     `build/TSan`/`UBSan` по 65 — устаревшие конфигурации без
     `policy_selftest`.
   - `memo/facts-common.md:323-325`: `linux-core.yml` назван «ubuntu-latest
     (24.04)»; фактически раннер уже 26.04 (подтверждено логом
     46071027558). Счётчик 63/63 — исторический прогон 11.12; текущий
     Linux-набор — 64 блокирующих / 65 с perf.
   - `docs/BUILD_LINUX.md:15`: «собран на Ubuntu 24.04» → 26.04
     (`ubuntu-latest`); заявленный glibc-пол 2.34 пока верен (в
     скачанном артефакте 46071027558 максимум символов — `GLIBC_2.34`),
     но это надо либо проверять после каждой миграции раннера, либо
     закрепить `ubuntu-24.04` (см. п. 5).
   - `docs/BUILD_LINUX.md:102`: «63/63 блокирующих (64 записи с perf)» →
     64/64 (65 с perf) и ссылка на новый split джобов.
   - Попутно: `memo/facts-macos.md:39` утверждает «`-Wall -Wextra` без
     `-Werror`», но `CMakeLists.txt:152-157` включает `-Werror`, и он
     применяется к `bred4_core_objs` (`:335`) и тестам; факт устарел.
   **Правка:** добавить эти файлы/строки в C1D, записать в факты точные
   счётчики (Linux 65 = 61 core + 3 slow + 1 perf; mac 78 = 73 + 3 + 2),
   новый состав джобов, состояние «enabled для dispatch», ID/время
   прогонов и версию раннера.

4. **Три mac-джоба пересобирают одно и то же Swift-дерево трижды.**
   `plan:44-54` осознанно оставляет три job, но каждый `cmake --build`
   на mac собирает все 491 цель, включая 12 Swift-таргетов; прогон
   macos-release 47208194532 (03.12, `macos-26-arm64`) — 7m4s на
   build+test+package. При этом perf-тест `test_perf_mac_strict` занимает
   ~0.45 с (факт M9.8b), а `test_brd_doc_perf` — секунды; отдельный perf-job
   строит дерево только ради них. Три job — это ~18–21 runner-минут и три
   слота очереди macos-latest (arm64, 3 vCPU) вместо ~7–8 минут одного.
   Репозиторий публичный, минуты стандартных раннеров не тарифицируются,
   поэтому тезис плана «Linux дешевле mac-раннеров» (`plan:21`) для
   текущего состояния неверен — ограничение в очереди/слотах, а не в
   деньгах. **Правка:** один mac-job: build один раз, блокирующий
   `ctest -LE perf` (core+slow), затем `ctest -L perf --repeat
   until-pass:3` с `continue-on-error` на шаге и `if: always()`; отдельные
   job'ы оставить только если параллельный фидбэк важнее расхода слотов.
   Минимальный вариант — слить `slow` в `core`, оставив perf отдельным.

5. **`ubuntu-latest` уже 26.04, а glibc-пол Debug-артефакта нигде не
   закреплён.** Текущий workflow (`linux-core.yml:30`) и план используют
   `ubuntu-latest`; README раннеров и лог 46071027558 подтверждают
   Ubuntu 26.04 (GCC 15.2). Артефакт `br4-linux-x64` сейчас имеет максимум
   `GLIBC_2.34`, но следующая смена образа/тулчейна может его поднять, а
   `docs/BUILD_LINUX.md:15` и `memo/facts-common.md:323` обещают 2.34.
   **Правка:** для артефакт-джоба либо закрепить `ubuntu-24.04` (как
   release уже закреплён на 22.04 ради 2.35), либо добавить в job проверку
   максимального `GLIBC_*` символа и явно записать, что Debug-артефакт
   следует за `ubuntu-latest`.

## Minor

6. **C1A: «5 джобов» против фактических 6.** Заголовок
   `plan:23` считает матрицу одним пунктом, а C1C (`plan:61-62`) ждёт
   6 job'ов. Переписать заголовок в «6 джобов (4 job-блока, матрица ×3)»
   или аналогично.

7. **TSan и slow-тесты: запас по `TIMEOUT 300` не проверен.** Санитайзеры
   гоняют `-LE perf`, то есть 3 slow-теста; у `test_brd_doc_stress`
   `TIMEOUT 300` (`CMakeLists.txt:967-969`), локально TSan-стресс — 76 с
   (факт 09.12), Linux Debug — 17.4 с (лог 46071027558). На 4-vCPU
   ubuntu-latest запас, вероятно, есть, но первый прогон надо измерить;
   фолбэк — поднять `TIMEOUT` slow-тестов или вынести стресс из TSan в
   отдельный job с явным таймаутом, а не считать таймаут «дефектом кода».
   То же для `test_brd_soak` и `generated_lex_vm`.

8. **Матрица санитайзеров требует явного маппинга.** Из
   `matrix.sanitizer: [asan, ubsan, tsan]` нельзя собрать
   `-DBRED4_ASAN=ON` выражением `-DBRED4_${{ matrix.sanitizer }}`:
   опции CMake — в верхнем регистре, а функции `toUpperCase` в выражениях
   GitHub нет. Использовать `matrix.include` с полями `name` и `cmake_opt`
   (`-DBRED4_ASAN=ON` и т.д.) и подставлять только статическую константу
   (`${{ matrix.cmake_opt }}`) либо `env`; `fail-fast: false` уже в плане.

9. **Артефакт/права not changed, но их надо явно сохранить.** У
   `core`-джоба остаются `if-no-files-found: error` и имя
   `br4-linux-x64`; `slow`/`perf`/санитайзеры артефактов не грузят;
   `permissions: contents: read` достаточно для upload-artifact
   (дополнительный `actions: write` не нужен). В плане это описано как
   «как сейчас», но для реализации стоит зафиксировать явно.

10. **Нет `concurrency`.** Два ручных dispatch подряд поставят 12
    Linux-job'ов; для dispatch-only это не блокер, но
    `concurrency: {group: linux-core-${{ github.ref }}, cancel-in-progress: false}`
    (или `true`) убирает лишнюю очередь. То же для mac.

11. **Валидация через `gh workflow list` слабее, чем нужно.** Список
    покажет регистрацию, но не ошибки конкретного job'а; после push
    полезнее `gh workflow view linux-core.yml`, затем
    `gh run list --workflow=linux-core.yml --limit 1 --json databaseId`
    (ID для `gh run watch`) и `gh run view <id> --log-failed`. Токен
    проверен: `repo`+`workflow`, права admin на репозиторий есть;
    `gh workflow enable "Linux core"` по имени корректен.

12. **Описание release.yml в состоянии плана неточно.** `plan:14-15`
    приписывает release.yml `-L core -LE slow` + policy; это windows-job
    (`release.yml:77-81`), а linux-job гоняет `-LE perf`
    (`release.yml:117-118`), то есть включая slow. Для границы «release
    не трогаем» это не критично, но состояние надо описать точно.

13. **Не зафиксировано конечное состояние `Linux core`.** C1C включает
    workflow, но не говорит, остаётся ли он enabled после валидации или
    возвращается в `disabled_manually`. C1D обещает «workflow снова
    enabled для dispatch» (`plan:73-74`); записать это как решение и
    отразить в фактах (плюс команду обратного disable).

14. **Skip-политика локального гейта не перенесена.** `gate.bat:15-16`
    после ctest проверяет JUnit на skip'ы (`check_ctest_skips.cmake`),
    а CI-джобы этого не делают. Сейчас на Linux/mac нет тестов с
    `SKIP_RETURN_CODE` (они только у win32-тестов), поэтому это не
    текущий дефект; но если C1 заявляет «паритет с локальным гейтом»,
    стоит либо добавить `--output-junit` + проверку, либо записать, что
    skip'ов на этих платформах не бывает.

15. **Состав Linux `core` описан неточно.** `test_render_glyphs` имеет
    метку `fast;win32` (`CMakeLists.txt:1017`), но собирается и на Linux,
    поэтому входит в core (61 тест), а не только «fast+policy+tty»
    (`plan:30`). На поведение не влияет, но счётчик и описание стоит
    поправить.

16. **Mac-базовая линия может дать несвязанные падения.** Последний
    прогон macos-core — 18.11; после него landed H6–H8, а mac-код, по
    handoff 2026-12-14, не пересобирался. macos-release 03.12 успешно
    собрал `macos-26-arm64` (491 цель), но это Release до H6–H8.
    Рекомендуется один baseline-прогон существующего macos-core до
    правок C1B (или заложить бюджет на несвязанные фиксы), иначе
    результат C1-валидации будет неоднозначным.

17. **`gh run watch <id>`: ID надо получить явно.** `gh workflow run`
    не печатает run id; взять его из `gh run list --json databaseId`
    (см. п. 11), иначе `<id>` в C1C неоткуда взять.

## Без находок

- **Метки и покрытие.** Точное разбиение: Linux 65 = 61 core + 3 slow
  (`test_brd_doc_stress`, `test_brd_soak`, `generated_lex_vm`) + 1 perf
  (`test_brd_doc_perf`); mac 78 = 73 core + 3 slow + 2 perf
  (`test_brd_doc_perf`, `test_perf_mac_strict`). Тестов с обеими метками
  `perf` и `slow` нет; `-LE "perf|slow"` + `-L slow` + `-L perf` покрывают
  набор ровно один раз (`ctest -N` на `build`; Linux-счётчик получен
  вычитанием 12 Swift-тестов и APPLE-only `fs_policy_mac`). Санитайзерный
  `-LE perf` даёт 64 теста, включая 3 slow; `test_brd_doc_threads` входит
  (`fast;core`), и TSan-джоб его исполняет (именно этот кейс исторически
  поймал гонку `page_size()`).
- **Версии ctest и кавычки.** Проект требует CMake ≥ 3.28
  (`CMakeLists.txt:1`), на раннерах CMake 4.5.1; `--no-tests=error`
  (≥ 3.26) и `--repeat until-pass:3` (≥ 3.17) поддерживаются.
  `ctest --test-dir build -N -LE "perf|slow"` локально даёт 73 (mac) —
  кавычки в `run:`-блоке передают один аргумент-регекс, `|` не станет
  пайпом; для Linux тот же регекс даёт 61.
- **Санитайзер-блоки CMake.** ASan/UBSan/TSan разведены и взаимоисключены
  (`CMakeLists.txt:109-149`); LSAN выключен per-test
  (`bred4_asan_test_env`, `:837-842`) для всех инструментированных
  C-тестов, кроме намеренно abort'ящего `test_flo_abort_*` и perf-тестов;
  UBSan — `-fno-sanitize-recover=all`; Swift-таргеты недоступны на Linux
  и отключены на APPLE при любом `BRED4_*SAN` (`:44-79`), поэтому
  санитайзер-джобы не собирают Swift. На Linux регистрируются все 65
  тестов (sanitizer `-LE perf` — 64); `SKIP_RETURN_CODE` есть только у
  win32-тестов.
- **Рантаймы раннера.** `libgcc-15-dev` (зависимость `gcc-15`) тянет
  `libasan8`, `libtsan2`, `libubsan1`, `liblsan0` — дополнительный apt не
  нужен; образы runner-images выставляют `vm.mmap_rnd_bits=28`
  (`configure-environment.sh:64`), поэтому известная ASLR-несовместимость
  TSan/ASan не должна проявляться.
- **Workflow-гигиена.** Пины checkout/upload-artifact по SHA, job-level
  `contents: read`, `timeout-minutes: 30`, `if-no-files-found: error`
  уже есть и переносятся в новые job'ы без изменений; upload-artifact не
  требует дополнительных permissions; новых actions не добавляется.
- **Состояние GitHub.** `Linux core` — `disabled_manually` (ID 428280681),
  последний прогон 46071027558 (27.11) success, 1m10s, 47 тестов;
  `macOS core` active; default branch `main`, файл workflow на нём есть;
  репозиторий публичный, права admin, токен scopes `repo`/`workflow`.
  Disabled workflow нельзя диспатчить (официально: «stop a workflow from
  being triggered ... enable first»), поэтому `gh workflow enable
  "Linux core"` перед `gh workflow run` — правильная последовательность.
- **Perf-политика.** `test_brd_doc_perf` проверяет **отношение**
  (`deep < 3*shallow + 0.5`, `tests/test_brd_doc.c:5089`) через
  `TIMING_ASSERT` (`tests/test_timing.h:32-47`); `test_perf_mac_strict`
  проверяет абсолютные бюджеты (`tests/mac_perf.swift:4-36`), а
  `test_perf_mac` — non-strict baseline в `fast;core`. `gate.bat:17`
  действительно делает perf non-blocking через
  `--repeat until-pass:3 ... || echo`; политика repeat+non-blocking
  разумна, поправка только про уровень `continue-on-error`.
- **Тайминги/лимиты.** Linux core 27.11 — 1m10s job / 23.62 с ctest на
  47 тестах; 65 тестов и 4-vCPU раннер укладываются в 30 мин; санитайзеры
  с Debug-сборкой укладываются в 45; macos-release 03.12 на
  `macos-26-arm64` — 7m4s на 491 цель, значит любой из mac-job'ов
  укладывается в 30. Единственный тесный лимит — per-test `TIMEOUT 300`
  у slow-тестов под TSan (п. 7).
- **Документация, которую трогать не нужно.** `docs/ARCHITECTURE.md:717-718`
  («core workflow только workflow_dispatch») остаётся верным; release и
  mac-zip C1 не меняет; `docs/PLAN.md`/`docs/REQUIREMENTS.md` содержат
  исторические счётчики, не CI-состояние.
