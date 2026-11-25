## 2026-11-24 — подсветка серверных конфигов (nginx/Apache/Samba/systemd/ssh) + View → Syntax в TTY

**Языки.** Пять языков добавлены в конец `BrdLang` (append-only): `nginx`, `apache`, `samba`, `systemd`, `ssh`; группа меню Build & Ops, всего B-языков 37 (A-таблиц по-прежнему 28 — для новых языков нет TextMate-грамматик VS Code, все пять B-only). Реестр `tools/langdefs.py` получил поле `paths`: фрагменты каталогов, совпадение по границе компонента, `/`≡`\`, регистронезависимо; порядок `brd_lang_from_path` — точные имена → `paths` → расширения, причём подсказка пути побеждает только нейтральный результат (нет языка или INI), поэтому `/etc/nginx/html/index.html` остаётся HTML, а `/etc/apache2/sites-available/*.conf` становится Apache. Покрыты `/etc/{nginx,apache2,httpd,samba,systemd,ssh}/`, `~/.ssh/`, `~/.config/systemd/`, каталоги `nginx/`, `apache2/`, `httpd/`; для INI добавлены `cnf`, `desktop`, `.gitconfig`, `.npmrc`, для SH — `.bash_profile`, `.zshenv`, `.zprofile`.

**B-лексер.** Новый `BRD_LEX_MODE_CONF` (nginx/Apache/ssh): директива в начале инструкции (строка, после `{`, `;`, `}` и `>`), `#`-комментарии, строки, `$var`/`${var}`/`%{var}`/`%h`, числа, значения-константы; `BRD_LEX_F_ANGLE` для Apache — `<VirtualHost *:80>` (имя TAG, числа/переменные в аргументах) и перенос `\` через `LS_CONF_CONT`. Samba/systemd — INI-сканер: `[global]`/`[Service]` → TAG (раньше секция пропускалась), `%m`/`%i` → VARIABLE, числа, `yes/no/on/off/auto` → CONST. Таблицы перегенерированы, пять новых `types/brd_lex_tables_*.c` в CMake.

**TTY.** Тулбара нет, поэтому View → Syntax: динамическое подменю из `brd_lang_group_*` (Auto, Off, заголовки групп, языки), галочка на текущем; dropdown получил общую прокрутку (`top`/`sub_top`, PgUp/PgDn/Home/End, кламп без переноса), при открытии Syntax подменю встаёт на checked-язык. `tty_session_set_language` (-1 auto / 0 off / BrdLang), `sess.lang_manual`; выбор пишется в `mru.ini` (`brd_mru_set_lang`), при открытии файла MRU-lang применяется, Save As сбрасывает на auto. Заодно починены устаревшие счётчики `k_sections` (View 4 при 5 пунктах, Search 9 при 11) — теперь `ARRAY_LEN`.

**Проверки.** `test_brd_lex` 45/45 (новые `nginx_kinds`/`apache_kinds`/`ssh_kinds`/`systemd_kinds`/`samba_kinds`, пути, пары), `test_brd_mru` с `SetLanguage`, `test_tty_app` (применение/персистентность и прокрутка/Off), `ctest -LE perf` 55/55, `gen_lang_table.py --check` и `gen_lex_tables.py --check` чистые. Win32-сборка на mac не проверялась: 37 языков укладываются в 64 ID-слота, статический assert в `win_main_internal.h`. Коммиты `7295d77` (языки и B-лексер) и `0e64d13` (TTY-меню).
## 2026-11-25 — свежий md-блоб tier-A (генераторный чек был красным)

**Диагноз.** `python3 -I tools/gen_lex_vm.py --all --check` падал только на `md`: checked-in 7 430 664 Б против fresh 7 430 840 Б (+4 инструкции, +2 программы; `ins`/`progs`/`rules`/`states` отличались, остальные массивы — строки, trie, fence — совпадали). Генератор и грамматики с коммита `f22a3fc` (20.11) не менялись, а размер дельты слишком мал, чтобы объясняться пропущенными новыми грамматиками: сборка md без `source.diff`/`source.dockerfile`/`source.makefile`/`text.git-commit` даёт 7 388 264 Б, то есть старый блоб их уже содержит. Python 3.9.6 и 3.13.0 на одной машине дают одинаковый fresh-образ, повторные прогоны стабильны — версионного дрейфа нет; старый блоб, судя по всему, снят с другого локального состояния `tmparse`/грамматики до коммита.

**Фикс.** `python3 -I tools/gen_lex_vm.py --lang md` (1658364 comp / 7430840 raw), пересборка. `test_brd_lex_a`/`test_brd_lex_a_tables`/`test_brd_lex_a_doc` — passed (golden md не поехал), `ctest -LE perf` 55/55, `gen_lex_vm.py --all --check` — чисто (0 OUT OF DATE). Закоммичен только сгенерированный `brd_lex_vm_blob_md.c`; поведение подсветки на корпусе не изменилось.
## 2026-11-25 — визуальные образцы серверных конфигов в assets

**Образцы.** В `assets/` добавлены `nginx.conf`, `httpd.conf`, `smb.conf`, `demo.service`, `sshd_config` — по одному на новые языки; имена выбраны так, чтобы автоопределение срабатывало без подсказок `paths` (точные имена `nginx.conf`/`httpd.conf`/`smb.conf`/`sshd_config` и расширение `.service`). `assets/README.md` дополнен. Автотесты `assets/` не читают (фикстуры — в `tests/assets/`), это ручная приёмка.

**INI-переменные.** Образец выявил, что `$MAINPID` в systemd не красился: `scan_ini` знал только `%`-спецификаторы. Условие расширено до `%`/`$` (обе формы: `$NAME`, `${NAME}`), тест `systemd_kinds` дополнен строкой `ExecReload=... $MAINPID`. `ctest -LE perf` 55/55.
## 2026-11-25 — assets разложены по группам меню Syntax

**Структура.** Языковые образцы переехали в `assets/lex/<group-id>/` (id из `tools/langdefs.py GROUPS`: programming, scripting, web, data, build, vcs; shaders пока пуст), роль-каталоги — `render/` (foo*/frames/bug), `perf/` (sample_minified.js, sample_mega.json), `encodings/` (кодовые страницы/BOM/EOL). `bench/` и `acceptance/` остались на месте. Имена файлов не менялись, поэтому автоопределение по basename/расширению и подсказки `paths` не затронуты. Правило «каталог = id группы из `GROUPS`» записано в `assets/README.md`.

