# Аудит плана M8.5 срез 3 (win_print frontend) — 2026-12-02

Проверка `plan_m8_5_print_frontend_2026-12-02.md` против кода и проб.
П.1–14 чек-листа плана §6; находки с правками. Ссылки — `файл:строка`.

## 1. Правки плана (приняты до реализации)

1. **Lex detach на клоне не нужен** (§1.3/§2.5 поправить): `brd_doc_close`
   сам делает `brd_lex_free(doc->lex)` (brd_doc.c:789); `brd_lex_detach`
   на клоне даже вреден (bump `lex_gen`, лишний reset). Решение: ядро
   attach'ит lex в `create` (best-effort), в destroy — ничего. Упрощает
   контракт и убирает двойное освобождение.
2. **`brd_print_machine_preview_texture` под machine-lock** (§2.6):
   `CreateTexture2D` — прямая работа с immediate-контекстом устройства
   машины (D2D рисует на том же девайсе); без лока возможна гонка с
   параллельным `paint_page`/`draw_preview` из другого колбэка
   (MakePage/Paginate могут прийти параллельно). Оба шва — один лок.
3. **Spans всегда передаются** (§6.11 → новое правило): при mono painter
   сам игнорирует style ≥ 2 (`brd.syn` не создаётся при `style.monochrome`,
   cluster_brush падает к ink — win_d2d_print.cpp:381-397). Передача spans
   при mono безопасна и дешевле в коде; «не передавать при mono» отменено.
   Побочный бенефит: смена mono→color в UI без повторного lex (spans уже в
   кадре; style копируется свежий на MakePage).
4. **Пустой документ имеет текстовый хвост**: `brd_doc_has_text` (true при
   `line_count > 1`, т.е. «\n»-документ) — меню пункт разрешён, но layout
   даёт rows=0/pages=0 (Σ line_len = 0 — правило срез 1). Guard в
   `win_print_show`: после создания layout `brd_print_page_count == 0` →
   log + abort сеанса без flyout (страницы, пригодные к печати, нет).
   Доп. guard в `Paginate`/`MakeDocument` на count==0 → E_UNEXPECTED.
5. **`RoInitialize` после чужого `CoInitializeEx(STA)`**: `win_dlg_system`
   уже может инициализировать квартиру (ensure_ole, APARTMENTTHREADED —
   win_dlg_system.cpp:56). `RoInitialize(RO_INIT_SINGLETHREADED)` в этом
   случае вернёт `S_FALSE` (та же квартира, WinRT уже активен) — гейт
   трактует `SUCCEEDED`, а не `== S_OK`. `RPC_E_CHANGED_MODE` — фейл.
6. **Toggles при `DisplayedOptions`-Append**: порядок пробы B — GetFrom-
   PrintTaskOptions → CreateToggleOption×2 → TrySetValue из published
   style → Append ids. `OptionChanged` приходит и на наши `TrySetValue`
   (инициирующие вызовы) — публикация стиля из него идемпотентна (свежий
   стиль из текущих полей). Безопасно; в план добавлена оговорка.
7. **Persist на ВСЕХ дверях teardown**: окончательный стиль публикуется и
   при (a) Completed (Submitted/Canceled/Failed/Abandoned), и при (b)
   закрытии окна, и при (в) таймауте — правки тумблеров не теряются при
   аномальном выходе; merge-механика prefs не даёт повторных записей.
