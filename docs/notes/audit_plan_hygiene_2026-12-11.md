# Аудит плана: гигиена (этап 6)

Дата: 2026-12-11. Независимый read-only проход по
`docs/notes/plan_hygiene_2026-12-11.md` (ред. 1) и репозиторию.
Вердикт: **блокеры найдены**; план переписан в ред. 2.

## Блокеры

1. **filter-repo не запустится как описано.** Репо имеет 8 паков и
   loose-объекты, в дереве untracked-план; filter-repo 2.47 требует
   свежий packed-клон или `--force`. Локальный `git clone` без
   `--no-local` копирует раскладку и тоже не проходит проверку.
   Исправлено: rehearsal и рабочий прогон — в `git clone --no-local`
   клоне, рабочее дерево обновляется reset'ом; в рабочем репо
   filter-repo не запускается.
2. **`--strip-blobs-with-ids` удаляет file-change, а не заменяет
   блоб пустым.** В старых тегах генерируемые файлы будут
   отсутствовать, а не пустыми; старые tag-деревья неbuildable.
   План/приёмка переформулированы: файлы отсутствуют, цена принята,
   release-бинарники не затронуты.
3. **filter-repo удаляет `origin` по умолчанию**, поэтому
   `push origin` из плана упал бы, а `--force-with-lease` без явной
   базы ненадёжен. Исправлено: записать `OLD_MAIN`/`OLD_TAG*`,
   добавить origin заново, пушить с явными lease'ами.
4. **Force-push тегов запускает release-workflows** (`release.yml`,
   `macos-release.yml` — триггер `push: tags: v*`), которые соберут
   неbuildable-теги и могут тронуть релизы. Исправлено: временно
   `gh workflow disable` перед push тегов, включить после; проверить
   tag protection.

## Существенное

- **Размер pack.** Lex-объекты в pack — 91.5 МиБ, не-lex пол — 38 МиБ
  (не 117/130). Ожидание после прунинга — ~45 МиБ, а не 25–30.
  Остаток — история docs/memo/тестов; её не трогаем.
- **Пропущены пути.** `src/core/lex/types/brd_lex_a_tables_*.c` —
  ещё 10 блобов/28.1 МиБ, `types/brd_lex_tables_*.c` — 45/0.13 МиБ.
  Паттерны расширены; keep-set — все 75 HEAD-блобов (31 blob +
  44 small tables).
- **Кириллица шире `src/**`.** Комментарии есть в тестах
  (`test_edit_win32`, `test_brd_*`, `test_tty_app`, `test_tty_decode`,
  `test_render_win32`) и `tools/probes/wic_probe2.cpp`; строковые
  data-литералы (`test_brd_codepages`, gen_encoding_samples и т.п.) —
  не трогать. Гейт «пустой grep по tests/tools» невозможен —
  заменён явными исключениями.
- **Print exec.** EOF ≠ exit: блокирующий `waitpid` после EOF может
  висеть; дедлайн нужен и на waitpid (WNOHANG+EINTR), дренаж пайпа,
  POLLHUP/ERR, close до kill, kill группы, отдельный код/сообщение
  таймаута, настраиваемый срок (медленный CUPS).
- **Clip exec.** Нужны таймаут и для probe/read/write, SIGPIPE,
  partial/EINTR writes, stderr, проверка статуса; обновить
  `tty_clip_exec.h`, policy-комментарии и facts (popen-путь исчезает).
- **Мёртвый код.** `win_path_equal_canonical` действительно не
  используется в production, но на него есть правило
  `check_fs_policy.cmake:58–62` и упоминание в ARCHITECTURE:238 —
  добавлены в правки; тест можно сохранить на прямом
  `win_path_canonical` без потери текущих проверок.
- **build.sh.** Предупреждение по «нет Ninja» — прокси; настоящий
  гейт — `APPLE AND NOT BRED4_MAC_SWIFT`. Предупреждение перенесено
  в CMakeLists (build.sh дублирует для отсутствия Ninja); текст
  говорит о Swift-тестах/smoke/perf и счётчиках ctest.
- **EOL.** `brd_view.h` — CRLF (не LF); `win_print.cpp`,
  `win_vmem.c`, `win_file_io.h` — LF. План переведён на per-file
  список и Edit/Write для LF (Serena с `line_ending: crlf`
  переворачивает LF-файлы).

## Мелочи

- Дубль в `win_vmem.c` — четыре строки, не шесть (`:10–17`).
- Удаление полей `PrintJobContext`: `:155` — только `, ascent = 0`,
  `cell_w`/`line_h` остаются.
- filter-repo переписывает сокращённые хеши в сообщениях — добавлены
  `--preserve-commit-hashes --prune-empty=never`.
- После filter-repo старые объекты могут быть уже удалены gc:
  сравнивать сохранённый `OLD_TREE`-строкой, а не `git diff old..new`.
- git-filter-repo не установлен; ставить 2.47 (brew), bundle
  проверять `git bundle verify`.
- `.gitattributes * -text` на filter-repo не влияет; рабочее дерево
  он сбрасывает (`git reset --hard`), untracked-план без `--force`
  абортит — поэтому и выбран отдельный клон.
- Гейт этапа 5 добавляет ~44 с (`generated_lex_vm`) к `ctest -LE perf`;
  числа 75/64 требуют Python и Ninja/Swift.

## Что план делает верно

Мёртвые поля действительно write-only; дубль-комментарий есть;
production-кириллица — ровно 7 файлов; 244/531 МиБ для первого набора
паттернов точны; HEAD-блобы можно сохранить, исключив их ID;
Debug/Asan-счётчики 75/64 актуальны.
