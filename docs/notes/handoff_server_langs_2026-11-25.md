# Handoff: серверные конфиги, View → Syntax в TTY, структура assets — 25.11.2026

Снимок поверх `handoff_t5_2026-11-23b.md` (TTY-линия) и
`handoff_mac_m9_12_2026-11-20.md` (mac). Закрыт пакет из пяти B-языков
(nginx, Apache, Samba, systemd, ssh), TTY получил выбор языка
(View → Syntax), `assets/` разложен по группам меню и заполнен образцами на
все 37 языков. База: `ctest -LE perf` **55/55**, `test_brd_lex` **45/45**,
`test_tty_app` **137/137**, `test_brd_mru` **13/13**; генераторные `--check`
чистые. Win32-сборка на mac не гонялась.

## 0. Решения

- **Пять новых языков — только B-тир.** Готовых TextMate-грамматик в VS Code
  для nginx/Apache/Samba/systemd/ssh нет; A-тир потребовал бы писать
  грамматики самим и снимать golden'ы с oracle. B-тир даёт директивы,
  комментарии, строки, переменные, числа и секции — этого достаточно.
- **`paths` в реестре.** Для файлов вроде `/etc/nginx/sites-available/default`
  (без расширения) и `/etc/apache2/sites-available/*.conf` (`.conf` = INI)
  имя ничего не говорит. Подсказка каталога побеждает только нейтральный
  результат расширения (нет языка или INI), поэтому
  `/etc/nginx/html/index.html` остаётся HTML.
- **TTY — подменю, не модальный список.** Прокручиваемый dropdown с
  заголовками групп; вложенные подменю `TtyMenuState` не поддерживает, а
  три панели (View → Syntax → группа) не влезают в 80 колонок.
- **assets — гибрид.** `lex/<group-id>/` для языковых образцов (id из
  `tools/langdefs.py GROUPS`), `render/`, `perf/`, `encodings/` — по роли;
  `bench/` и `acceptance/` не трогали. Буквальное зеркало меню не подходит:
  половина файлов (кодировки, регрессии, перф-корпуса) не про языки.

## 1. Коммиты

| Срез | Содержание | Коммит |
|---|---|---|
| Языки и B-лексер | реестр + `paths`, CONF-сканер, INI-правки, таблицы, тесты | `7295d77` |
| TTY | View → Syntax, прокрутка dropdown, MRU-lang | `0e64d13` |
| Доки/факты | ARCHITECTURE/PLAN/REQUIREMENTS/README, memo | `88e71bb`, `69e1624` |
| md-блоб | перегенерация устаревшего A-блоба | `89c4852` |
| `$`-переменные | `$NAME`/`${NAME}` в INI-значениях | `e297cc0` |
| Образцы пяти языков | `nginx.conf`, `httpd.conf`, `smb.conf`, `demo.service`, `sshd_config` | `bbcd375` |
| Структура assets | `lex/<group>`, `render/`, `perf/`, `encodings/`; `test_asset_paths.h` | `1e2740f`, `57dd564` |
| Недостающие образцы | по одному на каждый из оставшихся языков | `23ec428` |

До этапа в линии: группировка меню и TTY-аудит — `232f7fc`, `3981182`,
`782452b` (см. предыдущий handoff).

## 2. Что и где

- **Реестр:** `tools/langdefs.py` — записи пяти языков, `paths`, INI-расширения
  (`cnf`, `desktop`, `.gitconfig`, `.npmrc`), SH-дotфайлы; `tools/gen_lang_table.py`
  эмитит `BrdLangEntry.paths`; матчер — `src/core/lex/brd_lang.c`.
- **B-лексер:** `tools/lexdefs.py` (`LANG_CONF`, `F_ANGLE`, таблицы),
  `src/core/lex/brd_lex_scan_b.c` (`scan_conf`, `scan_ini`), `brd_lex_scan_b.h`
  (`LS_CONF_CONT`), `brd_lex.h` (`BRD_LEX_MODE_CONF`, `BRD_LEX_F_ANGLE`).
- **TTY:** `src/platform/tty/tty_menu.{h,c}` (динамическое Syntax-подменю,
  `top/sub_top`, PgUp/PgDn/Home/End, кламп страниц), `tty_session.{h,c}`
  (`lang_manual`, `tty_session_set_language`, MRU-lang при открытии),
  `tty_keys.{h,c}` (`TTY_ACT_SYNTAX`), `src/core/brd_mru.{h,c}`
  (`brd_mru_set_lang`).
- **Assets:** `assets/README.md` — правило «каталог = id группы из `GROUPS`»;
  `tests/test_asset_paths.h` — единый поиск (roots × `lex/*/`, `render/`,
  `perf/`, `encodings/`), им пользуются `asset_open_or_skip`,
  `test_brd_detect.load_asset`, `test_brd_snapshot.load_asset`.
- **Прямые пути в тестах:** три monkey-теста и `test_brd_doc_stress` —
  `lex/programming/sample_lang_jp.hx`; `bench_search` —
  `perf/sample_minified.js`; комментарий в `CMakeLists.txt`.

## 3. Инварианты и ловушки

- **`BrdLang` append-only.** Новые значения только перед `BRD_LANG_COUNT`;
  Win32-меню — 64 ID-слота (`IDM_VIEW_SYNTAX_FIRST..+63`), занято 37.
- **Порядок детекта:** точные имена → `paths` → расширения → sniff.
  Фрагмент пути без ведущего `/` матчится по границе компонента
  (`nginx/` ≠ `mynginx/`); с ведущим `/` — обычная подстрока.
