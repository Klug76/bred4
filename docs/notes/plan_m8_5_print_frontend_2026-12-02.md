# План M8.5 срез 3: WinRT-frontend (win_print) — системный print UI

Дата: 2026-12-02. Контекст: ARCHITECTURE §13 (раскладка, объектная
`bred4_print_fe_objs`), PLAN M8.5 (срез 3), threading-дизайн
`design_print_threading_2026-12-01.md` (§5 — гибрид S + control-plane + точечный
marshal; §6 — подпункты-решения; §7 — три двери teardown), факты
`memo/facts-windows.md` (блоки «Print probe B», «Print painter M8.5 срез 2»),
код пробы B `E:\cpp\work\print_probe2\probe.cpp` (вне git — переносится по
штукам), painter срез 2 (`win_d2d_print.{h,cpp}`, коммит `37aefa3`).
Срезы 1–2 СДЕЛАНО; срез 3 замыкает печать на реальном системном UI.

## 1. Состав среза

1. `src/platform/win32/win_print.{h,cpp}` — WinRT-frontend: `PrintManagerInterop`
   по окну, source (три интерфейса), task/опции/тумблеры, preview/печать через
   painter-машина API, PrintJobContext + threading-контракт, teardown по трём
   дверям, runtime-гейт. One C++ TU с per-TU Win10-дефайнами.
2. `src/platform/win32/win_print_spans.{h,c}` — pure C, без WinRT: сбор
  .lex-спанов печатных страниц с клона (style = kind + 1; правило
   `BRD_LEX_LINE_MAX`; лениво per line/page). Часть `bred4_print_objs` —
   тестируется headless.
3. `src/core/brd_print.{h,c}` — минимальное: `brd_print_layout_doc()`
   (accessor клона для lex-пути) + attach lex на клоне в create
   (best-effort; в destroy НИЧЕГО — `brd_doc_close` сам `brd_lex_free`,
   brd_doc.c:789; детач на умирающем клоне только шумит). Владелец lex —
   ядро, платформа только читает.
4. `src/platform/win32/d2d_com/win_d2d_print.{h,cpp}` — preview-швы машины:
   `brd_print_machine_preview_texture` (D3D11-текстура → IDXGISurface) и
   `brd_print_machine_draw_preview` (replay closed page на поверхность,
   scale-to-fit; AA-нейтральность как у replay).
5. Меню/проводка: `IDM_FILE_PRINT` в File-меню (`win_main_menu.c`), Ctrl+P,
   grey-логика (gate/win_print_available + has_text), диспетч в `win_main.c`;
   персистентность стиля `settings.ini [print]` (`win_prefs.{h,c}`).
6. `tests/test_print_win32.c` — новые кейсы (spans-from-lex, preview-smoke);
   `tests/test_prefs_win32.c` — roundtrip `[print]`.
7. CMake: `bred4_print_fe_objs` (только exe), `bred4_print_objs` += spans.

Не в срезе: реальная бумага/Page Setup, печать выделения, Win7-печать,
mac, Release/Asan гейты (после — по явному указанию автора, конец этапа),
GUI-приёмка (вопросы системного диалога интерактивны).

## 2. Ключевые решения

### 2.1 Импорты WinRT — Resolve через GetProcAddress, без delayimp

Все прямые WinRT-точки — пять функций combase: `RoInitialize`,
`RoGetActivationFactory`, `WindowsCreateString`, `WindowsDeleteString`,
`WindowsGetStringRawBuffer`. Остальное (IPrintManager, source-интерфейсы,
делегаты) — vtable-вызовы COM-указателей, статических импортов не создают.
Решение: модуль резолвит эти пять у `LoadLibraryW(L"combase.dll")` в
runtime-гейте; `runtimeobject.lib`/`windowsapp` НЕ линкуем, delayimp не
настраиваем. Эффект: (а) загрузка exe не зависит от combase — Win7/WinRT-less
стенд грузится как раньше; (б) combase не грузится на старте (гейт — ленивый);
(в) импорт-аудит exe: `api-ms-win-core-winrt-*` отсутствуют как класс. WRL
(`Callback`/`ComPtr`/`RuntimeClass`/`Make`) — header-only, статических
импортов не даёт; НЕ используем `HStringReference`/`HString` (они зовут
`WindowsCreateString` статически) — тонкая обёртка `WString` над resolved
указателями. `DocumentSource.h`/`PrintPreview.h`/`PrintManagerInterop.h`,
`windows.graphics.printing{,.optiondetails}.h` — только в `win_print.cpp`.

