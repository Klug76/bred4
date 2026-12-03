# Аудит (второй проход, по коду и пробам): mac-слайс печати M8.5

Дата: 2026-12-03. Объект: `plan_print_mac_2026-12-03.md` (ред. 2 после
`audit_print_mac_2026-12-03.md`). Первый аудит писался без `GridMetrics`,
win-кода печати, остального core и `EditView`; здесь проверены все
зависимости плана по коду, заголовкам SDK и трём локальным пробам.

**Пробы.** (1) `swiftc -typecheck` API-слоя AppKit; (2) headless
`NSPrintOperation` → PDF, с `NSApplication.shared` и без него: A4,
portrait/landscape, page range, scaling, PDFKit-извлечение; (3) C-проба на
собранной `libbred4_core.a`: версия layout'а после relayout из клона и цвет
многострочного комментария на дальней странице.

## Вердикт

**GO с обязательными правками плана.** Главные риски — не painter, а
**посадка view в AppKit** (размер `rectForPage`, источник `NSPrintInfo`) и
**состояние клона** (версия контента, lex-state дальних страниц). Оба
дефекта воспроизведены пробами; в win-схеме они тоже есть.

## Критичные

### 1. `rectForPage` должен быть размером с imageable, а не с бумагу

Проба: paper A4 595×842, `imageablePageBounds = (18, 41, 559, 783)`,
margins 0, centering off:

| view rect | CTM в `draw` (page 1) | CTM (page 2) |
|---|---|---|
| 595×842 (бумага) | tx=18, ty=−18 | tx=18, ty=−860 |
| 559×783 (imageable) | tx=18, ty=41 | tx=18, ty=−742 |

AppKit кладёт страничный rect view в imageable **по верхнему левому углу и
клипует по нему**; identity-масштаба нет. То есть view (0,0) попадает не в
угол бумаги, а в точку (imageable.minX, imageable.maxY − rect.height).
План (§3.3–§3.4, строки 145–217) берёт полосу размером с бумагу и рисует
контент от `img.minX/img.minY`: при реальных 18/41 pt это даёт двойное
смещение и обрезку правого/нижнего края на аппаратные поля (в пробе —
18 pt по X и 59 pt по Y). Footer и rows уедут.

**Правка.** Геометрия и view — в координатах imageable:

- `PrintPageGeometry`: только `imgW = imageable.width`, `imgH =
  imageable.height` (origin 0,0 — левый нижний угол imageable); `paperSize`
  оставить только для лога/fallback;
- `PrintView.frame = imgW × imgH·N`; `rectForPage(n) =
  (0, (n−1)·imgH, imgW, imgH)`; painter: `originX = 0`,
  `rowBottom = imgH − (i+1)·lineH`, footer right edge = `imgW`;
- `columns = floor(imgW/cellW)`, `rows = floor((imgH − lineH − gap)/lineH)`;
- `imageablePageBounds` по документации SDK может выходить за бумагу
  (`NSPrintInfo.h`, комментарий к `imageablePageBounds`): пересекать с
  `(0,0,paperW,paperH)`, вырожденный результат — fallback на полный лист.

Проба с imageable-полосой даёт ровно `tx=18, ty=41` — контент начинается в
углу imageable, как и должно.

### 2. Печать живёт на `NSPrintInfo` **операции**, не на копии вызывающего

Заголовок `NSPrintPanel.h` (блок про `beginSheetUsingPrintInfo`/`runModalWithPrintInfo`):
панель **ретенсит** переданный `NSPrintInfo`, а фабрика
`NSPrintOperation(view:printInfo:)` **копирует**. Проба: `op.printInfo ===
info` — false; в `draw` `NSPrintOperation.current?.printInfo` показывает
значения, которые панель/операция реально применяют. `current` непустой в
`knowsPageRange`, `rectForPage` и `draw`.

План (§3.4–§3.5) строит первый layout из копии `NSPrintInfo.shared` и не
говорит, откуда view берёт геометрию после смены бумаги/ориентации в
превью. Если view читает свою копию, relayout/страницы не увидят изменений
панели; если `PrintController` не сохранит объект операции — потеряет их
после выхода.

**Правка.** Создавать `NSPrintOperation` первым, брать
`operation.printInfo` как **единственный** источник геометрии, передавать
этот объект в `PrintView` (и/или читать
`NSPrintOperation.current?.printInfo`), строить первый layout и все
relayout'ы из него; после `run` брать выбранные paper/orientation/printer
из того же объекта. Копию `NSPrintInfo.shared` использовать только как
вход для фабрики.

