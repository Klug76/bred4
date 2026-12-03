# План M0-пробы: пустое окно + печать `foo4.txt` и `print_wrap_pages.txt`

Дата: 2026-12-03. Объект: M0 mac-плана печати
(`plan_print_mac_2026-12-03.md` §5) после аудита
`audit_plan_print_mac_2026-12-03_2.md`; аудит этого плана —
`audit_plan_print_probe_mac_2026-12-03.md`. Цель — закрыть контракт AppKit
(preview, перезапрос пагинации, `NSPrintInfo`, диапазоны, accessory,
жизненный цикл) и проверить геометрию на реальных ассетах до M2/M3.

## 1. Где лежит проба

**`~/bred4-probes/print-mac/`** — вне репозитория и его `temp/`, не
теряется при `git clean`/чистке дерева, не попадает в коммиты.

```
~/bred4-probes/print-mac/
  app/           Swift-исходники, Info.plist, build.sh
  out/           runs/<YYYYMMDD-HHMMSS>/{events.jsonl,*.pdf,notes.md}
  README.md      как собрать/запустить, что означает лог
```

Ассеты не копируются: пути передаются снаружи, по умолчанию
`<repo>/assets/render/foo4.txt` и
`<repo>/assets/acceptance/print_wrap_pages.txt`. Проба читает их
read-only; репозиторий не трогает. `temp/print_probe_mac` из старого
плана не используется.

## 2. Ассеты и что на них проверяется

| Ассет | Размер/формат | Зачем |
|---|---|---|
| `assets/render/foo4.txt` | 1688 B, UTF-8, 21 строка | Кириллица, CJK, emoji/ZWJ/RI-флаги, box drawing, fullwidth, спецсимволы; PDFKit-извлечение, fallback CoreText, цвет/mono |
| `assets/acceptance/print_wrap_pages.txt` | 15 766 B, ASCII, 3 длинные строки (~5200 симв.) + маркеры `--- page boundary check marker A/B ---` | Word wrap на печатной ширине, разрыв страницы внутри строки, непрерывность байтов, footer `N / M`, диапазоны |

Ориентиры при A4/Menlo 13 pt (imageable 559×783 на этой машине):
`columns ≈ 71`, `rows ≈ 49`; `foo4` — 1 страница; `print_wrap_pages` —
~5 страниц, маркеры A/B должны попасть на разные страницы. Точные
значения проба печатает сама; ассерты — по ним, не по константам.

## 3. Приложение пробы

**Пустое окно.** `ProbeWindow` — обычный `NSWindow` (не `bred4.app`) с
пустым фоном, строкой статуса и кнопками `Print…`, `Mark`, `Replace
Source`. Редактора нет. Sheet печати вешается на это окно; печатный view
в окне не показывается.

**Печатный view.** `ProbePrintView: NSView` (не flipped, page 1 — нижняя
полоса):

- `knowsPageRange` — строит/перестраивает layout, возвращает `1...N`;
- `rectForPage(n)` — страница `n`;
- `draw(_:)` — белый лист, рамка/уголки, опционально строки текста,
  footer `N / M`;
- геометрия берётся из `NSPrintOperation.current?.printInfo` (и/или
  объекта `operation.printInfo`, переданного контроллером), а **не** из
  копии `NSPrintInfo.shared`;
- первый layout — после создания операции, из `operation.printInfo`;
  relayout'ы — из `brd_print_layout_doc(snapshot)`, LRU(3) по
  квантованному ключу;
- `knowsPageRange` обновляет `frame.size.height` под текущее N до возврата;
- оба режима используют один layout imageable-размера (различается только
  посадка view), это пишется в лог.

**Два режима геометрии (главное сравнение):**

| `--geom` | view/frame/rect | рисование | Ожидание |
|---|---|---|---|
| `imageable` | `imgW × imgH·N`, `rect=(0,(n−1)·imgH,imgW,imgH)` | origin `(0,0)` — угол imageable | корректно: контент в imageable, без сдвига/обрезки |
| `paper` | `paperW × paperH·N`, `rect` с бумагой; текст от `img.minX/minY` | как в текущем §3.3 плана | контроль: двойное смещение и обрезка на аппаратные поля |