**Тесты.** Поиск ассетов вынесен в `tests/test_asset_paths.h` (`asset_find_path`: roots × subdirs); `asset_open_or_skip`, `test_brd_detect.load_asset` и `test_brd_snapshot.load_asset` используют его. Прямые пути поправлены: три monkey-теста и `test_brd_doc_stress` — `lex/programming/sample_lang_jp.hx`, `bench_search` — `perf/sample_minified.js`. Живые доки (`ARCHITECTURE`, `PLAN`) обновлены; `docs/notes`/`archive` не трогались (исторические пути). `ctest -LE perf` 55/55; Win32-тесты на mac не собирались, в них менялись только пути.
## 2026-11-25 — недостающие языковые образцы в assets/lex

**Покрытие.** После переезда в группах не было визуальных образцов для C#/AS3/C++ (был только bench-корпус), Python/PowerShell/Batch, HTML/CSS, YAML/INI/comma-CSV/TSV, HLSL/ShaderLab, Git Commit/Rebase. Добавлены по одному: `sample.cs`, `sample.as`, `sample.cpp`, `sample.py`, `sample.ps1`, `sample.bat`, `sample.html`, `sample.css`, `sample.yaml`, `sample.ini`, `sample.csv`, `sample.tsv`, `sample.hlsl`, `sample.shader`, а также `COMMIT_EDITMSG` и `git-rebase-todo` (канонические имена — автоопределение по basename). Имена `sample.<ext>` дают автоопределение без `paths`; README дополнен правилом «на каждый язык — минимум один sample.<ext>».

**Проверки.** Маппинг расширений/имён уже покрыт `test_brd_lex.lang_from_path` (cs/as/cpp/py/ps1/bat/html/css/yaml/ini/csv/tsv/hlsl/shader, COMMIT_EDITMSG, git-rebase-todo); образцы — данные, тесты их не читают, `ctest -LE perf` 55/55 без изменений.
## 2026-11-25 — handoff по серверным конфигам, TTY-меню и assets

**Документ.** `docs/notes/handoff_server_langs_2026-11-25.md`: решения (пять языков B-only, `paths` в реестре, подменю View → Syntax в TTY, гибридная раскладка assets), таблица коммитов `7295d77`…`23ec428`, инварианты (append-only enum, порядок детекта, ограничения B-тира, MRU-lang, поиск ассетов), гейты (ctest 55/55, `test_brd_lex` 45/45, `test_tty_app` 137/137, `test_brd_mru` 13/13, генераторы чистые), ручная приёмка за автором и backlog (A-тир для пяти языков, TOML, CONF-волна, фильтр в TTY-подменю). Win32 не собирался; md-блоб перегенерирован, `--all --check` чистый.
## 2026-11-25 — повторный аудит MRU-ключа: канон из сессии, без ФС в UI