8. **Page-массив спанов не смешивает строки без scoping** (новое, §2.5 +
   painter ABI): spans хранятся line-relative, а `apply_span_styles`
   (win_d2d_print.cpp:182) фильтрует строку-ряд ТОЛЬКО по overlap байт —
   спаны других строк страницы с теми же байтами уедут в чужие ряды.
   Решение: `BrdPrintSpanStyle` += `int32_t line` (номер строки клона,
   `< 0` = «любая», совместимость с существующим seam'ом);
   painter перед применением собирает scratch-вектор спанов
   (`line == row.line || line < 0`) и делает прежний бинарный поиск по
   нему (внутри строки спаны от lex идут по возрастанию start). Хелпер
   `win_print_page_spans` проставляет `line = row.line`; page-массив
   естественно сортирован по (line, byte_off). Срез-2 синтетика (тест
   mono_vs_color `{0,7,2,…}`) получает `line = -1` — тесты зелёные.

## 2. Подтверждено против кода

- **Координаты lex-спанов line-relative** и для slice-запросов: tier-B
  эмиттирует с `e.base = start` (brd_lex_b.c:321-324); экран так и живёт
  (`apply_lex_styles` сравнивает со span byte_off из grid-карты —
  win_edit_renderer_d2d.c:758-774). Конвертация `style = kind + 1` —
  там же.
- **BRD_LEX_LINE_MAX = 32768** (brd_lex.h:27); lexb сам клампит запрос
  до 32K-окна (brd_lex_b.c:294-297) — per-row slices печати малы
  (wrap-ряды), кэш tier-B клавиширует по (row, start, end, version,
  lex_gen) — повторный лекс страницы на репагинации дёшев; у клона
  `content_version` константен.
- **tier-A на клоне никогда не публикуется** (`lexa_line_spans_view` —
  только сохранённые строки сканера; на клоне сканер не крутится) → всё
  через tier-B — ожидаемая модель, совпадает с fallback'ом экрана.
- **`brd_lex_attach_ex`/`brd_lex_lang`** — публичные (brd_lex.h:129-141);
  attach по капу (`ATTACH_TOO_LARGE`) возвращает код, не NULL-падение —
  best-effort в create корректен. Пул клона = родительский `doc->pool`
  (brd_print.c:58) — attach аллоцирует там же; UI-поток делает create.
- **Спаны конкатенируются без dedupe**: wrap-ряды диз'юнктны по байтам
  (break-точки на границе кластера, `end_byte == next.start_byte`);
  для строк ≤ MAX лексинг whole-line один раз на строку страницы —
  contiguous-dedupe достаточен. НО: строка может пересекать страницы —
  дедуп внутри страницы (line == предыдущей), не глобально. Уточнено.
- **Painter-контракт spans** — line-relative диапазоны, бинарный поиск по
  кластерам слайса (win_d2d_print.cpp:182-203) — подходит обеим моделям
  сбора (whole-line и per-row).
- **BRD_LEX_SYNTAX_COUNT = 15, BRD_THEME_SYNTAX_MAX = 32** — экран
  создаёт полный палитру (win_edit_renderer_d2d.c:308); печать берёт
  `theme.syntax` целиком, count = BRD_LEX_SYNTAX_COUNT.
- **Machine-lock семантика срез 2**: paint/job/replay уже под `m->lock`
  (win_d2d_print.cpp:363/475/514/521/541/603); новые preview-швы встают
  в тот же дисмipline. D2D SINGLE_THREADED + внешний лок — дизайн §5.5.
- **Пустота документа**: `brd_print_layout_create` считает по Σ non-EOL
  байт (brd_print.c:78-83) — «\n» → 0 строк (правило аудита срез 1) —
  см. правку 4.
- **Prefs**: дефолты — `prefs_defaults` (win_prefs.c:76, designated
  initializer); маски PREF_* (win_prefs.c:10-19) + `save_mask` sections
  (win_prefs.c:938+); `win_prefs_equal` fieldwise (:988), `effective_
  equal` — тоже fieldwise по общим полям (:975) — оба обновить; parse —
  строка `strcmp(r.section, "print")`; тест-файл `test_prefs_win32.c`
  (RoundTrip/…), добавка — новый кейс `PrintRoundTrip`.
- **Меню**: `IDM_FILE_FIRST = 200`, порядок NEW..EXIT (win_main_internal.h:43-49);
  `IDM_FILE_PRINT` = 204 со сдвигом хвоста (COPY_PATH/EXIT/RELOAD_*) —
  максимум `IDM_RELOAD_MENU = 239 < 300` (блок MRU не задет). Accel —
  `CreateAcceleratorTableW(acc, 10)` → 11 (win_main_menu.c:361); Ctrl+P
  свободна (существующие: N/O/S/Shift+S/F/H/G/F3/Shift+F3/Alt+Enter).
- **Тост**: `win_toast_show` — UI-поток, из маршал-задач и таймера ✓.
- **Probe-контракты подтверждены по коду пробы** (`print_probe2/probe.cpp`,
  вне git): `GetForWindow`+`ShowPrintUIForWindowAsync` → `IAsyncOperation
  <bool>` (:1119/1138); `CreatePrintTask`+options (:842-905); тумблеры
  (:908-1007); `OptionChanged` OptionId через IPropertyValue→IStringable
  (:962-1003); source-класс RuntimeClass с GetRuntimeClassName/
  GetTrustLevel (:411-432); `GetPreviewPageCollection` →
  `ID_PREVIEWPACKAGETARGET_DXGI` + self-QI (:435-454); `Paginate` →
  `GetPageDescription(APP_DEFINED)` + `SetJobPageCount(FinalPageCount)`
  (:527-570); `MakePage` → D3D11-текстура → DXGI-surface → D2D bit-
  map → scale-to-fit → `DrawPage(jobPage, surface, 96, 96)` (:641-699);
  `MakeDocument` → read_options/`job_pages` → CreatePrintControl →
  AddPage → Close (:456-524); teardown-revoke порядок (:1186-1193);
  `InvalidatePreview` вне лока (:592-602).
- **Внешние ссылки на интерфейсы** — только vtable; прямые combase-точки
  в пробе: RoInitialize (:1397), RoGetActivationFactory (PropertyValue/
  PrintManager/PrintTaskOptionDetails) — укладываются в резолв-список
  §2.1 плана (5 функций).

## 3. Дополнительные развязки, зафиксированные в плане

- `WString`-обёртка (resolved `WindowsCreateString/DeleteString/
  GetStringRawBuffer`) — единственная замена WRL HString*; всё остальное
  WRL header-only.
- Layout-запись кэша несёт page dims + imageable — `AddPage` (MakeDocu-
  ment) и preview-scale (MakePage) берут из записи, не из деструкции
  desc (desc живёт только внутри колбэка).
- `SetJobPageCount` — только в Paginate (проба: на InvalidatePreview не
  зовётся).
- MakePage за пределами [1..count] (расхождения после репагинации) →
  log + страница 1 (APP_DEFINED-аналог), печать не ломаем.
- Проверка `win_print_page_spans` в тесте идёт через `brd_print_layout_
  doc` — accessor добавлен ядром; lex attach в тесте не нужен (create
  прикрепил по языку исходного doc).

## 4. Вердикт

План согласован с кодом и пробами; правки §1 внесены в план до
реализации. Риски, отложенные на приёмку: preview-поведение с ranges
(пробой не тестировалось), реальный Close/Cancel на 100 стр., Win7
(stub-грей). Автотесты среза — §4 плана (headless: spans/preview-швы/
prefs/imports).