Оба режима используют один и тот же layout imageable-размера; различается
только посадка view. CTM и позиции маркеров пишутся в лог, PDF
сравнивается.

**Painter (два уровня):**

- `--painter=text`: одна `CTLine` на печатный ряд (быстро; для контракта
  AppKit/пагинации);
- `--painter=grid`: `win_edit_glyphs_build` + по-кластерный
  `CTFontDrawGlyphs` (как будущий `PrintPainter`; для PDFKit/ToUnicode и
  позиций). Для M0 достаточно `text`, `grid` — на ассетах с CJK/emoji.

**Accessory.** Два чекбокса B&W/Page numbers через
`NSPrintPanelAccessorizing` + `addAccessoryController`, KVO
`keyPathsForValuesAffectingPreview`, `localizedSummaryItems` (современные
Swift-имена `NSPrintPanel.AccessorySummaryKey.itemName/itemDescription`).
Переключения логируются и не должны менять `page_count`.

**Управление и логи.** `ProbeLog` пишет JSONL в
`out/runs/<ts>/events.jsonl` и stderr; flush на каждое событие. Поля:
`event, ts, main_thread, page, dirty, ctm, paper, imageable, margins,
centered, pagination, scale, range, current_page, layout_key, layout_id,
layout_ms, draw_ms, page_count, columns, rows, style, note`. Кнопка `Mark`
пишет маркер с меткой для ручных сценариев. `Replace Source` имеет два
режима: `safe` — старый layout уходит в retired-список до callback
(ссылки живы), `unsafe` — реально освобождает при открытой панели
(отдельный прогон, лог сброшен заранее).

**Сборка.** `app/build.sh`:

1. `cmake --build <repo>/build --target bred4_core` (свежая `libbred4_core.a`
   с `brd_print`/`brd_print_spans`);
2. `cc -c <repo>/tests/posix_vmem.c` и
   `<repo>/src/platform/win32/render/win_edit_glyphs.c` (второй тянет
   `brd_grid/brd_invis/brd_sesc` из core);
3. `swiftc` со Swift-исходниками пробы, `-target arm64-apple-macosx14.0`,
   `-I <repo>/src/platform/mac/bridging -Xcc -I<repo>/src
   -Xcc -I<repo>/src/core`, `GridMetrics.swift`/палитра (включить
   `src/platform/mac/render/GridMetrics.swift` или скопировать минимум),
   линковка `libbred4_core.a` + объектники;
4. сборка минимального `Probe.app` (`Contents/MacOS`, `Info.plist` с
   `CFBundleIdentifier com.bred4.printprobe`), чтобы панель и активация
   вели себя штатно; headless-режимы можно запускать бинарём напрямую.

**Запуск:**

```
open -n ~/bred4-probes/print-mac/out/Probe.app --args \
  --asset <repo>/assets/render/foo4.txt --panel
```

Для headless — `~/bred4-probes/print-mac/out/Probe.app/Contents/MacOS/Probe
--asset … --pdf out.pdf --no-panel` (без `NSApplication.shared`).

## 4. Сценарии

### S1. Headless: геометрия paper vs imageable

`--no-panel --asset foo4 --geom=paper|imageable --pdf <out> --font=13
--paper=a4 --margins=zero --centered=0`.

- Лог: `paperSize`, `imageablePageBounds`, margins/centering/pagination,
  CTM каждого draw, `columns/rows/page_count`, время layout/draw.
- PDFKit: число страниц, текст, позиции маркеров `TL/BR`.
- **Ожидание:** `imageable` — CTM `tx=img.minX, ty=img.minY`, контент без
  обрезки; `paper` — сдвиг на `img.minX/img.minY` и обрезка правого/
  нижнего края. Это контрольная пара к §3.3 плана.

### S2. Headless: wrap и страницы

`--no-panel --asset print_wrap_pages --geom=imageable --pdf … --font=13
--paper=a4`.

- `page_count`, `columns/rows`; маркеры A/B на разных страницах; разрыв
  длинной строки не теряет байты (сверить `start_byte/end_byte` рядов на
  границе).
