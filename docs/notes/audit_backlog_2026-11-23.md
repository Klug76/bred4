# Аудит backlog после T5.2 — 23.11.2026 (сверка 24.11)

Метод: сверка `docs/REQUIREMENTS.md`, `docs/PLAN.md` (§Этапы +
§Backlog после v1), `docs/ARCHITECTURE.md`, последних handoff'ов трёх
линий (`handoff_t5_2_win32_w8` — win, `handoff_t5_2026-11-23d` — T5,
`handoff_mac_m9_12` — mac GUI, `handoff_tty_t4`/`handoff_t5` — tty),
`memo/facts-*` и кода. Закрытые пункты не перечисляются; устаревшие
статусы помечены отдельно. Код не менялся.

**Лимит машины.** Windows-копия собирает только WIN32-цели
(`CMakeLists.txt:228/436/591`): tty (`NOT WIN32`) и mac — на других
машинах. Здесь возможны win32-слой, портируемое ядро и его тесты,
Debug/Release/DebugAsan-гейты.

## 1. Windows / портируемое ядро

### v1-хвосты

1. **Поиск «в выделении» (Т11/D7).** REQUIREMENTS пишет «backlog», но D7
   — решение «в v1 нет; вернуться после Т12/мультикурсора»
   (`ARCHITECTURE.md:939`), а Т12 закрыт 17.11, Т14 — 18.11 ⇒
   предпосылки выполнены. `BrdFindQuery` знает только `flags`
   (`brd_search.h:32-36`), `scan_doc` идёт по всему документу
   (`brd_search.c:268`), опции в виджете нет (`win_find.c:251`).
   Оценка **M**; headless-тестируемо.
2. **Total/rank без кеша `(pattern, version)`** — каждый поиск делает
   полный проход O(doc) (`audit_2026-11-04_merged.md`, `PLAN.md:1054`).
   Оценка **S/M**; дополняет п.1.
3. **Multi-line replace bulk swap** (`PLAN.md:296/321`) — замена с
   переводами строк пока сегментная; нужен bulk-swap `BrdLine[]`.
   Оценка **M/L**.
4. **DebugAsan полного набора** — `build/DebugAsan` от 18.11 (до W1–W8);
   по AGENTS — отдельный прогон (`build.bat DebugAsan`,
   `test.bat full Asan`). Известный флейк `sample_minified_h_scroll_frames`
   по `handoff_wrap_perf.md` закрыт 02.11 — подтвердить прогоном.
   Оценка **S**; долг гейта.

### Post-v1 backlog (PLAN §Backlog)

- **IME-позиционирование (CJK-ввод)** — `WM_IME_*` +
  `ImmSetCompositionWindow(CFS_RECT)` по прямоугольнику каретки
  (`PLAN.md:1052`); сейчас составное окно висит в углу. REQUIREMENTS Я1
  прямо говорит «ввод через IME не требуется» для v1 ⇒ это самый
  дешёвый post-v1 пункт (**S**), но не v1-блокер.
- **Причина файловой ошибки в тосте** (`PLAN.md:909-912`) —
  `win_file_read_bytes/write_bytes` возвращают `bool` и теряют код
  Win32; тосты не говорят «не найден/нет прав/>256 МБ». **S**.
