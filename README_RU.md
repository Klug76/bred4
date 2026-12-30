# bred4

[EN](README.md) | **RU**

[![Download for Windows x64](https://img.shields.io/badge/download-Windows%20x64-2ea44f?style=for-the-badge&logo=windows)](https://github.com/Klug76/bred4/releases)

bred4 — текстовый редактор, написанный с нуля как замена Notepad и наследник
bred2/bred3. В его основе — собственная моноширинная сетка текста, а не движок
раскладки: DirectWrite поставляет глифы, а позиции колонок, ширины и попадание
мыши считаются по клеточной модели, в которой CJK, emoji и табы всегда
занимают целое число клеток.

Ядро — переносимый C17 без зависимости от `windows.h`. Windows-GUI добавляет
несколько C++ единиц трансляции поверх Direct2D/DirectWrite (рендерер,
print-painter и WinRT-фронтенд печати, тёмный хром, системные диалоги) плюс
вендоренный Darkmodelib; macOS-GUI — Swift/AppKit, консольный фронтенд (`br4`)
— C17. Базовая платформа Windows — Windows 7+ (Direct2D 1.0 / DirectWrite 1.0),
манифест PerMonitorV2 для HiDPI.

![Bred4 beta](docs/images/bred4-beta.gif)

## Возможности

- **Собственный сеточный рендерер** — раскладка только по видимой области,
  горизонтальное слайсирование очень длинных строк, точные ширины клеток для
  CJK/emoji/составных кластеров, отрисовка глифов ранами по видимому диапазону.
- **Рассчитан на большие файлы** — пул текста 512 МБ, построчные gap-буферы и
  инкрементальные кэши клеток; документ ограничен 256 МБ, около миллиона строк
  и минифицированные строки в несколько мегабайт остаются редактируемыми.
- **Редактирование** — undo/redo с коалесцированием и возвратом
  каретки/выделения (бюджет истории 32 МиБ на документ), потоковое и блочное
  (колоночное) выделение, колоночный буфер обмена, виртуальное пространство,
  настраиваемая ширина таба, word wrap, split view, подсветка парных скобок,
  crosshair, номера строк, невидимые символы, зум Ctrl+колесо.
- **Поиск и замена** — Two-Way, учёт регистра и целого слова, переход по кругу,
  замена всего, история поиска и замены.
- **Подсветка синтаксиса** — грамматики TextMate/VS Code, исполняемые
  собственным движком Pike-VM (два яруса, 43 языка), включая C/C++, C#,
  Python, TypeScript/JavaScript, JSON, HTML/CSS/XML, Markdown, PowerShell, PHP,
  LaTeX, CMake, Registry, YAML/Unity, HLSL/ShaderLab, Haxe, ActionScript 3,
  Shell/Bash, Swift, SystemVerilog/Verilog, Tcl, LS-DYNA, LS-PrePost, Diff,
  Git, Docker, Makefile, Surfer Script, nginx, Apache, Samba, systemd и ssh/sshd.
- **Диагностика** — проверка JSON/JSONC/JSONL (включая JSON Schema), HTML/XML,
  CSS, CSV/TSV, Batch/CMD, реестра Windows, INI/Samba/systemd,
  nginx/Apache/SSH config, CMake/Dockerfile/Makefile, flow/табов YAML,
  code fence Markdown, окружений и математики LaTeX, структурный баланс
  SystemVerilog и Tcl с красной волной, маркерами на гуттере, подсказками
  и переходом по F8.
- **Кодировки** — UTF-8, UTF-16 LE/BE, windows-1251, KOI8-R, OEM-866;
  определение по BOM и эвристикам, подсказки по расширению, побайтово-точный
  round-trip для недекодируемых байтов.
- **Три фронтенда** — Windows-GUI (Direct2D, опциональный бэкенд Direct3D 11),
  нативный macOS-GUI (AppKit/CoreText) и консольный редактор `br4` (ANSI-клетки,
  свой PDF-writer для печати). Общее переносимое ядро.
- **Интеграция с Windows** — одно окно на файл/процесс, MRU с позицией каретки,
  восстановление после падения/завершения сессии, отслеживание внешних
  изменений, настройки по типам, INI-файлы в `%LOCALAPPDATA%\Bred4`.

## Статус

Публичная бета: три фронтенда на одном ядре. Persisted-форматы
(`settings.ini`, `find.ini`, `mru.ini`, `paths.ini`, recovery-контейнеры) пока
не стабильны и могут меняться без миграции. Отзывы и баг-репорты:
[Issues](../../issues) и [Discussions](../../discussions).

## Загрузка

Windows-сборки публикуются на странице релизов как
`bred4-<версия>-windows-x64.exe` — один самодостаточный exe. C/C++-рантайм
слинкован внутрь, поэтому он работает на **Windows 7 SP1 и новее** без
Visual C++ Redistributable. Печать (Ctrl+P) использует системный print UI на
Windows 10 версии 1803 и новее; на Windows 7 её берёт на себя встроенное окно
печати с классическим диалогом (цветных emoji там нет). Поля печати
задаются в Settings → Print, в окне печати Windows 7 или флагами
`--margin-x-mm/--margin-y-mm` (0..50 мм, default 20/15); отсчёт идёт от края
печатной области, поэтому поле на бумаге — аппаратное поле принтера плюс
заданное.

Linux-сборки публикуются как `bred4-<версия>-linux-x86_64.tar.gz` с
терминальным фронтендом `br4`. Требования: x86_64, glibc 2.35 и новее (Ubuntu
22.04+, Debian 12+) и UTF-8-терминал; ассеты архиву не нужны. Elevated-save
чужого файла через `sudo` работает, только если `br4` и все каталоги до `/`
принадлежат root и не доступны на запись группе/другим; при установке в
пользовательский путь или с записываемым предком сохранение отказывает до
`sudo` и предлагает Save As. Альтернатива — `sudoedit` с `SUDO_EDITOR=br4`.

macOS-сборки workflow `macos-release` выкладывает как неподписанный артефакт
`bred4-<версия>-macos.zip`. В GUI те же поля печати задаются в панели печати
и в Settings → Print (0..50 мм, default 20/15): они врезаются в печатную
область, поэтому поле на бумаге — аппаратное поле принтера плюс заданное.
Консольный фронтенд собирается из исходников;
`./install.sh` устанавливает `br4` (ассеты терминальному редактору не нужны).
В macOS-версии `br4` встроенного elevated-save нет; используйте `sudoedit` с
`SUDO_EDITOR=br4`.

## Сборка

### Windows

Требуется Visual Studio 2026 (VS 18) с рабочей нагрузкой C++ и входящими в неё
CMake/Ninja:

```sh
build.bat Debug
```

Другие конфигурации:

```sh
build.bat Release
build.bat ReleaseStatic
build.bat DebugAsan
build.bat DebugStatic
```

`ReleaseStatic` — самодостаточная сборка: C/C++-рантайм слинкован внутрь,
поэтому она работает на чистой машине и на Windows 7, где текущий
VC++-редистрибутив не поддерживается. `Release` оставляет динамический CRT
для разработки.

Debug собирается в `build\` (там же `compile_commands.json` для clangd),
остальные конфигурации — в `build\<Конфиг>`. Скрипты ожидают Visual Studio по
пути `C:\Program Files\Microsoft Visual Studio\18\Community`; если она
установлена иначе, поправьте `VSDIR` в `build.bat` и `test.bat`.

### macOS

Нужны Xcode command-line tools (Swift 6) и Ninja. `./build.sh` по умолчанию
собирает Release:

```sh
./build.sh            # Release -> build/Release/bred4.app
./build.sh Debug      # Debug   -> build/bred4.app
./build.sh DebugAsan  # дерево C + TTY под санитайзером, без Swift-целей
./build.sh UBSan
./build.sh TSan
```

macOS-GUI — Swift/AppKit-бандл (`build[/Release]/bred4.app`); в том же дереве
собираются `br4` и портативный набор тестов.

### Linux и другие не-Windows хосты

Ядро, policy-проверки и TTY-фронтенд собираются любым C17-компилятором:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure
```

Win32- и macOS-GUI-цели в эту конфигурацию не входят, `br4` — входит.
Старые тулчейны и заметки по CentOS — в `docs/BUILD_LINUX.md`.

## Тесты

```sh
test.bat fast
test.bat full
```

`fast` — итерационный набор (около 20 с в Debug); `full` — блокирующий набор,
включая медленную проверку чек-инящихся таблиц.
`test.bat core|win32|slow` выбирает более узкие наборы, необязательный второй
аргумент задаёт `Debug` (по умолчанию), `ReleaseStatic`, `Release` или `Asan`.
`gate.bat` прогоняет Debug-сборку, полный Debug-набор тестов и неблокирующие
производительные тесты; `gate.bat release` собирает и гоняет `ReleaseStatic` —
ту же конфигурацию, что уходит в тег.

На macOS/Linux блокирующий набор — `ctest --test-dir build -LE perf`;
sanitizer-деревья строит `build.sh` (`DebugAsan`, `UBSan`, `TSan`).
Проверки `generated_tables`/`generated_lex_vm`/`grammars_manifest` держат
генерируемые таблицы и манифест грамматик в синхроне с источниками (нужен
Python 3).

## Документация

- `docs/REQUIREMENTS.md` — требования и статус
- `docs/ARCHITECTURE.md` — архитектура и инварианты
- `docs/PLAN.md` — этапы разработки
- `docs/notes/` — планы, аудиты и handoff'ы по этапам
- `memo/facts-*.md` — дежурные факты; `memo/log-*.md` — журналы работ
  (`memo.md` — индекс)

## Лицензия

[MIT](LICENSE). © 2026 Klug76.