- Footer `N / M` на каждой странице; PDFKit-текст содержит маркеры и
  хвосты длинных строк.
- Повторить на `--font=10` и `--paper=letter`; зафиксировать, что меняется
  только геометрия, не логика.

### S3. Панель + preview (ручной)

`--panel --asset foo4 --auto-print`.

- Открыть панель, дождаться preview; в логе — `knowsPageRange`,
  `rectForPage`, `draw` **до** OK; число/порядок/страницы/поток.
- Полистать preview; отметить повторные `draw`; `current_page`/`dirty`.

**GO/NO-GO №1:** preview существует и вызывает пагинацию/отрисовку.

### S4. Смена бумаги/ориентации в панели

При открытой панели: A4→Letter, portrait→landscape, обратно.

- Считать в логе новые `knowsPageRange`/`rectForPage`/`draw`; изменился ли
  `page_count`, footer, frame height; сохранились ли margins=0/
  centering=false/pagination=.clip после смены paper; не пересоздался ли
  `printInfo`.
- Проверить, что relayout идёт из снапшота (текст не меняется), LRU
  переиспользует записи.

**GO/NO-GO №2:** смена paper/orientation перезапрашивает пагинацию и
корректно меняет N/рамку. Если нет — fallback: панель отдельно → снять
`printInfo` → layout → операция без панели (см. §7).

### S5. Масштаб панели

Scale 100→150→200 (и обратно) при открытой панели.

- CTM в `draw`, `scalingFactor`, обрезка/сдвиг, page_count.
- Решить: если масштаб инертен — убрать `.showsScaling`; если применяется —
  убрать/задокументировать (win-паритет: масштаба нет).

### S6. Диапазоны через UI

На `print_wrap_pages`: Pages 2–2, 2–3, 4–99, 99, 1–M, пусто/перевёрнуто.

- Что панель клампит сама; какие страницы попадают в `draw`; PDF-листы;
  footer остаётся абсолютным (`2 / M`, не `1 / 2`).
- `printInfo.dictionary()[firstPage/lastPage]` и `op.pageRange` (полный
  диапазон) — записать оба; `draw` только выбранных.

### S7. Тумблеры accessory

B&W on/off, Page numbers on/off при открытой панели.

- Preview перерисовывается без перепагинации (`page_count` не меняется,
  `knowsPageRange` не растёт); в mono нет syntax-цвета; footer исчезает/
  появляется, полоса зарезервирована.
- Summary items и KVO-обновление; состояние персистится (если проба это
  делает — лог).

### S8. Cancel / Save as PDF / повтор

- Cancel панели: операция не создаёт job, редактор (окно) жив, повторный
  Print работает.
- PDF из меню панели: PDFKit — страницы, текст `foo4` (CJK/emoji — что
  извлеклось), footer, позиции; сравнить режимы `imageable`/`paper`.
- Повторный Print после успешной печати/отмены.

### S9. Жизненный цикл

Отдельными запусками: закрыть окно при открытой панели; ⌘Q;
`Replace Source` при панели (`safe` и отдельно `unsafe`); `kill -9`;
закрыть после успешной печати.

- Когда приходит `printOperationDidRun`; ровно один teardown; нет UAF/краша
  при draw после замены; окно/приложение завершаются штатно.
- Для `Replace Source` проверить, что layout/view не освобождаются, пока
  панель держит операцию (в проде — RAII до callback).

### S10. Производительность и LRU

`--bench --asset print_wrap_pages --repeat=20` (≈100 страниц):
первый layout, relayout A4↔Letter, `draw` первой/последней/случайной/
повторной страницы, `layout_ms`/`draw_ms`, RSS/LRU, `leaks --atExit`.
Отдельно: страница 100 первой (не по порядку) — цвет/спаны и стоимость
прогрева lex-state; synthetic block comment (`--synthetic-block-comment`)
для проверки дальней страницы.

### S11. PDF-корпус (grid painter)

На `foo4`/`print_wrap_pages` + synthetic: блочный комментарий через
границу страницы (дальняя страница первой), табы, CRLF, невалидный
UTF-8/escape, ZWJ/комбинирующие; PDFKit `page.string` и позиции footer;
mono/color; `CGColor(gray:0)` в PDF.