### 2.2 PrintJobContext — модель S (design §4/§5)

`std::shared_ptr<PrintJobContext>`: каждый колбэк берёт локальную копию на
входе (§5.1); контекст умирает по последнему release — UI нигде не join'ит.
Поля:

- `machine` — painter-машина (`brd_print_machine_create` на UI-потоке до
  показа UI; владелец — контекст, `brd_print_machine_destroy` в деструкторе
  контекста на каком-то из потоков — только COM-release);
- `snapshot_version` — `doc->content_version` на момент снапшота (UI);
  doc после снапшота фронтом не трогается;
- layout-кэш (§2.4): `std::mutex` + до 3 записей `{layout, geometry-key,
  page dims}`; опубликованная текущая — `std::shared_ptr` через
  `std::atomic_load/store` (C++17);
- стиль — `std::shared_ptr<const BrdPrintStyle>` атомарной заменой
  (§5.2); `MakeDocument` берёт копию раз на задачу, `MakePage` — на вызов;
- `std::atomic<bool> cancel` — единый токен: системный Cancel
  (Completed=Canceled), content_version mismatch, teardown (§5.4);
- ComPtr-поле preview-таргета (`IPrintPreviewDxgiPackageTarget`) под
  `layout_mutex` (проба B: copy-out перед `InvalidatePreview`);
- источник — `weak_ptr` в WRL-source; колбэки делают `lock()` и молча
  `E_FAIL` при expiry (teardown уже прошёл — системе печатать нечем).

Один сеанс печати за раз: статический active-флаг; повторный `File → Print`
во время fly-out — лог + no-op (переключиться на flyout нельзя — окно
системное).

### 2.3 Marshal-примитив (design §5.4, §6.4)

Скрытое message-окно `Bred4PrintCtl` (WS_CHILD g_main, 0×0, скрытое; умирает
вместе с владельцем = дверь (b) бесплатно). Очередь `std::function` под
mutex + `PostMessage(WM_APP_PRINT)`; обработчик не должен блокировать.
Блокирующий marshal «пул → UI» (пересоздание layout) — promise/future с
таймаутом 1500 мс; inline-фолбэк по `GetCurrentThreadId()`; таймаут →
`Paginate` возвращает ошибку. Из пула никаких SendMessage/Send-простоев.

### 2.4 Кэш снапшотов и геометрия (design §6.5)

Старт: A4-лист (793.7008×1122.52 DIP), imageable = полный лист, layout
строится на UI-потоке с хуками (progress — лог + тост «Preparing print
layout…» после 300 мс, token — всегда 0 на UI). `Paginate` получает
`GetPageDescription(JOB_PAGE_APPLICATION_DEFINED)` → геометрия: ключ — квант
0.01 DIP по (page_w, page_h, img_l, img_t, img_r, img_b); кэш LRU ≤ 3
(A4-default + текущий + предыдущий); промах → marshal на UI (§2.3).
`rows_per_page = floor((img_h − line_h − 8) / line_h)`, `columns =
floor(img_w / cell_w)` (min 1); degenerate desc (стенки < 1 DIP по пробе) →
фолбэк пробы B: полный лист от desc.PageSize, иначе A4. Дополнительно
геометрия хранит page dims + imageable (для `AddPage`/preview-scale).

### 2.5 Lex-спаны клона (ядро + pure C хелпер)