### 3. Версия снапшота: клон получает `content_version = 0`

`brd_print_layout_create` (строки 160) записывает в layout версию
**источника**. Для relayout'а источник — `brd_print_layout_doc(snapshot)`,
а клон создаётся через `brd_doc_from_snapshot` → `brd_doc_from_file`, где
`BrdDoc` аллоцируется `calloc` (`brd_doc.c:726`) и версия остаётся 0.
C-проба: `live_version=1`, `layout1_version=1`, `layout2_version=0`.

Win-код (`win_print.cpp:519–526`) сравнивает `brd_print_content_version`
layout'а с `ctx->snapshot_version` и при расхождении пишет ERROR и
уничтожает layout. Значит на документе, **отредактированном до печати**
(версия > 0), любой relayout из снапшота (смена бумаги/orientation в
flyout) будет отвергнут: `Paginate`/`MakeDocument` получат NULL. Приёмка
win этого не поймала, потому что печатала чистый документ (версия 0);
план mac §3.5 повторяет ту же схему и получит расхождение на каждом
relayout грязного документа.

**Правка (core, чинит и win).** В `brd_print_layout_create` после создания
клона и **до** `brd_lex_attach_ex`/wrap выставить
`clone->content_version = doc->content_version`. Тогда цепочка
клон-из-клона сохраняет версию снапшота, а `brd_print_content_version`
остаётся осмысленным. Тест core: док с версией > 0 → layout1 → layout из
клон → версии равны; тест win: правка до печати → смена бумаги.
Платформенная страховка: `PrintJob` всё равно хранит `snapshotVersion`,
снятую с живого doc при первом layout, и сравнивает с живым doc; версии
layout-записей не использовать для политики «документ изменился».

### 4. В сигнатуре `CoreTextGrid` нет row-base: wrap-строки печати уедут

Сейчас `RowPainter.drawRow` (`RowPainter.swift:357–397`) считает
`clusterX = textOrigin + (c.firstCell − cellBase − hScroll)·cellW`;
`cellBase` — начало визуального ряда (wrap break). Внутренняя `var
cellBase` GB11-ветки затеняет параметр (переименование в
`compCellOffset` — правильно). Но в сигнатуре `CoreTextGrid.drawClusters`
(план, строки 95–106) параметра **row-base нет**: только `originX`,
`compCellOffset`, `hScroll`, `clipEndCell`.

`win_edit_glyphs_build` получает `cell_col` и возвращает **абсолютные**
`first_cell` (`win_edit_glyphs.h:11–19`); PrintPainter собирает кластеры с
`cell_col = row.start_cell`. Без вычитания `row.start_cell` каждая
продолженная wrap-строка печати начнётся с абсолютной клетки (например,
80-й) за правым краем листа, а не с `originX`.

**Правка.** В сигнатуре — отдельный параметр `cellBase` (row rebase), а
`compCellOffset` оставить только для GB11; screen передаёт
`row.cellBase`, print — `row.start_cell`, `originX = 0`. Тест: позиции
кластеров печатного continuation-row совпадают с экранными (с точностью до
`originX`); `test_render_mac` без изменений. Там же: `byte_off` кластеров
относителен срезу — для поиска спанов добавлять `row.start_byte` (как win
`apply_span_styles`), иначе цвет сдвинется на начало ряда.

### 5. Цвет многострочных конструкций на дальней странице теряется

`brd_lex_b.c:64–68` при прыжке к строке дальше
`BRD_LEX_STATE_SCAN_MAX` (2048 строк, `brd_lex.h:30`) **сбрасывает**
состояние в 0, не сканируя промежуток. `brd_print_page_spans` никогда не
прогревает lex-state клона. C-проба: 3000 строк C, `/*` в строке 0,
страница 250 запрошена первой → 0 span'ов комментария; страница 1 → 10;
страница 250 повторно → снова 0.

Следствие: если превью откроет дальнюю страницу первой (прыжок, случайный
порядок draw), блочный комментарий/многострочная строка напечатаются
plain. Win имеет тот же дефект (его тесты берут страницу 1 и wrapped-row).
Тест плана «блочный комментарий через границу страницы» пройдёт, если
страницы рисуются по порядку, и не поймает прыжок.