**Документ.** `docs/notes/audit_mru_keys_2026-11-25.md` — повторный аудит MRU-API с учётом кросс-платформенности и требования «никогда не обращаться к файлу, который не открываем/не записываем». Заменяет §3–§4 и W1–W4 в `plan_win_mru_canon_2026-11-24.md` (в старом файле — шапка-указатель). Код не менялся.

**Контракт.** Ключ MRU = абсолютный путь в каноническом написании ОС на момент последнего open/save: win — `WinDocMeta.canon` (сессия уже снимает его на install и save_committed), tty — `realpath` в FS-owner `tty_file_io`, mac GUI — `resolvingSymlinksInPath` в `MacSession`. Ядро сравнивает побайтно: A-Z-свёртка `path_eq` ложна на case-sensitive ФС и неполна для не-ASCII на NTFS/APFS; при канонических ключах она не нужна. Наследие приводится к ключу только при открытии файла, чистыми строковыми сравнениями (win `CompareStringOrdinal(TRUE)`, mac `caseInsensitive`); load/menu/save/forget не трогают пользовательские файлы.

**Находки.** W4 win-плана (до 16 `CreateFileW`+`GetFinalPathNameByHandleW` на save под мьютексом в UI-потоке) противоречит шапке `check_fs_policy.cmake:3-8` и ограничению `win_path_canonical` четырьмя файлами-владельцами; W1/W2 потребовали бы расширить allowlist. tty нарушает правило сейчас: `tty_session_load_mru` гонит `realpath` по всем записям на старте, а токена `realpath(` нет в `check_fs_policy_tty.cmake`. mac не канонизирует вообще — симлинк/регистр дают дубли, сохранённый вид не находится при другом написании. Проба libc `realpath` на macOS: нормализует симлинки, `/tmp`→`/private/tmp` и регистр каждого компонента (`readme`→`README`, `subdir/file.txt`→`SubDir/File.txt`) — POSIX-ключ валиден и на mac. Плюс `stamp` берёт максимум из головы списка (будущий `used_ft` ломает порядок), доки пишут `version=1` при коде v2.

**План.** M0 ядро (точное сравнение, `stamp`-max, контракт, правка трёх тестов + два новых), M1 win (ключ из `meta.canon`, адаптация наследия при touch, load только лексический, тесты «load/save не трогают пути», «touch после удаления файла»), M2 tty (`tty_file_canonical` + policy-токен, load без ФС, отброс относительных записей), M3 mac (канон в `MacSession`, адаптация в `MruStore.touch/view`), M4 доки. Порядок: M0+M2+M3 на маке, M1 на Windows.
## 2026-11-25 — MRU: ревизия 2 — без канонизации, регистр свёрткой в ядре

**Уточнение автора.** Фризы недопустимы, дубликаты из-за сим- и хардлинков приемлемы. Отсюда отказ от канонизации пути в MRU целиком: не нужны ни `GetFinalPathNameByHandleW` на save (W4 win-плана), ни `resolvingSymlinksInPath` на mac, ни `realpath` на load в tty.

**Новое решение.** Ключ — абсолютный путь в написании вызывающего на момент open/save (win `win_path_lexical` — чистая алгебра; tty — уже абсолютный путь сессии, `realpath` остаётся только на open/save; mac — путь из панели). Регистр: `BrdMru.fold_case`, включается платформой до parse/merge; свёртка — простой Unicode case fold (таблица `brd_uni_fold` в ядре уже есть), тот же класс, что upcase-таблицы NTFS/APFS; Linux — байтовое сравнение. Совпадение по идентичности усыновляет новое написание, поэтому подпись в меню не застревает; легаси-записи с другим регистром схлопываются уже на load без ФС. `stamp` — максимум по списку.

**Документ.** `docs/notes/audit_mru_keys_2026-11-25.md` переписан в ревизию 2; шапки-указатели в `plan_win_mru_canon_2026-11-24.md` и `audit_mru_api_summary_2026-11-25.md` поправлены. План: M0 ядро (fold-флаг, Unicode-свёртка, усыновление написания, stamp), M1 win (флаг + тесты, канонизации нет), M2 tty (`realpath` в `tty_file_io` + policy-токен, load без ФС), M3 mac (`MruStore` fold + view по регистру), M4 доки. Код не менялся.
## 2026-11-25 — MRU API: свёртка регистра в ядре, tty без ФС на load, mac fold