- **Длинные пути >MAX_PATH** (`PLAN.md:927-931`) — legacy `MAX_PATH`
  повсюду (`win_session.h:35`, диалоги, DnD, `win_toast.c:12`), нужен
  `longPathAware`, `\\?\`, широкие буферы. **L**.
- **Recovery-хвосты** (`PLAN.md:913-919`) — периодический autosave с
  debounce, различимость NoName-окон, split/selection/undo в снимке,
  активация уже открытого файла (сейчас только CLI), hardlink-дедуп.
  **M**.
- **Сохранение без прав (UAC)** (`PLAN.md:920-926`) — `runas`-перезапуск
  с temp-handoff и `TokenElevation`-guard; иначе Save As. **M**.
- **Recovery fan-out O(N²)** (`PLAN.md:932-934`) —
  `win_recovery_claim_next(NULL)` пересканирует каталог на каждый
  dirty-doc; однопроходный сбор claims. **S**.
- **MRU/сеть** (`PLAN.md:935-937`) — OneDrive-плейсхолдеры, серая
  недоступная запись, синхронный SMB-открыватель. **M**.
- **Cell-first fallback на устаревших мега-строках** (`PLAN.md:983-985`)
  — `set_caret_cell` падает в EOL при неизвестном счётчике. **M**.
- **Подсветка всех совпадений** (`PLAN.md:1096-1103`) — слоя
  `BRD_FILL_FIND_MATCH` нет; подсвечивается только текущий матч. **M**.
- **M8/VM-хвосты** (`PLAN.md:614/627/769`) — Win7-VM/Win10-стенд,
  живой device-loss reset (классификация есть, live не проверялся),
  видимые A/B; тёмный набор иконок — по желанию автора. **L**; нужны
  VM/автор.
- **Прочее** (`PLAN.md:900-905/938-941/1046-1051`) — CLI-ключи,
  корпусный open→save ctest, многофайловый DnD, Classic N≠M и
  независимые каретки, hex-редактор, Markdown bold/italic, импорт тем и
  хоткей языка, bred3-остатки (smart Home, ссылки, локализация,
  WM_MENUCHAR, настраиваемый тулбар, бэкапы). **M–L**, независимы.

### Приёмка (не код)

GUI-приёмка T5.2 выполнена через Computer Use 23.11; не покрыты
вживую triple-click и печать в vspace (ограничения харнесса, покрыто
headless), переключение вкладок Settings/смена темы (CUA не умеет;
темы проверены в dark-theme этапе).

## 2. Mac GUI (другая машина)

- **T5.3 — миграция mac GUI на `BrdEditState`**: `brd_edit_state.h`
  отсутствует в bridging-заголовке; нужны C-шим/`BrdEditEnv`, замена
  ~3 тыс. строк Swift, dirty → `brd_doc_mark_saved` (сейчас старый
  `hist.pos`), `BRD_VIEW_HAS_SOURCE` (игнорируется persist'ом), escape→
  UTF-16 декодер. **L**; T5.2a готов.
- **T5.4 registry closure** (общее с core): copy-EOL политика —
  setter есть (`brd_edit_state.c:912`), платформы его не зовут;
  mac delete-line (Ctrl+Y на mac — redo); `blockPage` (mac-only) —
  портировать в core или оставить; column markers — проверить/описать.
  **S/M**; mac-часть зависит от T5.3.
- **M9 backlog** (`handoff_mac_m9_12` §6): IME-клаузулы и
  `replacementRange`; per-type diag tips; CI (`macos-release.yml` ни
  разу не запускался); движок: `$`-assert после `\n`, match-capture
  grammar-include.
- Приёмка: light-HC схема и цвета owned-popup — только за автором.

## 3. TTY (mac/Linux)

- **T4 закрыт по коду, кроме T4.12** (Linux F-клавиши, отложено в T6):
  меню/минибуфер (`tty_menu.c`, `tty_prompt.c`), SGR 1006, гуттер и
  клики, `settings.ini`, persist, split, T5.5-хвосты — есть.
- **T6 CI/Linux** — Ubuntu-workflow (core/policy/TTY) + доставка
  F-клавиш; синхронизировать с mac CI. **M**; решения по раннерам.
- Приёмка: хвосты T5.5 (мышь/Alt+Enter/F9/F10/F6) живьём не гонялись;
  палитра/ширины глифов в Terminal.app — за автором.

## 4. Core (общее)

- **T5.4** (см. §2) — copy-EOL/delete-line/blockPage/markers. **S/M**.
- **P3.2 multi-unit clusters** (`PLAN.md:1071`) — нет защиты от
  переполнения `comp_count`/`glyph_count`; ждать реального коллизионного
  кейса. **M**.
- **Glyph policy stage 2** (`PLAN.md:1078`) — таблица маркеров/стилей/
  fallback-порядка не data-driven. **L**.
- **P3.6c soak** (`PLAN.md:1084/1123`) — `test_brd_soak` (50–200
  корпусов, `BRED4_SOAK_ITERS`/`SEED`) отсутствует. **M**.
- **Per-font width tables** (`PLAN.md:1076`, `ARCHITECTURE.md:938`) —
  Cascadia/Courier, Win7-Consolas. **M**; нужны решения/VM.
- **V6 per-state candidates** (`PLAN.md:432`) — отложено до нового
  профиля. **M/L**.
- **Invisibles-решения** (`PLAN.md:885-898`) — ZWNJ/ZWJ/VS внутри
  кластера и «invisibles как постоянные клетки» ждут автора. **L**.
- **3-way merge при внешнем изменении** (`PLAN.md:880`) — идея. **L**.
- **Escape/× search tails** (`PLAN.md:1062`) — private-format копирование
  escape'ов и поиск по `×` — решения. **S/M**.
- **Memory tail** (`PLAN.md:810`) — сигнальные `flo_alloc/realloc`,
  group-trim истории, пересмотр норм пула после M6. **S/M**.

## 5. Устаревшие записи и доки

- `REQUIREMENTS.md` Т11 «поиск в выделении — backlog (D7…)» — это
  решение D7, а не статус; предпосылки (Т12/Т14) закрыты (§1.1).
- `docs/notes/task_next_round.md` (04.11) — все пункты закрыты,
  документ исторический.
- `docs/keys.md` — строка сплита говорила только про numpad Divide;
  **исправлено 24.11** (`VK_OEM_2` + numpad).
- `docs/PLAN.md` не содержит линий T4/T5 (только в notes) — docs-only
  обновление; подробных планов T5.3/T5.4 ещё нет (нужны план+аудит).
- `ARCHITECTURE.md` новых пунктов не добавляет: per-font tables
  (`:938`), search-in-selection (`:941`), soak (`:574`), Classic N≠M
  (`:514`) — дубли §1/§4.

## 6. Рекомендация

1. **Q1 «Поиск в выделении»** (портируемое ядро + win-UI) — единственный
   v1-хвост Т11 с уже закрытыми предпосылками; закрывается headless и
   потом бесплатно подхватывается tty/mac. План/аудит —
   `plan_q1_search_selection_2026-11-23.md`/
   `audit_plan_q1_search_selection_2026-11-23.md`. **M**.
   Попутно можно взять п.1.2 (кеш total/rank) как дешёвое продолжение.
2. **DebugAsan-прогон** (§1.4) — вторым пунктом как долг гейта. **S**.
3. Если приоритет — «дешёвый видимый дефект», а не v1-хвост:
   **IME-позиционирование** (§1, post-v1) — самый малый срез; но
   REQUIREMENTS Я1 исключает IME из v1, поэтому это решение автора.