**Решение выбрать в M2/M0:**

- прогрев клона до последней строки страницы (`brd_lex_scan_to` чанками) —
  цвет корректен, но первый прыжок на дальнюю страницу стоит O(префикса)
  на main thread; замерить;
- отдельный core-API «поднять lex-state до строки» (построчно, без VM) —
  дешевле, но новый код;
- принять ограничение (win-паритет) — тогда тест и §9 должны явно
  фиксировать plain-цвет на дальней странице при неупорядоченном draw.

В любом случае тест: страница с продолжением блочного комментария
запрашивается **первой**, а не после страницы 1.

## Серьёзные

### 6. e2e-PDF тест: headless возможен, но hermetic-гейт надо соблюсти

Проба `NSPrintOperation.run()` без `NSApplication.shared` (plain CLI-процесс,
`showsPrintPanel=false`, `showsProgressPanel=false`, `jobDisposition=.save`,
`NSPrintInfo.AttributeKey.jobSavingURL`) отработала: PDF создан, PDFKit
извлёк `Hello мир 你好 🚀` из прямых `CTFontDrawGlyphs` (Cyrillic/CJK/emoji),
а также `MARK` из AppKit-текста. `check_test_hermetic.cmake` запрещает в
`tests/*.swift` `NSApplication.shared`, `NSApp.`, `orderFront` и т.п.;
значит тест обязан **не** поднимать NSApplication (это реально), строить
`NSPrintInfo` с явными paper/margins/centering и вычислять ожидания из
фактического `imageablePageBounds`, а не из пользовательских дефолтов
(проба: с NSApplication margins по умолчанию 72/90, без него — 0; imageable
на этой машине 18/41).

Заодно поправить Swift-имена (иначе M3 не скомпилируется):

- `NSPrintJobSavingURL` → `NSPrintInfo.AttributeKey.jobSavingURL`;
- `NSPrintFirstPage`/`NSPrintLastPage` → `NSPrintInfo.AttributeKey.firstPage`/
  `.lastPage`;
- ключи summary → `NSPrintPanel.AccessorySummaryKey.itemName`/`.itemDescription`;
- `localizedSummaryItems() -> [[NSPrintPanel.AccessorySummaryKey: String]]`
  (старые `NSPrintPanelAccessorySummaryKey`/`NSPrintPanelAccessorySummaryItem*`
  удалены из Swift).

### 7. Page range: `NSPrintOperation.pageRange` — это не выбор пользователя

Проба с `dictionary[firstPage]=2, lastPage=2`: AppKit вызвал
`rectForPage(2)`/`draw` только для страницы 2; PDF получил **1** страницу;
`op.pageRange` при этом остался `{1, 2}` (полный диапазон документа), а
`currentPage` в draw = 2. То есть §3.4 плана («панель пишет
`NSPrintOperation.pageRange`») неверен: выбор лежит в
`printInfo.dictionary()[firstPage/lastPage]`; `pageRange` readonly и
показывает диапазон документа. Stripe-модель и вывод footer из `dirtyRect`
работают; тест должен проверять PDF-страницы/`N / M`, а не `pageRange`.
Клампы/пустое пересечение — на панели/`brd_print_resolve_range` (M0).

### 8. Спаны страницы не кэшируются

`brd_print_page_spans` на каждый вызов заново лексит строки страницы
(whole-line до 32K; дальние — tier B), аллоцирует массив и освобождается
вызывающим. Превью зовёт `draw` многократно (панель, смена бумаги, toggle);
для 100 страниц это заметная работа на main thread, тем более для
mega-line. Кэшировать в `PrintJob`/`PrintView` по `(layout id, page)`;
mono спаны не собирает; инвалидация — смена layout. Замерить в M0/M2
(вместе со стоимостью `drawUnit`).

### 9. `scalingFactor`: план опирается на непроверенное поведение

Проба: `info.scalingFactor = 2` до создания операции; в `draw` CTM остался
identity (a=d=1), т.е. для custom `rectForPage` масштаб не применился (по
крайней мере на этом SDK/сценарии). §3.3/§9.6 плана говорит «AppKit
применяет его к странице, пагинация не меняется». Проверить панелью [M0];
если контрол инертен — убрать `.showsScaling` из options, чтобы не
показывать пользователю неработающий Scale; если применяется — решить,
допустима ли обрезка контента (лучше тоже убрать для win-паритета).