### S12. Края

- `imageable > paper` (если доступен borderless-принтер), вырожденный
  imageable, реальные аппаратные поля; A4/Letter/landscape.
- Font 6/10/13/16/72: `columns/rows`/`cellW`/`lineH`, отсутствие
  Swift-трапов; `page_count==0` на EOL-only документе (если добавить
  synthetic).
- Реальный принтер — вне M0, отдельный чек-лист M6.

## 5. Что считать результатом

- `out/runs/<ts>/events.jsonl` — полный лог; PDF — рядом.
- `out/runs/<ts>/notes.md` — ручные действия/наблюдения (paper, range,
  toggles, lifecycle).
- Итоговый отчёт `docs/notes/print_probe_mac_2026-12-XX.md`:
  - S1: подтверждена/опровергнута imageable-посадка, CTM/PDF-маркеры;
  - S3/S4/S5: preview, перезапрос, margins, scale;
  - S6/S7: диапазоны/footer/accessory;
  - S8/S9: lifecycle/teardown;
  - S2/S10/S11: wrap/PDF/перф/LRU/lex;
  - GO/NO-GO и правки плана/`PrintGeometry`/`PrintView`.

## 6. Критерии GO/NO-GO

1. **Preview** есть и вызывает `knowsPageRange`/`rectForPage`/`draw` до OK.
2. **Смена paper/orientation** перезапрашивает пагинацию; frame height/N
   обновляются; margins/centering/pagination сохраняются или
   переустанавливаются.
3. **`NSPrintInfo`** — панель меняет объект операции; view читает его.
4. **imageable-геометрия** даёт CTM `(img.minX,img.minY)` и контент без
   обрезки; paper-вариант показывает ожидаемый дефект.
5. **Диапазоны**: draw только выбранных, PDF-листы, footer абсолютный.
6. **Accessory**: KVO обновляет preview без перепагинации.
7. **Lifecycle**: sheet + закрытие/⌘Q/замена — без UAF/двойного teardown.
8. **Производительность**: первый layout ≈100 страниц не вешает окно
   дольше согласованного порога (зафиксировать факт; если >2 с — решать
   про фон/прогресс); draw страницы измерим и повторяем.

Если 1–3 не выполняются — план переводится на fallback: показать панель
без собственной пагинации (или с фиксированным layout), снять выбранный
`printInfo` после панели, построить layout и печатать операцией без
панели (или через `jobDisposition=.save`). Если 4 не выполняется —
пересчитать посадку по фактическому CTM (но ожидание из аудита сильное:
imageable-полоса).

## 7. Порядок работ

1. **P1 — shell** (0.5 дня): пустое окно, лог, asset loader, `ProbePrintView`
   с `paper`/`imageable`, headless PDF, PDFKit-проверка. Закрывает S1/S2.
2. **P2 — панель** (1 день): операция из `operation.printInfo`, accessory,
   `Mark`, paper/orientation/scale/range, S3–S8.
3. **P3 — painter/core** (1 день): layout из `brd_print`, `text`/`grid`
   painter, `print_wrap_pages`, PDF-корпус S11, far page/lex S10.
4. **P4 — жизненный цикл/перф** (0.5 дня): S9/S10, LRU, leaks.
5. **P5 — отчёт** (0.5 дня): `print_probe_mac_2026-12-XX.md`, правки плана
   и аудита.

## 8. Ограничения и безопасность

- Проба — **не** `bred4.app`; запускается из `~/bred4-probes/print-mac/`,
  не из репозитория; в git не входит.
- Печать только в PDF (`jobDisposition=.save`); реальный принтер не
  используется (это M6).
- `NSPrintInfo.shared` не мутировать без пометки; для изоляции запускать
  с `CFFIXED_USER_HOME=~/bred4-probes/print-mac/out/home` (панель может
  писать presets в user defaults).
- Закрывать инстанс по PID; не `killall`; не трогать чужие процессы.
- GUI-сценарии выполняются в сессии автора; headless-режимы не требуют
  `NSApplication.shared` и пригодны для повторных прогонов.