Клон — настоящий `BrdDoc`; lex живёт на нём: `brd_print_layout_create`
делает `brd_lex_attach_ex(clone, brd_lex_lang(src))` (best-effort: no
table/too large → без спанов, печать ink — как экран без highlight);
destroy — ничего (`brd_doc_close` освобождает lex сам — аудит п.1.1).
Платформенный доступ: `brd_print_layout_doc(l)` (контракт мутности уже
есть — one-thread-at-a-time, frontend сериализует). Спаны lex'а —
line-relative в обоих режимах запроса (`e.base = start` —
brd_lex_b.c:324); конвертация в печатный стиль: `style = kind + 1`
(как `apply_lex_styles` экрана) и **`line = row.line`** — scoping-поле:
`BrdPrintSpanStyle` получает `int32_t line` (`< 0` = «любая строка»,
срез-2 синтетика не меняет семантики), painter перед применением
собирает в scratch спаны нужной строки (`line == row.line || line < 0`)
и делает прежний бинарный поиск по scratch — иначе page-массив смешивает
одинаковые line-relative байты разных строк (аудит п.1.8). `win_print_spans.c`: per page — строки
непрерывны, строки ≤ `BRD_LEX_LINE_MAX` лексируются целиком ОДИН раз на
страницу (contiguous-dedupe «line == предыдущей»; строка может
пересекать страницы — дедуп внутри каждой страницы), mega-line строки →
slice [row.start_byte, row.end_byte) как экран (win_edit_renderer_
d2d.c:837; lexb сам клампит 32K-окно — brd_lex_b.c:294); конкатенация
без dedupe (wrap-ряды диз'юнктны по байтам). Результат — heap-массив,
освобождает вызывающий (frontend/тест). Вызов в пуле — под `work_mutex`
контекста (lex scratch не потокобезопасен; MakePage/MakeDocument/
Paginate могут прийти параллельно). Спаны передаются всегда, включая
mono (painter сам игнорирует style ≥ 2 — аудит п.1.3, смена mono→color
без пере-скана).

### 2.6 Preview (система зовёт MakePage лениво)

Машина (новое в `win_d2d_print.h`):

```c
/* Preview support (print frontend): a B8G8R8A8 render target as a DXGI
 * surface; DrawPage happens outside (the WinRT preview target). */
HRESULT brd_print_machine_preview_texture(BrdPrintMachine *m,
        UINT32 w, UINT32 h, IUnknown **out_surface);
/* Replay a closed page onto the surface, scaling page DIPs to fit;
 * grayscale AA + default rendering params (determinism rule §2 facts). */
HRESULT brd_print_machine_draw_preview(BrdPrintMachine *m,
        const BrdDCmdList *page, IUnknown *dxgi_surface,
        float page_w, float page_h);
```

`MakePage(desiredJobPage, w, h)`: `APP_DEFINED`(0xFFFFFFFF) → page 1 (проба
B: иначе footer печатает 4294967295); страница вне [1..count] → log + page 1;
текстура ceil(w)×ceil(h) → machine draw → QI `IDXGISurface` →
`previewTarget->DrawPage(jobPage, surface, 96, 96)`. Оба машинных шва —
под machine-lock (CreateTexture2D — direct immediate-context-операция;
аудит п.1.2), каждый — отдельным захватом, как replay. Масштаб = width /
page_w (проба B). `SetJobPageCount(FinalPageCount, page_count)` — только
в `Paginate` (на InvalidatePreview не зовётся — проба B).

### 2.7 Печать (MakeDocument)

Копия контекста на входе → read_options (CustomPageRanges INT32 → `job_
pages` как в пробе B: ranges ∩ [1..count], sort+unique; пусто → все) →
`job_begin(machine, docPackageTarget, 300)` → цикл по страницам: token?
→ `work_mutex` { spans } → `paint_page` → `job_add_page` → token-check →
`job_close` (блокирующий, на пуле — штатная модель). `Close` hr в log.
Style — копия с атомарного shared_ptr один на MakeDocument (§5.2).

### 2.8 Control-plane (UI-поток) и опции

`PrintTaskRequested` (UI): `CreatePrintTask(title = имя файла без пути,
иначе "Untitled")` → `task->get_Options` →
`put_MediaSize(IsoA4)` (всегда; ARCHITECTURE: job settings не персистятся,
A4-default при каждом открытии UI) → `PageRangeOptions Allow*
(TRUE×2)` → тумблеры `IPrintTaskOptionDetails2::CreateToggleOption`
(ids `bred4Monochrome` → "Black and white", `bred4PageNumbers` → "Page
numbers", `TrySetValue(boxed bool)` из опубликованного стиля) +
`DisplayedOptions::Append` → `add_OptionChanged` → `IPrintTask2::
put_IsPreviewEnabled(TRUE)` (best-effort) → `task->add_Completed` → в
`SourceRequested` — `SetSource(self)` sync (без deferral, проба B).
Инициализирующие `TrySetValue` тоже вызывают `OptionChanged` — публикация
стиля из него идемпотентна (свежий стиль всегда из текущих полей —
аудит п.1.6). `OptionChanged` (UI): OptionId строкой (IPropertyValue →
IStringable фолбэк, проба B) → `get_Value` бокс-bool → НОВЫЙ иммутабельный
стиль (atomic store) → `InvalidatePreview` БЕЗ локов (re-entrancy — §5.4).
`ShowPrintUIForWindowAsync` → `IAsyncOperation<bool>` (не Action — факт
пробы); completion → состояние UI.

### 2.9 Cancel-детект (mismatch) и тост

Session-timer 1 Гц на message-окне: `doc->content_version` (UI-поток —
безопасно) != `snapshot_version` → токен cancel + `brd_print_job_cancel`
(если job жив) + тост «Document changed. Printing canceled.» + revoke
подписок task/option (flyout уже открыт системой — его жизнь не управляется
нами). Дополнительно проверка в `OptionChanged` (то же условие). Пул между
`AddPage` и в начале `MakePage` читает только токен. Пустой после правки
документ (count 0) ловится тем же условием (snapshot_version уехал) и
guard'ами колбэков (E_UNEXPECTED).

### 2.10 Teardown — три двери (design §7)

- (a) `PrintTask.Completed` (Submitted/Canceled/Failed/Abandoned): отметить
  finished; Canceled/Failed → токен cancel; revoke регистрации
  (requestedToken/optionChangedToken/taskToken — как проба B teardown).
- (b) закрытие окна-владельца: message-окно — WS_CHILD g_main →
  `DestroyWindow` каскад → его `WM_DESTROY` = revoke + cancel + release
  UI-refs (машину держит контекст — умрёт с пулом корректно).
- (в) таймеры: show-action cap 10 с после task-finished (probe-находка:
  `Completed` show-операции может не прийти); 5 мин полный cap сеанса.
- UI при teardown не удаляет контекст: роняет свои `shared_ptr`/ComPtr;
  последняя ссылка — из пула, деструктор контекста destroy'ит машину и
  layout'ы (COM-release; ок на MTA).
- Персистентность стиля: на ВСЕХ дверях teardown `style_changed` fires
  с финальным опубликованным стилем (правки тумблеров не теряются;
  merge-механика prefs не даёт повторных записей — аудит п.1.7).

### 2.11 Runtime-гейт и меню

`win_print_available()` — ленивый один раз: `LoadLibrary combase` + резолв
5 функций + `RoInitialize(STA)` (не RoUninitialize — факт пробы/Sumatra;
уже есть STA от `win_dlg_system` → `S_FALSE` — успех; `RPC_E_CHANGED_MODE`
— фейл) + `RoGetActivationFactory
(RuntimeClass_Windows_Graphics_Printing_PrintManager)` + QI
`IPrintManagerInterop`. false → пункт серый всегда. `file_menu_update_
state`: IDM_FILE_PRINT greyed = !(available && win_session_has_text).
Пункт между «Save As…» и separator'ом «Copy Full Path»; Ctrl+P — label +
accel (таблица 10 → 11 записей). Диспетч: `win_print_show(g_main, …)`.
Guard пустого документа: после создания layout `brd_print_page_count ==
0` → log + abort без flyout (аудит п.1.4).

`win_print.h` ABI (только windows.h + core):

```c
/* Runtime gate: once per process, see §2.11. Greys the print menu item. */
bool   win_print_available(void);

/* Open the system print flyout for `owner`; snapshots the document first
 * (UI thread). Logs and returns without side effects when unavailable,
 * busy or the doc has no text. colors/style come from the current theme
 * and [print] prefs; style_changed fires once at task completion with
 * the final toggles (persistence), else with the initial style. */
void   win_print_show(HWND owner, BrdDoc *doc,
                      const BrdPrintColors *colors, float font_px,
                      const BrdPrintStyle *style,
                      void (*style_changed)(void *ud, const BrdPrintStyle *s),
                      void *ud);
```

`win_main.c` собирает `BrdPrintColors` из `win_theme_init(g_ui.theme)`
(ink = text, dim = dim, footer = dim, syntax = theme.syntax[0..kind N)),
`font_px = font_pt * 96 / 72` (DIP 96/inch), style из prefs, и
`style_changed`-замыкание-функцию, пишущую `[print]`. Пересборка темы на
каждый вызов — дёшево, нет глобального состояния.

### 2.12 Персистентность `[print]`

`WinSettings` += `bool print_monochrome` + `bool print_page_numbers`
(дефолты true — ARCHITECTURE §13). Parse в `parse_settings` (section
"print"), serialize `brd_ini_w_section(&w, "print")`, mask `PREF_PRINT`
(обе в одном бите), `win_prefs_equal` (+ `effective_equal`, если
делегирует). Значение обновляется только через `style_changed` — merge-
механика prefs не трогается.

## 3. Порядок потока печати (инвариант для аудита)

UI: Print → gate → machine + font + A4-layout (hook progress) → context →
message window → GetForWindow + add_PrintTaskRequested →
ShowPrintUIForWindowAsync → (UI свободен).
Система: PrintTaskRequested (UI) → SourceRequested → SetSource →
GetPreviewPageCollection (pool) → Paginate (pool) [геометрия → кэш →
SetJobPageCount] → MakePage (pool, лениво) ← InvalidatePreview → Paginate …
Print → MakeDocument (pool): begin → add_page×N → Close (~10 с/100 стр).
Cancel/mismatch/teardown → токен → pool не добавляет новые страницы, Close
фейлится кодом отмены (факт A2) → Completed → teardown → prefs.

## 4. Тесты

1. `test_print_win32.c` (headless; печатный стек есть везде, skip 77):
   - `page_spans_from_lex` — doc «int a = 42; // k» + язык C: spans
     страницы: есть span style 2 (comment → kind 1 + 1); тождество с
     `brd_lex_line_view(clone_doc, row, …)` по `brd_print_layout_doc`
     (те же kind/байты); mega-line ≥ 2·BRD_LEX_LINE_MAX: per-row слайсы,
     без дублей, покрытие [row0.start_byte, last.end_byte).
   - `page_spans_dedupe` — wrap-строка (columns 12, rpp 3): спаны
     строки-страницы применяются обоим рядам (paint с spans — пиксельная
     проверка comment-цвета на обоих рядах через replay).
   - `preview_texture_smoke` — paint(A4-геометрия) → preview_texture
     200×240 → draw_preview → S_OK; повторный draw — S_OK (dc-жизненный
     цикл); NULL-аргументы → E_POINTER.
   - `layout_doc_accessor` — doc(l) != NULL, line_count совпадает,
     brd_lex_state_id(doc(l)) != 0 при C.
2. `test_prefs_win32.c` — `[print]` roundtrip: дефолты (true/true),
   загрузка `print.monochrome=0` → false; сериализация пишет обе.
3. Импорт-аудит: `dumpbin /imports bred4.exe` — `api-ms-win-core-winrt-*`,
   combase.dll, runtimeobject.lib отсутствуют; documenttarget.dll и
   xpsservices по-прежнему нет (как срез 2).
4. Ручное (автор, после среза): печать в Microsoft Print to PDF (3/100 стр,
   footer, вектор), cancel, тумблеры live, A4, правка во время задачи, Win7
   stub — пункты серые.

## 5. CMake

```cmake
add_library(bred4_print_objs OBJECT
  src/platform/win32/d2d_com/win_d2d_print.cpp
  src/platform/win32/win_print_spans.c)        # pure C, same lib
add_library(bred4_print_fe_objs OBJECT
  src/platform/win32/win_print.cpp)
target_include_directories(bred4_print_fe_objs PUBLIC src)
bred4_warnings_as_errors(bred4_print_fe_objs)
# exe += bred4_print_fe_objs; библиотеки не добавляются (combase resolved
# в runtime; интерфейсы — через vtable), /std по умолчанию c++17 достаточен
```

Render-тесты по-прежнему не линкуют печать. `test_print_win32` линкует
spans автоматически (через print_objs); lex-объекты уже в `bred4_core_test`.

## 6. Аудит (что проверить против кода/проб)

1. Import-инвариант: win_print.cpp НЕ имеет `runtimeobject.lib`-импортов;
   пять resolved-функций покрывают всё (grep по `Ro`/`WindowsCreateString`
   в объектнике). WRL-типы не тянут combase (HStringReference не используем).
2. GetRuntimeClassName/GetTrustLevel у source — строки как в пробе B
   (`Windows.Graphics.Printing.IPrintDocumentSource`, BaseTrust).
3. Делегаты: `Callback<…>(fn).Get()` refcount-1 adoption для всех
   подписок; revoke-порядок как проба B (записи живых объектов).
4. `IAsyncOperation<bool>` + `put_Completed`; show cap 10 с (дверь (в)).
5. `MakePage`/`MakeDocument` берут `atomic_load` layout И style локально на
   входе (§5.1/§5.2/§5.3); `InvalidatePreview` вне локов; preview-ComPtr
   copy-out под layout_mutex.
6. Threading-инварианты: doc не читается из пула (только snapshot_version/
   layout/машина); lex под work_mutex; machine-lock на страницу (модель
   срез 2); Close под локом (D2D-вызов).
7. `GetPageDescription(APP_DEFINED)` vs `IPrintTaskOptions2::
   get_CustomPageRanges` (INT32 first/last, границы), WinRT Rect =
   X/Y/Width/Height (факт пробы).
8. Меню: id-сдвиг (IDM_FILE_PRINT = 204) не задевает блок IDM_FILE_MRU_*
   (300+) и RELOAD-блок; accel-таблица размер 11; Ctrl+P не занята.
9. Prefs: `PREF_PRINT` в merge/serialize/parse/load-дефолтах; `save_mask`
   пишет секцию `[print]`; unknown-key парсинг прежний.
10. Lex-жизненный цикл клона: attach в create (best-effort), НЕТ detach
    в destroy — `brd_doc_close` сам освобождает; `brd_lex_state_id`
    клона != 0 при языке с таблицей. Аудировано: brd_doc.c:789.
11. Spans передаются всегда (в т.ч. mono) — painter глушит style ≥ 2 сам;
    смена mono→color не требует пере-скана.
12. `win_print.cpp` /W4 /WX: ABI-структуры zero-init, `swprintf`,
    lambdas-Callback, компиляция с /std:c++17; `S_FALSE` от RoInitialize —
    успех.
13. Per-TU Win10-дефайны ДО всех включений в win_print.cpp; WinRT-заголовки
    не протекают в win_print.h/win_print_spans.h.
14. Тест-развязки не открывают окно/фокуса (hermetic-правила) — печать в
    тестах headless против mem-target и preview-текстуры (без system UI).

## 7. Порядок работ

1. Этот план → аудит против кода/проб (правки плана).
2. `brd_print` (doc-accessor + lex attach/detach) + `win_d2d_print`
   preview-швы + `win_print_spans.{h,c}`; `build.bat Debug`.
3. `win_print.{h,cpp}` + menu/prefs/CMake; `build.bat Debug`.
4. Тесты: `test.bat fast` (плюс новые кейсы); импорт-аудит exe.
5. `gate.bat` (Debug); коммит + push; memo facts/log; PLAN/ARCHITECTURE
   метки; handoff-заметка.
6. Отдельно (по указанию автора): `gate.bat release`, `test.bat full Asan`,
   GUI-приёмка печати.

Выход среза 3: Windows-печать полностью собрана (frontend + painter +
core), импорт-гейт Windows 8+; mac-слайс не начинаем (handoff без него).

## 8. Результат реализации (02.12, fast 57/57, gate 58/58 + perf 3/3)

- **Импорт-аудит**: `dumpbin /imports` bred4.exe и test_print_win32.exe —
  ноль `api-ms-win-core-winrt-*`/combase/runtimeobject/documenttarget;
  dxgi.dll по-прежнему нет (QI от d3d11-девайса). WRL тянул
  `RoOriginateError` через ErrorHelper (NTDDI≥WINBLUE) — снято флагом
  `InhibitRoOriginateError` у RuntimeClass (заглушки не понадобились).
- **Правки против плана по ходу**: `IPrintManagerInterop` — глобальный
  интерфейс (вне namespace ABI); параметры лямбд-делегатов — интерфейсы
  (runtime-классы в C-заголовках только fwd-declared); COM в C-тестах —
  `lpVtbl` (`__uuidof` — C++-only).
- **Латентный баг painter'а срез 2 — исправлен** (аудит п.1.8-тест
  `page_spans_wrapped_row_paint` поймал): draw-кластеры несли абсолютные
  клетки → 2-й+ ряды строки уезжали за imageable (ink 30px вместо ~600).
  Фикс: `build_draw_clusters(m, n, base_cell = row.start_cell)`; экран
  делает то же («window-relative», win_edit_renderer_d2d.c:900).
- **Пропущенный SetTarget** в `draw_preview` (EndDraw 0x88990001) —
  найден preview-тестом, добавлен `dc->SetTarget(bmp)` до BeginDraw.
- Ключ `[print] print_monochrome` — 16 символов (первая версия парсера
  резала до 15 — roundtrip-тест поймал).
- Тест-развязки: spans-from-lex с тождеством против `brd_lex_line_view`
  на клоне; wrap-row paint (цвет на каждом ряду + «лексинг ровно один
  раз»); preview texture smoke (QI IDXGISurface + двойной draw + null).
- Отложено на приёмку (как и планировалось): preview с ranges, Close/
  Cancel на 100 стр. в живом диалоге, Win7-стенд, физический принтер.