**Ядро.** `BrdMru.fold_case` + `brd_mru_set_fold_case`; `path_eq` — байтовое сравнение или простой Unicode case fold (`brd_uni_fold` + вокеры `brd_sesc_*`) вместо A-Z свёртки; совпадение усыновляет написание вызывающего (`touch`/`update_view`/`set_lang`); `stamp` — максимум по списку. Контракт — в шапке `brd_mru.h`. `test_brd_mru` 16/16: новые `CaseVariantsDifferWhenExact`, `FoldMergesCaseVariantsAndAdoptsSpelling`, `StampUsesListMax`; старые кейсы с другим регистром переведены на точное написание; `ParseTolerance` включает fold.

**tty.** `realpath` перенесён в FS-owner `tty_file_io` (`tty_file_canonical`) и вызывается только на open/save; `tty_session_load_mru` больше не резолвит записи, относительные отбрасываются; `tty_file_names_fold_case()` (mac true / Linux false) ставится в `tty_app_init` и в локальный `disk` при commit. В tty-policy добавлен токен `realpath(` (владелец `tty_file_io.c`) и маска `brd_mru_remove(` → `brd_mru_edit(` (гейт ловил подстроку `remove(`). Тесты: `MruLoadDropsRelativePaths`, `MruLoadDoesNotResolvePaths`, `MruUsesTheHostCaseRule`; `test_tty_app` 139/139.

**mac.** `MruStore` ставит fold; `view(for:)` сравнивает `.caseInsensitive`; тест — регистр схлопывается, написание обновляется, симлинк и цель остаются двумя записями. После смены раскладки `BrdMru` удалены stale `*.swift.o` (иначе SIGTRAP). `test_session_mac` зелёный.

**Проверка.** `ctest -LE perf` 55/55. Handoff для win-линии — `docs/notes/handoff_win_mru_2026-11-25.md` (M1: включить fold в трёх точках `win_mru.c` + четыре теста; W1/W2/W4 не реализовывать). Обновлены `PLAN.md` M5.5 и `ARCHITECTURE.md` D5 (v2, правило ключа).
## 2026-11-25 — поправка по MRU: маска в policy не понадобилась

Отбрасывание относительных записей при load сделано компакцией списка (free + сдвиг), а не `brd_mru_remove` по пути: на mac свёртка могла снять не ту запись, если в списке оказались две относительные записи, различающиеся регистром. Поэтому маска `brd_mru_remove(` в `check_fs_policy_tty.cmake` убрана — токен `realpath(` остался. Тест `MruLoadDropsRelativePaths` расширен двумя относительными записями с разным регистром; `test_tty_app` 139/139, политики зелёные.
## 2026-11-25 — GUI-приёмка mac: 37 языков, пять образцов и фикс сдвига палитры

**Приёмка.** `build/bred4.app` открыл пять образцов (`assets/lex/build/*`) и `paths`-случай (`etc/nginx/sites-available/default` без расширения) — подсветка на всех, подсказка пути работает. View → Syntax: Auto/Off + 7 групп, 37 языков, пять новых (Nginx, Apache, Samba, systemd, SSH Config) в Build & Ops. Ручной выбор Nginx применён к `neutral.txt` — палитра сменилась.

**Дефект (исправлен).** Markdown в mac GUI был целиком красным: `RowCache` клампил kind в style как `min(kind,14)+1`, а `RowPainter` индексировал `syntax[style-1]`; Windows индексирует `style-2`. Сдвиг на слот: comment→string, string→keyword, type→function, markup→invalid (красный), invalid→markup. Исправлено: style = `min(kind,15)+1` (kind 15 → style 16), новый `RowPainter.syntaxColor(style:theme:)` индексирует `style-2` и отдаёт `fg` для style < 2 — как в win. Регресс-тест в `test_render_mac` (style 2 → comment, markup → 13, invalid → 14, style 1 → fg).

**Проверка.** `test_render_mac` зелёный (новые строки), `ctest -LE perf` 55/55. Тестовые записи MRU (`/tmp/bred4-accept/*`) убраны из `~/Library/Application Support/Bred4/mru.ini` после закрытия окон, прежние записи остались.
## 2026-11-25 — Dock-запуск GUI: симлинк ~/Applications/bred4.app