### 10. Footer: сторона зазора не совпадает с win

Win (`win_d2d_print.cpp:357–364`) резервирует `line_h + 8 DIP`, текст стоит
в верхней `line_h` полосы: зазор 8 DIP **под** текстом (до края бумаги).
План (§3.2) ставит baseline `img.minY + descent`: текст вплотную к нижнему
краю, зазор — **над** текстом. При заявленном «физическом паритете» это
расхождение. Для win-паритета: `baseline = minY + footerGap + descent`
(в imageable-локальных координатах — `footerGap + descent`); rows-формула
уже резервирует `lineH + footerGap`.

### 11. `imageablePageBounds` может быть больше бумаги

Документация SDK прямо разрешает imageable выходить за края (borderless).
Перед пагинацией пересекать с `(0,0,paperSize)`; после пересечения
`width/height < 1 pt` — fallback на полный лист + WARN (у плана есть
fallback, но без пересечения). Иначе колонки/строки посчитаются по
непечатаемой области и контент уйдёт за лист.

### 12. Первый layout, смена бумаги и высота frame

План строит первый layout до панели (нужно для «Nothing to print»), но:

- первый layout надо строить из `operation.printInfo` (см. п. 2), а не из
  отдельной копии shared;
- `knowsPageRange`/`rectForPage`/`draw` — единственное место, где видно
  актуальную геометрию; при смене бумаги/ориентации в превью пересоздавать
  layout из снапшота (LRU(3)) и **обновлять высоту frame** до
  `imgH·N`; проверить в M0, что AppKit перезапрашивает
  `knowsPageRange`/`rectForPage` после смены бумаги и не кэширует старый
  диапазон/рамку;
- страница 1 внизу (не-flipped view) в пробе напечаталась корректно;
  порядок в превью — M0, при сомнении перевернуть нумерацию полос
  (страница 1 сверху), painter от этого не зависит.

### 13. Противоречия и устаревшие места плана

- **`NSPrintInfo.shared`:** §3.3 говорит «не мутировать, брать copy()», а
  затем «после успешной печати paper/orientation/printer записываются
  обратно как новые дефолты». Это мутация shared; решить: либо не
  персистить (win job settings не персистит), либо писать в свои настройки
  осознанно.
- **A4-default:** win ставит A4 до показа UI; mac-план говорит «системные
  бумага/ориентация» и одновременно «A4-default» в LRU. Решить: A4 на
  операции до панели (win-паритет) или системный дефолт (mac-конвенция).
