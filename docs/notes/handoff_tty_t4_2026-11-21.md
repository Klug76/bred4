# Handoff: TTY-линия — T4 «паритет по срезам» — 21.11.2026

Подготовка следующего среза. Снапшот 21.11: **T3 закрыт целиком** —
T3.1+T3.2 выполнены (handoff — `handoff_tty_t3_2026-11-21.md`, решения §0
в силе), **гейт T3.2 принят живьём в Terminal.app** (чек-лист §6 handoff
закрыт, записи в `memo/log-macos.md` 21.11). Предыдущие снимки:
`handoff_tty_t2_2026-11-20.md`, `handoff_tty_t1_3_2026-11-20.md`; mac-линия
— `handoff_mac_m9_12_2026-11-20.md`. Следующая задача — **T4 «паритет по
срезам»**: меню (mcedit-стиль) + минибуфер, мышь, find-prompt, гуттер,
`settings.ini`, persist вида, split. Детальный план T4 — по ритму срезов:
план → аудит (grep-вёрка) → код+тесты; приёмка — в Terminal.app.

## 0. Принятые решения (в силе + новые 21.11)

- **Все решения handoff T3 §0 в силе** (ops.ud = сейм, клетка несёт
  кластер целиком, палитра = kind−1 / только fg, бюджеты через
  `ops.now_us`, dirty-промпт, ESC-alone флаш, меню — mcedit-стиль).
- **Painter: терминальный advance не доверяется на двух уровнях** (21.11,
  приёмка foo3.txt): (1) `paint_run` сбрасывает `have_pos` после
  не-ASCII/wide/seq клетки — следующая клетка всегда получает явный CUP
  (Terminal.app: skin-модификатор +2 клетки, ZWJ +3, halfwidth-катакана
  2 вместо 1, невидимки 0); (2) после seq-клетки guarded EL — зона
  переполнения `[c+width, первая нестираемая клетка)` стирается
  (`CUP+EL`), т.к. Terminal.app рисует ZWJ-цепи **по компонентам** и
  хвост цепи выпадает за модельные клетки (проявилось как «символ правее
  каретки» в конце строки). Оверлеи меню/минибуфера T4 обязаны
  рисоваться тем же painter-механизмом (cell-буфер + diff), не сырыми
  строками.
- **Dirty — win-паритет `content_version != saved_version`** (21.11):
  `BrdDoc.saved_version/has_saved` + `brd_doc_mark_saved` на успешном
  сохранении; старый контракт `saved_once || hist.pos > 0` отменён
  (quit после ^S всегда спрашивал сохранение; `hist.pos` слеп к
  undo-merge — слитные правки выглядели чистыми). Платформенные сейвы
  обязаны вызывать `brd_doc_mark_saved` (tty уже вызывает; win/mac — T5).
- **F-клавиши: системное поведение не меняется** (решение автора 21.11):
  аппаратные F8/F6 на mac-клавиатурах — Music/Focus, отдавать
  «standard function keys» глобально не требуется. mac-GUI:
  `Edit → Next/Previous Problem` — menu-only (эквиваленты сняты,
  обработчик NSF8 в `keyDown` сохранён для клавиатур, доставляющих
  F-клавиши), запись в реестре расхождений §6 design-записки. **TTY не
  тронут**: Terminal.app доставляет F8 профилем Basic (`F8 → \033[19~`,
  живьём проверено cat -v + два прыжка по ошибкам), на медиа-клавиатурах
  — fn-режим клавиатуры. **Linux-поведение F-клавиш — отложено** (решение
  автора 21.11: проверить позже — WSL на Windows или реальный Linux;
  пункт приёмки T6).
- **Меню T4 — mcedit-стиль** (решение 21.11): menubar верхней строкой +
  dropdown-панели, F9/F10 активация, стрелки/Enter/Esc, буквы-хоткеи,
  клики мышью (SGR 1006), пункты = снимок win-меню `docs/keys.md`;
  Open/Save As — через минибуфер.
- **`fnState`/Karabiner — не при чём** (21.11): Terminal-профиль Basic
  содержит штатные xterm-маппинги F1–F17; `com.apple.keyboard.fnState` не
  записан, Karabiner-конфиг не содержит F-ремапов.

## 1. База, на которой строится T4

- **Core готов целиком** (T1, `src/core/brd_edit_state.*`): правка/
  движение/block/axis/wrap/persist `BrdViewPersist` capture+restore/
  NEXT/PREV_ERROR; для T4 дополнительно: `brd_mru` + `brd_find_prefs`
  (подсказки минибуфера), `brd_ini` (settings.ini), `brd_find_search`/
  `brd_find_collect` (движок find-prompt), fan-out правок
  (`brd_view_apply_edit*`, notify-сейм T1) и owner-пины/evict-bands
  (split-фундамент).