- **B-only языки** (CSV/SCSV/TSV/WinSCP + пять новых) не имеют A-грамматики:
  `lex_valid_to` остаётся 0, `brd_lex_vm_grammar()` = NULL; они перечислены в
  `test_brd_lex_a_tables.unsupported_languages`.
- **Ограничения B-тира (осознанные):** в nginx `map`-ключи в начале строки
  красятся как директивы; `#` вне строки всегда комментарий; строки
  однострочные (перенос `log_format` — две строки); в Apache `\`-перенос
  поддержан через `LS_CONF_CONT`; `$var` внутри строки остаётся STRING;
  в INI `on-failure` не делится на `on`, а `$MAINPID`/`%i` — VARIABLE.
- **TTY:** `checked`-колбэк подписи `(app, item)`; заголовки групп — disabled
  с ведущими пробелами (не участвуют в hotkey); PgUp/PgDn клампят на краях,
  Up/Down заворачиваются; выбор пишется в `mru.ini` на путь, Save As
  сбрасывает на auto; для binary-файлов MRU-lang игнорируется.
- **Assets:** имена файлов стабильны — автоопределение по basename
  (`nginx.conf`, `Dockerfile`, `sshd_config`, `*.service`); при переименовании
  обновлять `test_asset_paths.h` и прямые пути. Исторические `docs/notes/` и
  `archive/` хранят старые плоские пути — не переписываются.
- **Генераторы:** `brd_lang_table.*`, `types/brd_lex_tables_*`, A-блобы —
  только через `python3 -I tools/gen_*.py`; `--check` обязателен после правок
  `langdefs.py`/`lexdefs.py`. CRLF-файлы (`langdefs.py`, `lexdefs.py`,
  `brd_lang.h`, `brd_lex.h`, `brd_lex_scan_b.c`, `test_brd_lex.c`) править
  Edit-инструментом и сверять `git diff --stat`.

## 4. Проверка

```sh
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure   # 55/55
build/test_brd_lex                                   # 45/45
build/test_tty_app                                   # 137/137
build/test_brd_mru                                   # 13/13
python3 -I tools/gen_lang_table.py --check           # up to date
python3 -I tools/gen_lex_tables.py --check           # up to date
python3 -I tools/gen_lex_vm.py --all --check         # 0 OUT OF DATE
```

- **md-блоб.** До этапа `--all --check` падал только на `md` (+4 инструкции,
  +2 программы, 176 Б разжатого образа). Python 3.9 и 3.13 дают одинаковый
  fresh-образ; пропущенные новые грамматики не при чём (без них md худеет на
  ~42 КБ, а не на 176 Б). Блоб перегенерирован, md-golden не поехал,
  check чистый. Если на Windows он снова покраснеет — значит, есть
  платформенная зависимость сборки, разбираться отдельно.
- **Win32 не собран** (на mac нет тулчейна). Изменения в Win32-тестах —
  только строки путей (`test_monkey_*`, `test_brd_doc_stress`) и общий
  `test_assets.h`; полный `gate.bat` и визуальная приёмка — за автором.

## 5. Ручная приёмка (за автором)

- **Образцы:** `assets/lex/<group>/sample.*` на каждый язык; отдельно
  `lex/build/{nginx.conf,httpd.conf,smb.conf,demo.service,sshd_config}`;
  ожидаемый язык — в статусной строке. `sample.csv` — comma-CSV,
  `lex/data/telemetry.csv` — semicolon (SCSV), `sample.tsv` — TSV.
- **TTY:** открыть `assets/lex/build/nginx.conf` в `br4`; View → Syntax
  (Auto/Off + 7 групп, галочка на текущем); проверить прокрутку списка,
  применение Nginx/Apache/Samba/systemd/SSH, возврат на Auto; выбор должен
  пережить перезапуск через `mru.ini`; Save As с новым расширением —
  снова auto.
- **GUI (Win/mac):** View → Syntax показывает 37 языков, пять новых — в
  Build & Ops; подсветка на пяти образцах.
- **`assets/`:** раскладка по группам, `assets/README.md` — правило имён.

## 6. Backlog / следующие шаги

- **A-тир для пяти языков** — отдельный этап: свои TextMate-грамматики +
  oracle-golden'ы; сейчас B-only.
- **TOML** — крупнейший пробел; затем Go/Rust/Java/SQL/Lua/Ruby/.env.
- **CONF-волна:** HAProxy, redis.conf, nftables, unbound/dnsmasq, `.tmux.conf`,
  `.vimrc`.
- **Диагностика конфигов** (валидаторы) — не входила.
- **TTY:** фильтр по первым буквам в Syntax-подменю, per-type политика языка
  (сейчас только per-file в MRU).
- **Assets:** членство в группе дублируется между `GROUPS` и каталогом —
  при желании добавить check-скрипт; исторические `docs/notes`/`archive`
  по-прежнему ссылаются на плоские пути.

## 7. Указатели

- `assets/README.md` — раскладка и правило групп.
- `docs/ARCHITECTURE.md` §12.2 (CONF/INI-сканеры), §12.5 (реестр, `paths`,
  37 языков, 64 слота).
- `docs/PLAN.md` M7.6 (B 37 / A 28), M8 — без изменений.
- `docs/REQUIREMENTS.md` — статус 24.11.
- `memo/log-macos.md` — записи 25.11 (языки, TTY, assets, md-блоб).
- `tests/test_asset_paths.h` — поиск образцов; `tests/test_brd_lex.c` —
  `nginx/apache/ssh/systemd/samba_kinds`, `lang_from_path`.
