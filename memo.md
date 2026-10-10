# bred4 — технический журнал

## 2026-10-10 — Разведка наследия и оживление d2d_two_lines2

### Разведка (суб-агенты, English-отчёты сохранены в чате сессии)

**bred4_deprecated_prototype** (~9.7k LOC, C17 + один C++ wrapper, CMake, 96 utest-тестов):
- Причина провала: доверие дробным advance'ам DirectWrite для моноширинной сетки + полный
  `IDWriteTextLayout` всей строки на каждый видимый ряд на каждый кадр (убивает minified-файлы).
- Спасаемое: `flo_pool` (pool с двойными указателями: клиент держит `void**`, пул сам
  переписывает слот при перемещении блока; guard-страницы, ленивый commit/decommit,
  FLO_DEBUG_MODE=2 самотест при каждой дефрагментации; 9 тестов + бенч) — переносим как есть.
- Спасаемое: DESIGN.md (`E:\cpp\work\1\docs\DESIGN.md`, 1903 строки, журнал решений);
  bred4memo.txt (CP866, идея: сырые байты на строку + ленивый lenient-декод, на сохранение
  нетронутые строки пишутся как raw, WTF-8 сохраняет непарные суррогаты).
- Спасаемое: схема «принудительных ширин ячеек» (DESIGN.md:1837-1903): классификация кластеров
  по ИЗМЕРЕННОЙ ширине (`cells = max(1, round(w/cell_w))`), `span.width = cells*cell_w`,
  сегментный рендер с центрированием широких кластеров — проект игры, никогда не кодился.
- Спасаемое: fast/slow path (порог 0x1100), кластерный кэш на ряд с `content_version`,
  `GetClusterMetrics` (НЕ HitTestTextRange), ручное слияние RI-пар (флаги), каретка по
  trailing edge, vtable-шов рендерера, identity-96-DPI + ручное масштабирование в пикселях,
  undo без текста для ENTER/MERGE, коалесцирование DELETE_BACK назад, группы с range-аннотацией
  и ОДНИМ уведомлением на группу (профилированная O(n²) ловушка), рост max_line_width
  синхронно / усадка фоновым сканом с QPC-бюджетом, h_scroll в пикселях, goal_cell как доля ячейки.
- НЕ повторять: кастомный DrawGlyphRun-перехват advances при использовании DrawTextLayout
  для хит-теста (перекрытия); полный layout строки; N уведомлений на многострочную правку;
  strict UTF-8 → U+FFFD как единственный путь (теряем байты при сохранении).

**Сравнение d2d_two_lines (0) / 1 / 2:**
- (0) — демонстрация проблемы: один TextLayout на весь текст, дробные advance.
- (1) — успех: нарезка видимого окна (+запас), сетка `ClusterInfo{textPos,len,cols,gridX}`
  вне DirectWrite, кастомный `IDWriteTextRenderer` переписывает `glyphAdvances`/
  `glyphOffsets` (`newAdvances[first] = cols*cellW − Σ хвостовых advance`), кластерная карта
  рантайн-относительная (+textPosition!), cellW = 12×'M'/12 со снапом 1/3 px, NO_WRAP +
  SetIncrementalTabStop(0), EAW-таблица (частичная), лог 9.5 МБ доказывает 18→20 (CJK),
  24.71→20 (emoji). Минус: HwndRenderTarget → bitmap-emoji монохромные; SetDrawingEffect
  на кластер режет на 1-глифовые руны (16k рун) — в bred4 вешать на спаны.
- (2) — то же ядро + D3D11+DXGI flip+`ID2D1DeviceContext4`+`IDWriteFactory4` для цветных
  bitmap-emoji (`DrawColorBitmapGlyphRun`), COLR-слои, WARP-фолбэк, обработка потери
  устройства. Никогда не компилировался (см. ниже) — оживлён сегодня.

### Оживление d2d_two_lines2 (VS 18 2026, SDK 10.0.26100.0)

Сборка: cmake из `C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin`,
out-of-source в `d2d_two_lines2/build`. Правки (все минимальные, идея эксперимента не тронута):