- **TTY-слой** (`src/platform/tty/`, 9 прод-файлов + тесты): decode/paint/
  vmem/clip/clip_exec/term/file_io/scan/theme/session/render/keys/app/main.
  ctest **54/54** (label `tty`; test_tty_app 20, test_tty_scan 4,
  test_tty_theme 3 + decode/paint/clip/term/file_io). `br4` — симлинк
  `~/.local/bin/br4` → `build/br4`.
- **Приёмка T3.2 живьём (21.11)** закрыла весь чек-лист: рендер foo3
  (кластеры/каретка), byte-identical save, цвета JSON, diag `8 err`,
  скобки, copy/paste (store-раундтрип + exec-фолбэк pbpaste), dirty-промпт
  y/n/Esc, `flo exit: 0` на каждом прогоне.

## 2. Находки приёмки T3.2, обязательные к учёту в T4

- **Карта advance Terminal.app** (замеры скриншотов, симуляция сходится
  точно): CJK/эмодзи/RI-пары/keycap-кейкапы = 2 ✓ совпадает с моделью;
  skin-модификатор +2; ZWJ-цепь без лигатуры = компоненты по 2, ZWJ 0 —
  `👩🏻‍💻` = 6 против модельных 4; **halfwidth-катакана Terminal считает
  широкой** и бампает CUP в «половинку» предыдущего глифа (ｲ на клетку
  правее — косметика, лечится только терминальными таблицами ширин);
  «голые» ⚠/❤/© модель держит двухклеточными (default) — одноклеточные
  зазоры. Всё — в реестре отличий §3.1 (roadmap), ambiwidth-крючок —
  кандидат T4.
- **Ставить оверлей** (меню/минибуфер/промпт) поверх рендера можно только
  клетками в буфер — «нарисованная строка» мимо painter'а рассинхронизирует
  diff. `fill_row` бланкирует строку; `BrdTtyCell.seq` — заём кадра.
- **`NSMenuItem(title:action:keyEquivalent:)`** — без дефолта keyEquivalent
  (пустая строка = без шорткаты); правки core-заголовков, читаемых Swift,
  требуют пересборки Swift-.o (`find build/CMakeFiles -name '*.swift.o'
  -delete`) — факт в `memo/facts-macos.md`.
- **CUA-приёмка**: `pressKey` одиночных букв в Terminal.app недоставлялся
  (`y` молчал при живых чордах) — надёжнее `typeText`; F-клавиши через CUA
  не доставляются — тестировать pty-харнессом (`/tmp/br4_pty.py` —
  pty.fork + TIOCSWINSZ + SIGWINCH; под `script` pty остаётся без размера
  и кадра не будет). pty-харнесс + чекер инвариантов «после не-ASCII
  глифа — явный CUP» — готовые инструменты T4-приёмки.

## 3. Проверка

```sh
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure --no-tests=error  # 54/54
```

Полные пути: `~/.local/bin/cmake`, ninja. Живой запуск `br4` — по явному
разрешению автора (правило AGENTS.md). Ритм срезов: план → аудит →
код+тесты; debug-печати удалять после зелёного; `-q` не использовать.

## 4. Инварианты

- Унаследованные — handoff T3 §4 (в силе): ops.ud = сейм; кадр строится с
  нуля; `BrdTtyCell.seq` — заём, prev-копии не разыменовываются; policy
  FS-токены — `tty_file_io.c`, `popen(` — `tty_clip_exec.c`; сеймы
  `BrdEditEnv`; время — `now_us`; OOM-контракт; painter не касается
  терминала, порядок CUP→SGR→текст.
- **Новые (21.11)**: painter — re-anchor CUP после
  `seq_len||cp>0x7F||width!=1` + guarded EL после seq-клеток (стираемая
  клетка = default или пробел без флагов/default-bg); dirty — только
  `content_version != saved_version` после `brd_doc_mark_saved` (все
  сейвы платформ вызывают); эквиваленты системных F-клавиш в меню не
  выставлять — menu-only.

## 5. Точки в дереве для T4

- `src/platform/tty/` — весь T3-слой (см. §1); шов для каталогов —
  **`tty_file_list_dir` в `tty_file_io.c`** (opendir/readdir — уже в
  open-классе policy-токенов; перечисление каталогов — единственный новый
  FS-шов T4).