Создан `~/Applications` и симлинк `bred4.app` → `build/bred4.app`; приложение запущено из него (`open ~/Applications/bred4.app`, pid 22713). LaunchServices отдаёт разрешённый путь (`lsappinfo` → `bundle path = .../build/bred4.app`), поэтому «Keep in Dock» из меню работающего приложения, скорее всего, запинит build-путь, а не симлинк; проверка — `defaults read com.apple.dock persistent-apps` после pin. Install-правило для `bred4_mac` отложено до стабилизации Release (записано в `facts-macos.md`).
## 2026-11-25 — mac-иконка без бейджа «4»

Из `tools/make_icon_mac.swift` убрана красная вкладка с цифрой «4» (читалась как бейдж непрочитанных уведомлений) вместе с `drawFour` и `import CoreText`; `res/bred4_1024.png` и `res/bred4.icns` перегенерированы, бандл пересобран, приложение перезапущено из `~/Applications/bred4.app`. Win32 `res/ico1.ico` не трогался — mac-иконка отдельная.

Dock-pin, сделанный пользователем, лёг на `build/bred4.app`, не на симлинк (`defaults read com.apple.dock persistent-apps` → `file:///Users/.../build/bred4.app/`): LaunchServices отдаёт разрешённый путь. Симлинк остаётся для запуска, Dock — на build-пути; после `clean.sh` иконка оживает после следующей сборки. Сразу после пересборки Dock показывал старую иконку: помогли `lsregister -f` на бандл, чистка `$TMPDIR/../C/com.apple.iconservices` и `killall Dock` (перезапуск Dock сам по себе кэш не сбрасывал). После этого иконка в Dock новая, без бейджа.
## 2026-11-25 — Markdown: заголовки/код/ссылки по классам, контраст markup

**Находка.** Подсветка md работала, но все `markup.*` и `meta.heading` шли в один класс markup (kind 14): заголовки/жирный/курсив одним серым, отсюда «выключенный» вид; цвет слота (0.30) почти совпадал с текстом (0.12).