1. `CMakeLists.txt`: `target_link_libraries` + `d3d11 dxgi dxguid` (было скопировано из
   варианта 1 без D3D — потому линковка и не дошла).
2. `CMakeLists.txt`: `target_compile_definitions` + `_WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A000006`
   — иначе SDK-хедеры прячут DWrite3/D2D1.3 типы за `#if NTDDI_VERSION >= ...` (дефолт TH1).
3. `d2d_wrap.cpp`: SDK-guard `_NTDDI_WIN10_RS2` → принимает и `NTDDI_WIN10_RS2`
   (подчёркнутые макросы удалены из новых SDK; это константа, достаточно defined-проверки).
4. `d2d_wrap.cpp`: guard dwrite_3.h → + `DWRITE_3_H_INCLUDED` (новое имя гарда в SDK 26100).
5. `d2d_wrap.cpp`: static_assert `D2D1_COLOR_BITMAP_GLYPH_SNAP_HINT` → `..._SNAP_OPTION`.
6. `d2d_wrap.cpp`: `DWRITE_GLYPH_IMAGE_FORMATS_BITMAP` (удалён из SDK) →
   `PNG|JPEG|TIFF|PREMULTIPLIED_B8G8R8A8`.
7. `d2d_wrap.cpp`: `TranslateColorGlyphRun` 9-арг (x,y отдельно) → новая 8-арг сигнатура
   с `D2D1_POINT_2F` origin; out-параметр напрямую `Enumerator1**` без reinterpret_cast.
8. `d2d_wrap.cpp`: `GetCurrentRun1` (метода больше нет) → `GetCurrentRun` (перегрузка
   Enumerator1 по типу аргумента).
9. `d2d_wrap.cpp`: COLR-ветка: несуществующий `DrawColorGlyphRun(origin,run,mode,brush,opts)`
   → стандартный паттерн: обычный `DrawGlyphRun` на слой с цветом слоя/paletteIndex.

Результат: `build/Release/d2d_two_lines.exe` собран, запущен, визуально оценён автором
(«отрисовка отличается незначительно» от варианта 1 — ожидаемо: цветные bitmap-emoji).
Вывод: эксперимент 2 в своё время бросили именно на этих ошибках API (main.obj был,
d2d_wrap.obj отсутствовал) — теперь это референс D3D-стека.

### Вопрос выбора стека (открыт, критерии автора)

- CPU: оба стека GPU; текстовый конвейер одинаков. Разница — путь Present: HwndRT = blt-модель
  (лишняя копия кадра в поверхность DWM), D3D11+flip = буфер напрямую композитору. Для
  событийно-перерисовывающегося редактора выигрыш скромный (заметен при непрерывном скролле).
- Подсветка: от стека НЕ зависит (кисти/DrawGlyphRun одинаковы). Решает батчинг спанов,
  не RenderTarget. Единственный цветовой бонус D3D-стека — bitmap/COLR-глифы (emoji).
- Требования: HwndRT — Win7+; DeviceContext — Win8+; полный цветной путь
  (DeviceContext4/Factory4/DrawColorBitmapGlyphRun) — Win10 1703+; SVG-глифы — 20H1
  (у нас фолбэк монохромом). При таргете «Windows 10» — беспроблемно.

## 2026-10-10 (2) — Решение по стеку и план-документы

**Решение автора:** база v1 — HwndRenderTarget, минимальная платформа снижена до
**Windows 7+**; D3D11/DXGI/DeviceContext4 — позже (этап M8), за vtable-швом рендерера,
включается по возможностям системы (цветные emoji).

Следствие для Win7: в `IDWriteTextLayout` нет автоматического fallback шрифтов (появился в
Win8.1) — свой выбор шрифта по диапазонам codepoint на уровне сегментации слайса (нам и так
нужна сегментация). Цветные bitmap-emoji в v1 недоступны принципиально (нужен
ID2D1DeviceContext4) — монохром через fallback-шрифт. PerMonitorV2-манифест на Win7
деградирует в системный DPI.