- `src/core/` — готовые модули T4: `brd_mru.c`, `brd_find_prefs.c`,
  `brd_ini.c`, `brd_find.c` (`brd_find_search`/`collect`),
  `brd_edit_state.c` (notify-сейм/fan-out/persist/evict-bands), diag.
- `docs/` — план `plan_tty_2026-11-20.md` (§2 «T4», §3.1 реестр отличий),
  реестр расхождений — design-записка §6, win-меню/клавиши —
  `docs/keys.md`, mac-клавиши — `keys_mac.md` (F8 menu-only 21.11).
- Тесты: `tests/test_tty_*.c`, хелпер `bred4_add_tty_app_test`;
  headless-фейки `app_feed`/`app_step`/`tick_us` (один chunk за read,
  шаг часов на now_us); pty-харнесс для живых байтов — `/tmp/br4_pty.py`
  (восстановить по §2, файл одноразовый).

## 6. Задача T4 — подсрезы (для детального плана)

1. **Меню (mcedit-стиль)**: menubar верхней строкой + dropdown-панели;
   F9/F10 активация, стрелки/Enter/Esc, буквы-хоткеи; пункты — снимок
   win-меню (`docs/keys.md`); клики по пунктам — мышь (подсрез 4);
   оверлей — клетками в painter-буфер (дифф перерисует только панель);
   палитра меню — общая тема. **Открытый вопрос**: доставка F9/F10 —
   на медиа-клавиатурах (F9 fast-forward, F10 mute) клавиши не дойдут,
   как F8; рассмотреть резервную активацию (аккорд, напр. `Ctrl+O` —
   mc-стиль, в tty-таблице свободен) — решить в детальном плане.
2. **Минибуфер** (общий виджет с find-prompt): ввод путей Open/Save As;
   Tab completion — LCP + цикл кандидатов + панель списка, `~`-expansion;
   подсказки из MRU и find-истории (`brd_mru`/`brd_find_prefs` готовы);
   перечисление каталогов — шов `tty_file_list_dir`; completion-движок —
   чистая функция (headless-тест), list_dir — mkdtemp-кейсы.
3. **Find-prompt**: свопает статусстроку (viewport на ряд меньше, wrap
   re-sync); движок `brd_find_search`/`collect` готов; Esc-цепь:
   промпт → выделение → выход (как dirty-промпт).
4. **Мышь SGR 1006**: включение/выключение, клеточные координаты,
   кнопки/колесо; клик-resolve через `brd_grid_cell_of_col`; drag
   ограничен; декодер держит мусор-сейф (T2). Выделение/клик в меню/минибуфере.
5. **Гуттер**: номера строк, ширина по `line_count`, рисуется в cell-буфер
   (клетки гуттера — часть кадра; клики по гуттеру — подсрез 4).
6. **settings.ini** через `brd_ini`: набор ключей TTY определить в
   детальном плане (табулатор/невидимые/цвета/env-переопределения
   `BR4_TTY_COLOR`); FS-политика — запись через `tty_file_io.c`.
7. **Persist вида**: `BrdViewPersist` capture/restore готов в core (T1) —
   tty сохраняет при выходе / восстанавливает при открытии (каретка,
   скроллы, wrap).
8. **Split + fan-out**: два viewport на один `BrdDoc`; notify-сейм T1 +
   `apply_foreign`/owner-пины/evict-bands готовы; каретка неактивной
   панели рисуется клеткой (REVERSE), мигает только активная (реестр
   §3.1); мышь — выбор активной панели.
9. **ambiwidth-крючок** (реестр §3.1, кандидат T4): ambiguous-глифы
   (⚠/❤/©) — модель держит 2 клетки, терминал рисует 1;env/настройка
   `ambiwidth` — решить в детальном плане.
10. **Linux F-клавиши** — отложено автором: проверить в T6 (WSL на
    Windows, реальный Linux) вместе с CI-прогоном; в T4 не трогать.

## 7. Git

Ветка `main`; push после каждого коммита; параллельная Windows-линия
активна — перед push `git fetch`/`pull --rebase`. Коммиты 21.11 (после
handoff T3): `231f216` (painter re-anchor), `1f813c4` (overflow EL),
`6cf4f07` (dirty saved-marker + приёмка), `2507840` (поправка F8-заметки),
`548bb60` (mac-GUI F8 menu-only). Тегов нет. Serena EOL: CRLF-файлы
править Edit-инструментом; после чужих push — `git diff --numstat` на
перевороты. Приёмка/приготовления — записи в `memo/log-macos.md`.