- **`File → Print` enabled:** §3.7 пишет «пустой/binary — выключен», но
  условие `brd_doc_has_text` binary не исключает (win тоже не исключает).
  Поправить текст; binary печатается как текст (escape'ы) — это ок.
- **Таблица файлов §4:** строки про `win_print_spans`/bridging уже сделаны
  в M1 (03.12); обновить статус, чтобы не выглядело как работа для mac.
- **`page_count == 0`:** путь «alert без операции» оставить; `has_text`
  для документа из одних EOL даёт true (`line_count > 1`), трим уже
  вычитает пустые хвостовые страницы — проверить оба случая тестом.

### 14. Жизненный цикл при замене сессии

В win есть хук `win_session_set_replace_hook` → `win_print_session_abort`
до `brd_doc_close`. В mac-плане такого хука нет: sheet window-modal обычно
блокирует File/Open и Reload, но ⌘Q, закрытие окна, внешний watcher и
`applicationShouldTerminate` могут дойти до `install`/`closeSession`.
Layout-клон живёт независимо, поэтому UAF нет, если `PrintView` рисует
только layout и не читает `MacSession.doc`; `PrintController` должен
захватить `displayName` строкой. Всё равно добавить явную точку
`printController.abort()` в `install`/`closeSession` (или доказать в M0,
что sheet делает эти пути недостижимыми) и проверить в M4.

## Средние и мелкие

- **`GridMetrics` lineH**: ascent/descent округляются вверх каждый, при
  s=4 ошибка до 0.5 pt (план говорит ~0.25). Не критично; зафиксировать.
- **`drawUnit`**: на кластер создаёт CFString/CTAttributedString/CTLine и
  копирует u16; ~4–5 тыс. кластеров на страницу. M0 меряет draw
  last/random/repeat; кэш CTLine — только если профиль покажет.
- **CMake**: `test_print_mac` добавить в `bred4_add_test_mac` (labels
  `fast;core`, TIMEOUT 120), новые Swift-файлы — в `bred4_mac` **и**
  `BRED4_MAC_TEST_SOURCES` (сейчас списки явные,
  `CMakeLists.txt:317–357/380–425`); e2e-PDF держать маленьким, 100 страниц
  — ручная проба.
- **`mac_vmem`**: app сейчас компилирует `tests/posix_vmem.c` (строка 352),
  bridging объявляет `posix_vmem_ops`; при вводе production
  `mac_vmem.{h,c}` убрать posix из app-цели, обновить bridging; тесты
  могут остаться на posix.
- **`test_hermetic`**: не использовать `NSApplication.shared`/`NSApp.`/
  `UserDefaults`; e2e без NSApp (проба) — соответствует. `NSPrintInfo`
  строить явно, не из shared.
- **`fs_policy_mac`**: Print-файлы не должны трогать `FileManager`/Data;
  PDF-запись — только в тесте.
- **`NSPrintOperation.current`**: проба — non-nil во всех трёх колбэках;
  можно читать `current?.printInfo`, но надёжнее передать объект операции
  в view явно (см. п. 2).
- **`win_edit_glyphs` в `win32/render/`**: долг на перенос в общий слой
  после mac-среза (план §4); согласен.
- **B&W == чистый чёрный**: это осознанное отличие от win (win берёт
  light-тему: ink 0.12, footer dim), принято автором в §10; в тесте
  проверять `CGColor(gray:0)`, не палитру win.
- **Шрифт печати = fontPt (зум)**: принято в §9.4; отдельная настройка —
  позже.

## Проверено кодом и пробами (в порядке)

- **M1 сделан:** `src/core/brd_print_spans.{h,c}` в core, win-исходников
  `win_print_spans` нет, call sites на `brd_print_page_spans`
  (`win_print.cpp:779/911/1740`, `win_d2d_print.h:64`), core-тест
  `PageSpansFromLex`, трим хвостовых страниц — `TrailingEmpty*` в
  `test_brd_print`; `brd_print.h` включает `brd_print_spans.h` через
  bridging.
- **Core API плана существует:** `brd_print_layout_create(... vmem)`,
  `brd_print_layout_doc`, `brd_print_layout_line_bytes`,
  `brd_print_layout_geom`, `brd_print_content_version`,
  `brd_print_resolve_range`, `brd_print_row_at`, `BrdPrintHooks`;
  `brd_wrap`-ряд даёт `start_cell/end_cell/start_byte/end_byte`
  (end exclusive).
- **Mac-инфраструктура:** `bred4_glyphs` линкуется в app/tests
  (`CMakeLists.txt:357/421`), `win_edit_glyphs_build` доступен через
  bridging (`bred4core.h:28`), `GridMetrics.make(size:scale:)` меряет
  `pxSize = size·scale` и округляет asc/desc вверх; `RowPainter` рисует
  y-up после flip в `EditView.draw` (`EditView.swift:207–221`);
  `tests/posix_vmem.c` — mmap-based VMemOps; `test_render_mac` — offscreen
  `CGContext`, без NSApplication; `BRED4_MAC_TEST_SOURCES` содержит
  MacSession/SettingsStore/render-файлы.
- **AppKit/SDK:** `NSPrintPanelShowsPreview = 1<<17` и комментарий «the
  presenting NSPrintOperation will send the printing view more messages …
  draw the preview on screen» (NSPrintPanel.h); `paperSize` учитывает
  orientation, `imageablePageBounds` — imageable область в точках от
  нижнего левого угла ориентированной страницы (NSPrintInfo.h);
  `pageRange` readonly, `currentPage` 1-based (NSPrintOperation.h).
- **Проба NSPrintOperation:** без NSApplication создаёт PDF; с
  NSApplication и без — CTM/порядок вызовов одинаковы для
  imageable-полосы; `printInfo` операции ≠ переданному; page range 2–2
  даёт один PDF-лист и draw только страницы 2; PDFKit извлекает
  смешанный текст из прямых CoreText-глифов.
- **C-проба core:** версии layout'ов 1 → 0 после relayout из клона;
  дальняя страница первой — 0 comment-спанов, страница 1 — 10, дальняя
  повторно — 0 (потолок 2048 строк `lexb_ensure_state`).

## Дополнения к M0

1. **Геометрия:** rectForPage ровно imageable; CTM origin/large margins;
   смена бумаги/orientation/margins/centering в панели; поворот; imageable
   больше бумаги; вырожденный imageable.
2. **printInfo:** identity операции, `NSPrintOperation.current` в трёх
   колбэках, куда панель пишет margins/centering/scaling/paper.
3. **Preview:** порядок/число вызовов knowsPageRange/rectForPage/draw при
   открытой панели; что происходит при смене бумаги; стоимость relayout
   A4↔Letter на 100-страничном документе; высота frame при N изменении.
4. **Page range:** firstPage/lastPage в printInfo; какие страницы в draw;
   PDF-листы; `pageRange`/`currentPage`; пустое пересечение.
5. **Дальние/случайные страницы:** draw последней/случайной первой;
   блок-комментарий через границу страницы; lex-state после прыжка;
   стоимость прогрева.
6. **PDF:** `.save` + `jobSavingURL` + PDFKit; ToUnicode на CJK/
   комбинирующих/ZWJ/эмодзи **на per-cluster painter**, не только на
   одной CTLine; диапазоны.
7. **Scaling:** панельный Scale; CTM/обрезка; решить, убирать ли
   `.showsScaling`.
8. **Жизненный цикл:** ⌘Q/Close/Reload/внешний watcher/замена сессии при
   открытой панели и во время job; `printOperationDidRun` — единственный
   teardown.
9. **Память/перф:** LRU(3) на большом doc; спаны на draw; `drawUnit`;
   `leaks --atExit` по желанию.
10. **Пустота:** doc из EOL, `page_count == 0`, трим хвоста, Cancel.

## Дополнения к тестам

- core: версия layout'а переживает relayout из клона; page spans дальней
  страницы первыми (block comment) — либо фиксируем plain как ограничение;
  `byte_off` спанов row-relative vs line-relative.
- mac: геометрия imageable-локальная (columns/rows/min-clamp/NaN/inf);
  print continuation-row ≡ screen (позиции кластеров); footer right-aligned
  и on/off; page range 2–2 → один PDF-лист, footer `2 / M`; PDFKit-текст;
  e2e без NSApplication; `[print]` roundtrip; accessory summary;
  `knowsPageRange` не отдаёт length 0; LRU-переиспользование; спаны
  кэшируются/не пересчитываются на повторный draw.

## Порядок правок

1. План §3.2–§3.4: imageable-локальная геометрия, `NSPrintInfo` операции,
   `CoreTextGrid` + `cellBase`, footer gap, scaling, page range.
2. План §3.5/§9: версия снапшота (core-фикс), дальний lex-state (решение),
   `NSPrintInfo.shared`/A4/persist, binary, устаревшая таблица файлов.
3. M0 с расширенным списком (пп. 1–8 выше); GO/NO-GO по геометрии,
   printInfo и range.
4. M2: core-фикс версии + тест; `CoreTextGrid`/`PrintGeometry` с
   imageable-локальными единицами; strict perf.
5. M3: operation-printInfo, RAII `PrintJob`, e2e PDF без NSApp, accessory
   с современными Swift-именами; M4 — диапазоны/края/жизненный цикл.

## Состояние win-слайса (контекст аудита)

Win GUI-печать M8.5 закрыта в объёме срезов 1–3 и пост-аудитов 1–15b:
core `brd_print` (клон в приватном пуле, wrap, пагинация, трим пустых
хвостов), D2D painter (`win_d2d_print`, command list на страницу, footer,
mono/color, спаны из core), WinRT frontend (`win_print`, flyout-preview,
PrintTask, тумблеры B&W/page numbers, A4, ranges, snapshot-политика,
threading/teardown), headless CLI `--print/--printer/--out/--pages/...`.
Гейты 03.12: Debug 59/59, Release 59/59 + perf, Asan 59/59. Осталось:
GUI-приёмка автора, чек-лист диапазонов и физический принтер (margins/
origin). Найденные здесь core-дефекты (версия клона, lex-state дальней
страницы) относятся и к win: перед mac M3 их стоит закрыть в core и
проверить `test_print_win32`/ручной пробой «правка до печати → смена
бумаги» и «прыжок на дальнюю страницу с блочным комментарием».

CLI-печать и tty/CUPS — backlog по решению автора; mac-план их правильно
не включает, в аудите не рассматривались.