**Правки.** `scope_class` в `gen_lex_vm.py` и `make_lex_a_golden.py`: `markup.heading`/`meta.heading` → keyword (3), `markup.inline.raw` → string (2), `string.other.link`/`markup.underline.link`/`constant.other.reference.link` → variable (8), остальной markup — 14. Перегенерены блобы md, php и cpp (в php/cpp тоже есть markup-scopes) и `markdown.gold`; `gen_lex_vm.py --all --check` чист. Две проверки в `test_brd_lex_a` обновлены (ссылка → VARIABLE, заголовки → KEYWORD). Слот markup в светлых темах `win_theme.c` и `RowPainter.Theme` поднят 0.30 → 0.42. Живая проверка: заголовки синие, inline-код красный, ссылки синие, C внутри ```-блока по-прежнему цветной.

**Гейт.** `ctest -LE perf` 55/55.
## 2026-11-25 — handoff для win-линии по классам Markdown

`docs/notes/handoff_win_md_kinds_2026-11-25.md`: что приезжает win-линии pull'ом (`688d676` — mac-палитра к виду win, `62d8eca` — Dock/install-факты, `b24c3a7`/`8f75bd8` — mac-иконка, `8ec0728` — классы md и `markup` 0.30→0.42), почему md и на Windows выглядел плоско (все `markup.*` шли в kind 14), что проверить (Debug-гейт и perf, `test_brd_lex_a` с новым `markdown.gold`, `gen_lex_vm.py --all --check` на Windows, живая приёмка: синие заголовки, красный inline-код, синие ссылки, цветной C в ограждении), инварианты (два одинаковых `scope_class` в генераторах, блобы только генератором, номера классов не менялись, bold/italic — отдельный этап) и что Windows-иконка не тронута.
## 2026-11-25 — A0: профиль core-поиска и замены в Release

**Стенд.** Release (`./build.sh Release`), Apple M2, macOS 27.2.1, AppleClang 21, `bench_search` (FLO_DEBUG_MODE=0). Ассеты: 2.3 МБ minified (`assets/perf/sample_minified.js`), 10 МБ генератор «alpha beta gamma delta\n» (455 903 строки, столько же совпадений `beta`), синтетический лог 20 МБ (225 501 строка по 93 Б, `request` в каждой, `boot:` только в первой). Новые сценарии в `tests/bench_search.c`: итерация — одно действие пользователя (нажатие F3, один символ набора, пара проходов wrap, count/collect/Replace All); отдельно снят mac-путь `FindController` (набор идёт через `brd_find_collect`, навигация — search + collect).

**Полный проход.** 10 МБ — 24.5 мс вперёд и назад (≈2.4 мс/МБ), 20 МБ лог — 46.6 мс, диапазон в 1/10 документа — 2.44 мс. Wrap-пара (промах от хвоста + проход с начала) — 88.9 мс, то есть ровно два прохода. Поиск после правки — те же 24.6 мс: «свежесть» по `content_version` не ускоряет сам скан, она лишь избавляет от повторного прохода — которого сейчас нет.

**Набор.** 2.3 МБ minified — 4.8 мс/символ; 10 МБ — 24.4 мс (чистый search) и 24.9 мс (mac через collect: массив матчей на этом сценарии почти не виден); 20 МБ лог — 47.1 мс/символ. У mac дебаунса нет: `controlTextDidChange` → `query.didSet` → `collect()` синхронно, у win — 150 мс.

**Навигация mac.** F3 на 10 МБ — 49.6 мс, на 20 МБ логе — 93.6 мс, wrap — 133 мс (search + повторный проход + collect). Список совпадений при навигации не меняется, поэтому collect избыточен, пока `content_version` тот же: это вдвое дешевле любого кеша.

**Replace All.** Count (search+stats) и collect стоят одинаково: 1k — 54 мкс, 100k — 5.34 мс, 455k — 24.4/25.0 мс; массив матчей рядом со сканом не заметен, то есть A1 (count без массива) выигрывает только память, а не время. Доминирует применение: All 1k — 1.30 мс, 100k — 126 мс, 455k — 573 мс, ≈1.2 мкс/матч; на 455k скан — 4% времени, столько же снимает второй count-проход win.

**Вердикт по A3.** Кеш матчей как средство от набора не оправдан: шаблон меняется на каждое нажатие. Для навигации он дал бы lookup вместо 49.6/93.6 мс, но на mac сначала дешевле убрать избыточный collect и поставить дебаунс набора; на 20 МБ 47–133 мс — это как раз они. A2 (early-exit без total) в лучшем случае сокращает навигацию до первого хита, но требует решения автора по счётчику «N of ?». Одиночный проход 10 МБ (24.5 мс) — верх полосы 16–30 мс, типовой файл ≤2–3 МБ (2–5 мс) кеша не требует. Числа — в `memo/facts-common.md`, mac-путь — в `memo/facts-macos.md`; прогон всех 25 бенчмарков зелёный.
## 2026-11-25 — mac find: без повторного collect и с дебаунсом набора

**Правки.** `FindController.collect()` запоминает `content_version`, и `find()` больше не пересобирает список совпадений, если документ не менялся: раньше каждая навигация стоила двух полных проходов (search + collect), теперь одного. `AppController.controlTextDidChange` ставит таймер 150 мс (как `FIND_LIVE_MS` у win) и применяет текст одним проходом; отложенный ввод досрочно применяется перед Find Next/Previous, Replace, Replace All, переключением Case/Whole Word и показом панели, а Esc, закрытие панели и смена панели таймер отменяют.

**Проверка.** Новый тест в `test_find_mac`: правка документа без `invalidate()` (версия сменилась) заставляет `next()` пересобрать список — total 4→5, matches 4→5; зелёный. `ctest -LE perf` 55/55, Debug собирается без предупреждений.

**Эффект.** По числам A0 (Release/M2): F3 на 10 МБ 49.6 → 24.5 мс, на 20 МБ логе 93.6 → 46.6 мс, wrap 133 → 88.9 мс; набор на 20 МБ — 47.1 мс на проход, но теперь раз в паузу, а не на каждый символ. Бенчмарки двойного mac-пути из `bench_search` удалены (моделировали снятый код), остались core-сценарии и `TypingMac*` — набор через collect. Кеш A3 остаётся закрытым; следующий пункт — A2 (early-exit без total): 46.6 мс на проход 20 МБ всё ещё выше полосы 16–30 мс, но требует решения по счётчику «N of ?».
## 2026-11-25 — A2: early-exit навигация в ядре

**API.** `brd_find_next` — тот же хит и ранг, что у `brd_find_search`, но скан останавливается, как только хит известен (вперёд — на хите, назад — при выходе за `from_row`); document-wide total не считается. `brd_find_count` — полный проход без массива для отложенного счётчика. Общий clamp вынесен в `clamp_search_from`, чтобы оба входа не разъезжались. Тесты: эквивалентность `find_next` полному поиску (5 шаблонов × 4 набора флагов × все строки/колонки × оба направления, плюс диапазон) и `find_count` == collect; `test_brd_search` 29/29, ctest 55/55.

**Числа (Release/M2, старт из середины документа).** Вперёд 10 МБ 24.5 → 12.3 мс, назад 24.3 → 12.2 мс, лог 20 МБ 46.6 → 23.4 мс; редкий шаблон за кареткой (`boot:` в 20 МБ) — 44.5 мс, то есть при промахе хвост всё равно сканируется до конца, выигрыш только когда хит ближе к началу. Ранг остаётся точным: он считается от начала диапазона, поэтому префикс до хита скан не пропускает.

**mac.** `FindController.find()` переведён на `brd_find_next`; `total` берётся из последнего collect (он есть после набора и после каждой инвалидции), поэтому счётчик точен и ветка «N of ?» на mac не понадобилась — `brd_find_count` остаётся для win/tty, где навигация может идти без списка совпадений. Остаток mac-пути: `paneEdited` на каждую правку документа зовёт `invalidate()` → полный collect (24.9/47 мс на 10/20 МБ при открытом find) — кандидат на такой же дебаунс отдельным шагом.
## 2026-11-25 — B0: замена отвергает EOL

**Правка.** `brd_doc_replace_matches` и `brd_doc_replace_spans` проверяют `rep`/`new_bytes` на CR/LF и возвращают false, не трогая документ и историю: контракт «rep без EOL» в `brd_doc.h` был, проверки не было. Это закрывает путь, где вызов из кода вставил бы `\n` внутрь строки; сегодня спасало только однострочное поле ввода.

**Проверка.** Новый тест `ReplaceRejectsEolBytes` в `test_brd_search` (30/30): `a\nb`, `a\rb` и спан с EOL не меняют текст и `content_version`, undo-записи нет; `ctest -LE perf` 55/55. Многострочная замена (B1) остаётся отдельным этапом — теперь она обязана идти через новый op, а не через этот API.
## 2026-11-25 — handoff win-линии по fast-path поиска

`docs/notes/handoff_win_search_fastpath_2026-11-25.md`: что приезжает pull'ом (`brd_find_next`/`brd_find_count`, общий `clamp_search_from`, guard EOL в замене), что осталось win-side (A1 — один collect на Replace All вместо count+collect, ~4% времени на 455k), числа A0/A2, что проверить (`test_brd_search` 30 кейсов, `test_find_win32`/`test_edit_win32`, живая приёмка F3/счётчик/Replace All, `bench_search` на win), закрытие A3 числами и семантика «N of ?» для win, список файлов.
## 2026-11-25 — mac: подсветка пересобирается по паузе

**Правки.** `paneEdited` больше не зовёт `find.invalidate()` на каждую правку документа: пока в панели есть запрос, пересборка списка откладывается на 150 мс и схлопывает серию правок в один проход. Команды, читающие `current`, досрочно применяют отложенный refresh (`Replace`), навигация и Replace All таймер отменяют (find сам пересоберёт список по `content_version`, а replaceAll собирает его сам). Заодно убран дублирующий `find.invalidate()` в `replaceAllAction` — `replaceAll` уже делает collect. Таймер отменяется на Esc, закрытии панели, смене панели и закрытии сессии.

**Проверка.** Debug собирается без предупреждений, `ctest -LE perf` 55/55. Живая GUI-приёмка не делалась — запуск `bred4.app` требует разрешения автора; по числам A0 одна правка при открытом find стоила полного collect (24.9 мс на 10 МБ, 47.1 мс на 20 МБ), теперь это один проход на паузу.
## 2026-11-25 — B1: multi-line замена

**Ядро.** Новый `BRD_OP_REPLACE_BLOCK` и `brd_doc_replace_block`: матчи группируются в run'ы — максимальные серии соседних строк, в каждой из которых есть матч; строки между run'ами не трогаются вовсе. Payload: `u32 run_count`, квады `{row, old_count, new_count, first_col}`, затем старые и новые строки (`u32 len` + байты + `u8 eol`). Forward собирает новые строки из `rep` (LF режет строку: промежуточные куски получают `paste_eol`, последний — EOL исходной строки), undo/redo replay байт-в-байт одной записью истории. Forward всегда растёт (заменённая строка даёт ≥1 новую), поэтому fill идёт справа налево; undo сжимает и идёт слева направо. Escape-счётчики, cells/max_cells и lex/diag-инвалидация обновляются как у прочих bulk-правок.

**Уведомление.** В `BrdEditInfo` — `is_block/block_undo/block_runs/block_run_count`; `brd_view` мапит точку через run'ы (внутри run'а — начало run'а и `first_col`), wrap-слой и mac `applyWrapEdit` сбрасывают раскладку (пересборка ленивая), win `edit_step_rows` считает всё ниже первого run'а стейлом.

**mac UI.** Поле замены принимает `\n`: Cmd+Enter вставляет видимые два символа, реальный LF из буфера тоже проходит, `\\` даёт один `\`, CR по-прежнему отвергается. `FindController` выбирает block-путь по наличию LF; Replace One тоже умеет multi-line.

**Проверка.** `test_brd_search` 33/33 (3 новых: один run с undo/redo и `brd_doc_validate`, два run'а с нетронутыми строками и маппингом точки, EOL при split), `test_find_mac` зелёный (multi-line Replace All и Replace One, одна undo), `ctest -LE perf` 55/55, ASan-прогон `test_brd_search` чист. `Replace.AllMultiline100k` (100k матчей → 200k строк + undo) — 140 мс; до фикса O(n²) в построении payload было 11.3 с (для каждой строки run'а перебирались все матчи run'а).
## 2026-11-25 — живая приёмка B1 в mac GUI

**Сценарий.** Release-бандл открыл `accept.txt` («foo bar foo / keep line / foo tail»), Cmd+F → «foo» (3 совпадения), Cmd+Opt+F → поле замены, Cmd+Enter + «X» + «Y», Replace All.

**Найденный дефект.** Первая сборка Cmd+Enter проглотила: AppKit мапит аккорд в `insertNewlineIgnoringFieldEditor:`, а не в `insertNewline:`, поэтому делегат `control(_:textView:doCommandBy:)` не срабатывал (в поле осталось «XY», перевод строки не вставился). Фикс: `FindPanel.performKeyEquivalent` перехватывает Cmd+Return, пока первым респондером стоит поле замены, и вставляет видимые `\n`. Делегатный метод удалён.

**Результат приёмки.** Replace All дал ровно 6 строк: `X`, `Y bar X`, `Y`, `keep line`, `X`, `Y tail` (два run'а: строка 0 и строка 2, `keep line` не тронута), статус «No results». Cmd+Z вернул исходные 3 строки одной отменой, Save снова disabled (документ на точке загрузки), Cmd+Q закрыл приложение без промпта; процесс завершился, `pgrep bred4` пуст. Подсветка/счётчик после Cmd+Opt+F показали «1 of 3».
## 2026-11-25 — Q1: Find in Selection в mac GUI

**Что сделано.** `FindController` получил снимок `BrdFindRange`: все запросы (find/collect/replaceAll) идут с ним, wrap остаётся внутри диапазона (вперёд — row0/col0, назад — row1/col1, как в core `es_find_run`). В панели появился чекбокс Selection — отдельной четвёртой строкой (панель 500×184), чтобы кнопки не сжимались; включение снимает текущее stream-выделение, block и пустое выделение отвергаются с beep. Любая правка документа, смена панели, Esc/закрытие панели сбрасывают range и галочку — как win: снимок байтовых колонок после правки не якорится. Чекбокс доступен при наличии stream-выделения или уже включённого тоггла; состояние обновляется при показе панели и когда панель снова становится key.

**Приёмка (Release, живая).** Файл «foo bar foo / foo keep / tail foo», выделены строки 1–2: до включения — 4 совпадения, после Selection — 3; Next 4 раза прошёл 1→2→3→wrap 1 внутри выделения. Replace All с «X» заменил только 3 (строка 3 «tail foo» нетронута), галочка сбросилась после правки; Cmd+Z вернул исходник, Save disabled, Cmd+Q закрыл приложение чисто.

**Тесты.** `test_find_mac` + `testFindInSelection`: в диапазоне total 2, wrap внутри, Replace All заменяет 2 из 3, undo одной записью, снятие range возвращает whole-document total 3; `ctest -LE perf` 55/55.
## 2026-11-25 — handoff по закрытому блоку поиска/замены

`docs/notes/handoff_mac_search_replace_close_2026-11-25.md`: состояние `c09527a`, список коммитов блока, что появилось в ядре (`brd_find_next`/`brd_find_count` с общим clamp, `BRD_OP_REPLACE_BLOCK` и `is_block`, guard EOL), mac-обвязка (дебаунсы набора и пересборки подсветки, Q1 range-снимок, Cmd+Enter через `performKeyEquivalent`, block-путь замены), числа Release/M2, как повторять проверки и ASan на mac, инварианты и ловушки (направления fill, память payload, ранг и префиксный скан, снимок range, Swift-объекты после layout-правок, B2-молчание), что дальше (B2, A1 win-side, отложенные install/CI).