**Созданы план-документы (код не пишем, как договорились):**
- `docs/REQUIREMENTS.md` — структурированные требования из потока идей (v1/позже/нет).
- `docs/ARCHITECTURE.md` — слои, flo_pool, модель документа, сетка (coerced widths),
  рендер (HwndRT, identity 96 DPI), undo, скролл, split/DPI, тесты; открытые вопросы
  D1–D4 (бережное сохранение кривых байтов; UTF-32 vs UTF-16; simdutf; draggable split).
- `docs/PLAN.md` — дорожная карта M0–M8 с критериями приёмки + риски + стратегия тестов.
- `docs/research/prototype_salvage.md` — что спасать из прототипа / что не повторять.
- `docs/research/d2d_comparison.md` — сравнение трёх d2d-экспериментов.
- `docs/legacy/DESIGN_prototype.md` — копия журнала решений прототипа (1903 строки).
- `docs/legacy/bred4memo_utf8.md` — памятка автора, конвертирована из CP1251
  (первая попытка CP866 дала мошибкод; верная кодировка — CP1251).

Следующий шаг: M0 (каркас сборки и пустое окно) по `docs/PLAN.md`.

## 2026-10-10 (4) — Разведка bred3 («Literal»), перенос идей в план

Обзор E:\cpp\bred3 выполнен суб-агентом (~40 файлов в корне + `Old\` — исходники 2008 года,
`Colorer\Colorer-take5.beta2`). Приложение: Win32 без MFC/ATL, свой оконный фреймворк на
thunk'ах (`misc2.h`); SDI — одно окно + custom edit-контрол «LiteralW», split-вью того же
документа, тулбар (в rebar, large/small, настраиваемый набор кнопок) и статусбар из 4 частей;
меню строится рантаймом через `LoadMenuIndirect` из локализованного шаблона; фрейм↔эдитор —
WM_USER-протокол (EM_STREAMIN/OUT с callback, CM_SET_CHARSET, CM_SETCOLORERHRD).

Ключевые находки:
- **MRU** — класс `KMRUList` (`mrulist.cpp/h`) поверх реестра: `HKCU\Software\Gladiators\Bred3\Recent`;
  порядок — строка букв `'a'..'z'` в значении `szMRUList`, каждая буква — значение с именем файла
  (MAX_PATH), `<буква>EX` — бинарный payload `{row,col}` для восстановления каретки. Максимум 26
  записей. Тем же классом обслуживаются истории поиска/замены (`\Search`, `\Replace`).
- **Поиск** — Бойер–Мур (`bmsearch.cpp`): вверх/вниз, регистр, целое слово, в выделении,
  replace-all с подтверждением каждого вхождения и прерыванием по прогрессу.
- **Кодировки**: ACP, OEM, KOI8-R, UTF-16 LE/BE, UTF-8 + автодетект, BOM; свой диалог открытия
  с preview-панелью, комбобоксом кодировки и BOM-кнопкой.
- **Уроки/идеи**: сохранение через `TRUNCATE_EXISTING`, а не `CREATE_ALWAYS` (сохраняет NTFS-ADS
  и хардлинки — из приложенной NTFS-статьи в «Бредовых предложениях.txt»); WM_MENUCHAR-фикс —
  мнемоники меню, работающие на всех установленных раскладках; бэкапы `Backup`/`BackupLimit`;
  пер-расширение предпочитаемые кодировки (`bat=dos`, `htm=win,koi,dos`); smart HOME; номера строк.
- **tools24.bmp**: 528×24, 8bpp → 22 иконки 24px в ряд (в bred3 — `IDB_BITMAP24`, ID 501).

Перенесено в bred4:
- `res/tools24.bmp`, `res/ico1.ico` (значок приложения, 3638 байт) — копии побайтово
  (`cmp` — identical). Для SVN: `svn add res` — за пользователем.
- `docs/REQUIREMENTS.md`: **О10** MRU с восстановлением каретки (v1); **Т11** поиск/замена +
  истории + переход на строку (v1 — в bred3 было, в требованиях отсутствовало); **Ф5** кодировки
  по расширениям (позже).
- `docs/ARCHITECTURE.md`: §2 — `res/tools24.bmp`; открытый вопрос **D5** — хранилище настроек
  и MRU (реестр / INI / JSON; референс — схема bred3). Решить в M7.
- `docs/PLAN.md`: M5 — сохранение через `TRUNCATE_EXISTING`; M7 — поиск/замена, истории,
  переход на строку, MRU, иконки tools24.bmp + расширенная приёмка; Backlog — бэкапы, номера
  строк, smart HOME, ссылки, выбор кодировки в диалоге открытия, локализация (lng),
  WM_MENUCHAR-фикс, настраиваемый тулбар.

## 2026-10-10 (3) — Правила рабочей области

Создан `AGENTS.md` (корень bred4): проект — текстовый редактор; комментарии в коде только
на английском, по умолчанию их нет (должны доказать право на существование, лучшая
спецификация — код); SVN — репозиторий модифицирует только пользователь (при потере данных
просить revert); CMake брать из VS 18 Community
(`C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe`), в PATH его нет.

## 2026-10-10 (5) — Подключение Serena (индексатор C, MCP)

Подключён MCP-сервер Serena (v1.7.0, `C:\Users\admin\.local\bin\serena.exe` via uv tool) как
символьный индекс будущего C-кода; в VS ничего не доустанавливали — в VS LLVM есть только
clang-format/clang-tidy, и не нужно: Serena сама скачала clangd 19.1.2
(`~/.serena/language_servers/static/ClangdLanguageServer`), LSP поднят с `--background-index`.

- `.zcode/config.json` (workspace scope, автоподключение при старте сессии) — шаблон из
  sampleproj1: `start-mcp-server --context claude-code --project E:\cpp\work\bred4
  --open-web-dashboard false` (дашборд не открывает окно, вручную
  http://localhost:24282/dashboard/, порт может быть выше). Контекст `ide-assistant` deprecated →
  `claude-code` (переименован в Serena).
- `.serena/project.yml`: `language_servers: [cpp]` (официальная рекомендация для C — cpp),
  `encoding: utf-8`, `ignored_paths: [build, out]`; Serena дополнила файл дефолтами сама.
  Экспонируется ~22 инструмента (find_symbol, get_symbols_overview, find_referencing_symbols,
  rename_symbol, …).
- Инструменты появятся в НОВОЙ сессии ZCode (MCP-серверы подключаются при старте сессии).
- SVN: включать ли `.zcode/` и `.serena/` в репозиторий — решает пользователь (`svn add` — за
  пользователем).
- На будущее (M0): без compile_commands.json clangd ограничен однофайловым анализом; когда
  появится CMake-сборка — генерировать compile_commands.json (Ninja-генератор — VS-генератор его
  не экспортирует), Serena сама переписывает относительные пути в абсолютные.

## 2026-10-10 (6) — M0: каркас сборки и пустое окно

Файлы: `CMakeLists.txt`, `build.bat`, `res/app.manifest`, `src/platform/win32/win_main.c`
(класс `Bred4MainWnd`, тулбар/статусбар-заглушки, InitCommonControlsEx, wWinMain),
`src/wrap/win_d2d_wrap.{h,cpp}` (единственный C++ TU: extern "C"-функция над d2d1/dwrite —
шов компилируется, C-линковка), `tests/test_core.c` + `tests/utest.h` (sheredom, 1 smoke-тест).
Defines: `_WIN32_WINNT=0x0601 WINVER=0x0601 NTDDI_VERSION=0x06010000 UNICODE _UNICODE`
(Win7-база), флаги `/W4 /utf-8` обоим языкам.

**Как собирать (критерий приёмки M0):**
- Консоль: `build.bat` [Release|Debug] (по умолчанию Release) — vcvars64 + cmake Ninja в
  `build\`, после сборки сам запускает тест-раннер (smoke-дисциплина). CMake и ninja — из VS
  (`...\Common7\IDE\CommonExtensions\Microsoft\CMake\`), в PATH их нет, bat добавляет сам.
- VS: `cmake -S . -B build/vs -G "Visual Studio 18 2026"` (cmake тот же) → открыть
  `build\vs\bred4.sln`, либо `cmake --build build\vs --config Release`.
  Оба генератора зелёные с /W4 (MSVC 19.51, SDK 10.0.26100.0).

Манифест: `res/app.manifest` подключён как source таргета — встраивается автоматически
(Ninja — через `cmake -E vs_link_exe --manifests` + mt.exe, проверено: PerMonitorV2 в exe;
VS — MSBuild нативно). Содержимое: PerMonitorV2 (Win7 → system DPI), common-controls v6,
supportedOS 7/8/8.1/10, asInvoker.

clangd/serena: Ninja-конфигурация пишет `build/compile_commands.json` — clangd находит сам
(каталог build/ в ignored_paths проекта серены); до CMake-таргетов с .c-файлами clangd
фактически простаивает, с M1 станет полезен.

Проверено на Win10 (22631): обе сборки зелёные, utest 1/1 PASSED, bred4.exe запущен на 3 с
(цикл сообщений жив, ~10.6 МБ) и снят taskkill'ом. Визуальная проверка окна + Win7-VM — за
автором. Не перенесено: `res/ico1.ico` из bred3 (иконка — заглушка IDI_APPLICATION);
`assets/` — с M2.

## 2026-10-10 (7) — Бенчмарк стоимости Enter (temp/bench_enter) + разведка чужих редакторов

Мотивация: перед утверждением плана M1 (хранение строк + render-данные) измерить цену
«Enter в начале файла» для непрерывного `BrdLine[]` против массива хендлов, на РЕАЛЬНОМ
`flo_pool.c` прототипа. Бенч: `temp/bench_enter/` (bench_enter.c + build.bat, MSVC /O2 x64,
QPC, медиана 15 прогонов; строки-заглушки 32/40/8 байт; 1M/2.5M/5M строк; страницы пула
прогреты memset'ом — стедди-стейт). В SVN temp/ не добавлять.

### Результаты (Win10 22631, мс, медиана)

| Операция (вставка строки в row 0, если не сказано иное) | 1.0M | 2.5M | 5.0M |
|---|---|---|---|
| shift BrdLine[] 32B | 4.4 | 11.0 | 21.3 |
| shift BrdLine[] 40B (прототип) | 4.9 | 14.5 | 28.6 |
| shift void*[] 8B (хендлы) | 0.30 | 1.6 | 4.8 |
| shift 32B при вставке в N/2 | 0.68 | 5.8 | 10.3 |
| flo_realloc +1 row in-place (headroom) | ~0 | ~0 | ~0 |
| полный Enter@0 32B (realloc+shift) | 3.9 | 11.9 | 23.6 |
| Enter@0 хендлы (realloc+shift+tiny alloc) | 0.29 | 2.8 | 6.6 |
| tiny flo_alloc 32B (per-line gap) | ~0 | ~0 | ~0 |
| bulk rebuild (replace-all: новый блок+memcpy+free) | 10.8 | 28.7 | 59.2 |

Скорость сдвига стабильно ~7.5 ГБ/s. Вывод по вопросу «1 или 2»: хендлы дают 3–5× на
сдвиге, но решают проблему только вдвое-втрое по памяти и упираются в потолок слотов
(5M строк = 5M живых аллокаций; даже после поднятия cap до ~2М — не хватает, +время
открытия). Непрерывный массив остаётся выбором v1: Enter@0 на 1M строк ≈ 4 мс
(незаметно), 2.5M ≈ 12 мс (на грани), 5M ≈ 24 мс (заметный единичный подлаг).
Типовой ввод (конец/вторая половина файла) — от 0 до ~11 мс. Осознанный лимит v1,
чанкованный массив — бэклог. «Replace all» — только bulk-примитивом (один проход,
59 мс на 5M), обязательство в M7.

### Открытые свойства flo_pool (выяснены бенчмарком, задокументировать в ARCHITECTURE §3)

- Семантика `reserved` в flo_alloc/flo_realloc — **ПОЛНЫЙ размер блока** (запас =
  `reserved - size`; `reserved <= size` молча не даёт резерва).
- **Последний блок цепочки всегда растёт in-place бесплатно**: `block_size` нового блока
  = весь свободный хвост; обрезается до used+reserve только при следующей аллокации.
  Следствие: после любого перемещения блок становится последним и дальнейшие +1 realloc'ы
  бесплатны, пока кто-то не аллоцирует за ним. В редакторе per-line gap-аллокации ложатся
  ЗА массив строк → массив обычно не последний → **массиву строк нужен headroom-политика**:
  `flo_realloc(..., size + max(64, rows/8)*sizeof(BrdLine))` — перемещение амортизируется.
- `flo_free` — по указателю НА ДАННЫЕ (`*handle`), не по хендлу (моя ошибка №1 в бенче,
  segfault); доступ к данным — только перечитывая `*handle` после любого вызова пула.
- Потолок слотов: 1 static-страница (512 слотов) на бенче; cap 128 страниц = 65 536 живых
  аллокаций — решение о повышении до 16 384 страниц (~2М слотов, 64 МБ VA, commit
  постранично) принято в плане M1.
- `_Static_assert` в flo_pool.c требует `/std:c11`+ (MSVC 19.51 без флага не берёт).

### Память (верхняя оценка для массива 32B/строку)

256 МБ файл, все строки правлены: гэпы WTF-8 ≈ 260–300 МБ + массив строк (зависит от
средней длины строки: 50 байт/строка → 5.2М строк → 166 МБ; 4 байта/строка → 67М строк →
2.1 ГБ — патологический случай НЕ влезает; задокументировать как границу применимости v1,
типичные тексты ≥ 30 байт/строку безопасны). UTF-32-вариант не влезал бы уже на 256 МБ
(≥ 1 ГБ только гэпы) — D2 окончательно закрыт в пользу WTF-8.

### Разведка чужих решений (суб-агенты, английские отчёты в чате сессии)

- **neovim 0.13-dev**: строки — упакованные байты в leaf-блоках B-дерева (branch 128),
  невалидные байты хранятся как есть (рендер `<xx>`, 4 ячейки) — round-trip по построению;
  аннотации (extmarks/decor) — внешние позиционные структуры (marktree), в строке только
  байты; wrap-кэш per-window `w_lines[]` (высоты строк, инвалидация диапазоном правки);
  nowrap — перескан префикса строки каждый кадр (стоимость = O(leftcol+width), не O(строка)).
- **VS Code**: piece tree (RB-дерево кусков с префиксными суммами size_left/lf_left,
  per-piece lineFeedCnt); СТАРАЯ модель «структура на строку» стоила ~20× файла
  (600 МБ на 35 МБ/13.7М строк) — аргумент против массива хендлов; причина перехода —
  файлы 100M+ строк и снапшоты; getLineContent — самая горячая операция.
- **Sublime**: мутабельный «rope-like» лес из токенов (bschaaf, форум 2025); EOL
  НОРМАЛИЗУЕТСЯ в \n при загрузке (нарушение byte-exact round-trip — наш per-line EOL
  обоснован); jps публично структуру буфера не раскрывал.
- **WTF-8/PEP-383/Emacs**: индустриальные прецеденты lossless-представления невалидных
  байтов (Rust OS strings, Python filenames, Emacs raw bytes #x3FFF00+) — поддержка
  выбора WTF-8+surrogateescape как внутреннего представления (D2).

## 2026-10-10 (8) — M1 выполнен: ядро текста (WTF-8, гэпы, история, doc)

Решения (утверждены): D2 закрыт — внутреннее представление **UTF-8 + escape'ы
U+DC00–U+DCFF** (полный диапазон: escape = исходный байт; настоящих суррогатов внутри нет —
всё сломанное декодируется побайтово в escape'и; коллизий нет — суррогатные кодпоинты не
буквы). Массив строк — непрерывный `BrdLine[]` (32B, один блок пула, headroom-политика
роста `reserved = size + max(64, rows/8)·32B`). Кэши двухуровневые: шрифтонезависимые в
doc (`cells`, `BrdDeriv`: cmap M2 + спаны подсветки + lex_end), шрифтозависимые per-view.
flo_pool: FLO_MAX_STATIC_CAP 128 → 16384 (2M живых аллокаций).

Файлы core: `flo_pool.c/h` (перенос + cap + доки reserved=ПОЛНЫЙ размер), `brd_file.c/h`
(сканер кодировко-осознанный: UTF-8/8бит по байтам, UTF-16 по юнитам; BOM; binary-детект
без UTF-16; EOL в конце файла не даёт пустой строки), `brd_wtf8.c/h` (decode/encode/
walk/put_cp; ветки UTF8+UTF16LE/BE; 1251/866 — M5, fail cleanly), `brd_gap.c/h` (байтовый),
`brd_history.c/h` (байтовые payload, col = байтовое смещение; коалесцирование/группы/range
как в прототипе), `brd_doc.c/h` (активация raw→внутренний формат через кодек; split/merge;
`brd_doc_line_bytes` с flatten в doc-owned scratch когда гэп не в конце; `insert_cp`/
`insert_bytes`/`overwrite_cp`; content_version на каждую мутацию включая undo/redo; флаги
CELLS_STALE/DERIV_STALE + cells=UNKNOWN; колонки везде байтовые).

Отличия от прототипа (не копия):
- UTF-16 wchar_t → внутренние байты; убран wide-кэш на строку (слайсинг видимого окна его
  не требует; UTF-16 для DWrite будет собираться только для видимых слайсов в M2).
- `brd_doc_line_bytes` — единственный API чтения (прототип отдавал wchar* с rebuild wide).
- merge_lines_at копирует байты соседней строки НАРУЖУ перед вставкой (в прототипе
  указатель на raw/гэп жил через pool-вызов — латентный use-after-move; у нас контракт
  «src не в пуле» + flatten).
- Головной блок истории и doc: content_version в doc (был в view) — единая истина для
  split-панелей; max_cells (ячейки) вместо max_line_width (DIP).

Исправленные в процессе баги (все ловятся тестами):
- `brd_doc_line_bytes` возвращал сырой указатель на блок гэпа — при гэпе в середине это не
  логические байты (flatten в scratch; прямой указатель только когда гэп в конце).
- UTF-16-сканер пушал лишнюю пустую строку при EOL в конце файла (не согласован с 8-битным).
- cells чистой строки был 0 вместо BRD_CELLS_UNKNOWN.
- Мой бенч (temp/) misuse: flo_free по хендлу вместо *handle (segfault); reserved трактован
  как «доп. байты» (семантика — ПОЛНЫЙ размер; задокументировано в flo_pool.h).
- Комментарий «brd_doc_*/flo_pool» в brd_doc.h закрывал блочный комментарий (ловил
  core_pure-чек); «without windows.h» в доке — тоже (чек честный, срабатывает на себя).

Тесты (utest, FLO_DEBUG_MODE=2): test_flo_pool (11: порт 9 + reserved-semantics +
стресс 2M live allocs: alloc→squeeze→проверка handle→mass free→recycle), test_brd_file
(11: смешанные EOL, BOM UTF-8/16LE/16BE, UTF-16-скан юнитов, odd-tail, stray-байты,
binary), test_brd_wtf8 (22: round-trip побайтово на кривых байтах/WTF-8/непарных
суррогатах/нечётных хвостах, случайный корпус 200×(UTF-8, UTF-16 LE/BE), walk'и, put_cp,
CP-заглушки), test_brd_gap (16, байтовый порт + UTF-8-пейсты), test_brd_history (21, порт +
мультибайт-коалесцирование), test_brd_doc (49: порт прототипа + escape-round-trip через
doc + content_version монотонен + cells-флаги + байтовые колонки). Итого ~130 тест-кейсов,
8/8 ctest зелёные, Ninja (build.bat) и VS-генератор, /W4 без предупреждений.
core_pure — ctest-скрипт: grep windows.h по src/core.

Приёмка M1: всё зелёное. Бенч bred4_bench: числа в норме прототипа; ubench ругается на
доверительный интервал на операциях ~30нс (шум таймера, не регрессия). compile_commands.json
(Ninja) пишется для clangd/serena. SVN: `svn add src/core tests/*.c tests/*.h tests/*.cmake
temp` (temp — по желанию) — за пользователем. Не перенесено осознанно: posix-тестовый
vmem оставлен (tests/posix_vmem.c — для будущего линукс-прогона), бенч-порты widen не
потребовались.

Следующий шаг: M2 — рендер-ядро «сетка» (EAW-таблица, кластеризация, слайсинг, coerced
widths; escape-кластер с hex-боксом — новый открытый вопрос D6).

