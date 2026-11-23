# Журнал: Windows (bred4)

Только записи этой машины; новые — в конец файла. Полные архивные
журналы — `archive/memo-full-*.md`, ротации этого лога —
`archive/memo-log-windows-<дата>.md`.

Предыдущая ротация — `archive/memo-log-windows-2026-11-19.md`.

## 2026-11-19 — M8, срез 1: цель-объект и D3D11-бэкенд

**Архитектура.** `BrdRenderTarget` в `win_d2d_wrap` перестал быть typedef'ом `ID2D1RenderTarget` и стал непрозрачным объектом-целью: `kind` (Hwnd/Wic/D3D), `base` для всей отрисовки, для D3D — устройство/контекст/свопчейн/`ID2D1Device`/`ID2D1DeviceContext4`/target-bitmap. Рендерер не изменился (по-прежнему один указатель), обёртка диспетчеризует resize/present/release по виду; WIC-цель — значение внутри PNG-канваса (`owns_base=false`, release для неё — no-op). Новый вход `brd_d2d_create_target` выбирает бэкенд: process-wide `brd_render_set_backend` (default D2D, тесты не зависят от железа; `win_main` ставит AUTO после prefs). D2D-запрос идёт сразу в HwndRT, AUTO/D3D пробуют D3D и логируют откат.

**D3D.** Тот же C++ TU собран с `_WIN32_WINNT=0x0A00`/`NTDDI_VERSION=NTDDI_WIN10_RS2` через `#undef`/`#define` до `windows.h`, чтобы остальной проект остался на Win7-заголовках. Порядок: QI `ID2D1Factory1` и `IDWriteFactory4` (нет — Win10-путь недоступен, откат до создания устройства), `D3D11CreateDevice` (BGRA, 11_1…9_1, hardware→WARP, повтор без 11_1 при `E_INVALIDARG`), `IDXGIDevice → adapter → GetParent → IDXGIFactory2`, `CreateSwapChainForHwnd` (`B8G8R8A8`, 2 буфера, `FLIP_DISCARD`, фолбэк `FLIP_SEQUENTIAL`), `MakeWindowAssociation(NO_ALT_ENTER)`, `CreateDevice`/`CreateDeviceContext`/QI DC4, `SetDpi(96,96)`, bitmap из DXGI-surface и `SetTarget`. `Present(0,0)` в `end_draw`; `DXGI_STATUS_OCCLUDED` — успех. `brd_d2d_hresult_is_recreate` расширен на `DXGI_ERROR_DEVICE_REMOVED/RESET/DRIVER_INTERNAL_ERROR`; resize — `SetTarget(NULL)` → `ResizeBuffers` → новый bitmap (нулевые размеры откладываются). Новых экспортов, кроме `D3D11CreateDevice` (d3d11.dll есть и на Win7), нет: фабрики DXGI берутся через QI, `CreateDXGIFactory2` не зовётся.

**Проверка.** Сборка чистая (`/WX`), `test.bat full` — 52/52, `gate.bat` — perf 3/3. Новый тест `render.backend_targets_and_color_capability`: D2D-цель и Auto-цель создаются на **дочернем** окне (как панели приложения), resize/begin/end/present проходят; `BRED4_EXPECT_D3D=1` требует, чтобы Auto дал именно D3D-цель — на этой машине прошло, значит flip-свопчейн на child HWND работает. `dumpbin /imports` по `bred4.exe`: d2d1/DWrite/d3d11 (`D3D11CreateDevice`), dxgi.dll нет, Win10-only статических импортов нет.

**Дальше.** Срез 2: `FONT_EMOJI` (Segoe UI Emoji → Symbol → UI, выбор семейства после создания цели), `TranslateColorGlyphRun` + `DrawColorBitmapGlyphRun` для bitmap-эмодзи, COLR-слои, клип по прямоугольнику кластера, монохромный фолбэк для SVG/нецветных целей; PNG остаётся монохромным. Срез 3: `[settings] renderer`, пункт Settings, A/B-замер, ручная приёмка emoji. План и детали — `docs/notes/plan_m8_d3d_2026-11-19.md`.

## 2026-11-19 — M8, срез 2: цветные emoji

**Слот шрифта.** Добавлен `FONT_EMOJI` (Segoe UI Emoji → Segoe UI Symbol → Segoe UI) для `U+1F000..1FAFF` и `U+2600..27BF`; `FONT_SYMBOL` остался для служебных глифов (маркер конца документа). На нецветной цели (HwndRT/WIC) порядок кандидатов обратный — первым Symbol, поэтому картинка прежняя. Цель теперь создаётся до шрифтов: `create_device_resources` выставляет `color_glyphs = brd_d2d_target_color(rt)`, и `pick_font_families`/`rebuild_fonts` выбирают порядок; при смене возможностей пересозданной цели шрифты и layout'ы пересобираются (лог `font slot 3`).

**Отрисовка.** `BrdGlyphCluster` получил флаг `color` (рендерер ставит его для слота EMOJI); `GridContext` — `color_rt`, `color_possible`, `clip_top/clip_h`, в C-шов добавлены `clip_top/clip_h` (все вызовы обновлены, включая EOL/gutter/EOF). Цветной кластер рисуется отдельным под-раном: `IDWriteFactory4::TranslateColorGlyphRun` с TRUETYPE|CFF|COLR|SVG|PNG|JPEG|TIFF|PREMULTIPLIED_B8G8R8A8; bitmap-слои — `ID2D1DeviceContext4::DrawColorBitmapGlyphRun`, COLR — `DrawGlyphRun` кистью из `runColor` (paletteIndex 0xFFFF — ink), SVG/прочее — монохромный контур. Вокруг слоёв — `PushAxisAlignedClip` по прямоугольнику кластера (лево+cols·cell_w, верх строки, line_h), поэтому широкая цветная лигатура не наезжает на соседей; нет слоёв — обычный монохромный путь. Быстрый `all_simple` путь отключён для строк с цветными кластерами. PNG (WIC-цель) остаётся монохромным.

**Проверка.** Сборка чистая, `test.bat full` 52/52, `gate.bat` perf 3/3. Весь `test_render_win32` прогнан на D3D: `BRED4_RENDERER=d3d ./build/test_render_win32.exe` — 69/69; в `bred4_test_dbg.log` `render: target=d3d`, `font slot 3: 'Segoe UI Emoji'`, `color: color glyph layers drawn` (однократный пробник в `draw_color_cluster`). На D2D слот откатывается на Symbol, счётные тесты не изменились.

**Осталось.** Срез 3: ключ `[settings] renderer=auto|d2d|d3d`, пункт Settings, A/B-замер D2D/D3D, `dumpbin`-аудит после среза, ручная приёмка цветных emoji (🚀, ❤️, флаг, ZWJ-семейство) и поведения клипа.

## 2026-11-19 — M8, срез 3 (частично): ключ renderer и A/B

**Ключ.** `[settings] renderer=auto|d2d|d3d` — новый `WinRenderBackend` (`WIN_RENDER_D2D/D3D/AUTO`, default Auto), поле `WinSettings.renderer`, разбор/сериализация/equal/effective_equal/маски (`PREF_RENDERER 0x200`). `win_main` после загрузки настроек маппит значение в `brd_render_set_backend` до создания окон. Смена действует только после перезапуска: рендерер создаётся на `WM_CREATE` каждого контрола, живое пересоздание не делалось. Тест `PrefsFixture.RendererRoundTrip` (default, запись/чтение, неизвестное значение → Auto).

**A/B.** `sample_minified` в Debug, скрытое окно, меряется `draw()` вместе с `EndDraw`/`Present`: wrap-скролл median 33.35 → 2.66 мс (worst 33.44 → 3.29), range-edit 33.36 → 1.39 мс, row-end caret 0.46 мс в установившемся режиме (worst 33.85 → 2.15), thumb-drag worst 23.21 → 19.15 мс, холодный wrap-кадр 314.9 → 257.4 мс. Разница в кадрах — скрытый HwndRT делает GDI-блит в `EndDraw`, flip-модель презентует асинхронно; числа — CPU-стоимость кадра, не vsync.

**Проверка.** Сборка чистая (кроме известных C4028 в ubench.h), `test.bat full` 52/52; ранее в этом же цикле — 69/69 render-тестов на D3D.

**Осталось.** Пункт Settings для выбора рендерера (с пометкой про перезапуск; место в раскладке Application-страницы ограничено), ручная приёмка эмодзи (🚀, ❤️, флаг, ZWJ) и клипа, при желании — проверка потери устройства сбросом драйвера. До приёмки действует `renderer=d2d` как аварийный переключатель.

## 2026-11-19 — M8: живая приёмка emoji и фикс диспетча слоёв

**Приёмка.** Запуск Debug из корня с тестовым файлом (🚀, ❤️ с VS16, 🇯🇵, ZWJ-семейство, табы, ASCII): все emoji цветные, каждая занимает 2 клетки, клип по кластеру не даёт наездов, Maximize/`ResizeBuffers` переживается (после ресайза картинка та же), лог `render: target=d3d`, `font slot 3: 'Segoe UI Emoji'`, `color: color glyph layers drawn`; приложение закрыто по PID, `flo exit: 0`. ZWJ-семейство рисуется цветными компонентами (per-component cluster-политика), RI-флаг — двумя RI-глифами, лигатуры флага нет (так же и в монохроме — не регресс).

**Найдено и исправлено.** Первый показ был монохромным при работающем `color:`-логе: `DWRITE_GLYPH_IMAGE_FORMATS` — битовые флаги, и COLR-слой приходит как `TRUETYPE|COLR` (0x5), а `switch` по одиночным значениям уводил его в `default` → контур ink. Диспетч переписан на битовые проверки: bitmap-набор (PNG/JPEG/TIFF/PREMULTIPLIED) → `DrawColorBitmapGlyphRun`; чистый SVG → контур (нужен DeviceContext6); иначе — `DrawGlyphRun` кистью из `runColor` (paletteIndex 0xFFFF — ink). Разовый отладочный лог формата слоя снят, однократный `color: color glyph layers drawn` оставлен.

**Проверка.** Сборка чистая, `test.bat full` 52/52. Остались пункт Settings для `renderer` и проверка потери устройства (сброс драйвера).

## 2026-11-19 — M8: цветные keycap и VS16

**Вопрос.** Должен ли keycap в foo3 (строка 9) стать лучше после цветного бэкенда? Ответ: нет, не стал — слот шрифта выбирался по первому кодпоинту кластера, а у `1️⃣`/`#️⃣`/`*️⃣` база — ASCII, поэтому кластер шёл в base-шрифт и флаг `color` не ставился; цветной путь не включался. То же у `©️` (U+00A9 + VS16).

**Правка.** `cluster_font_slot` принимает рендерер: на цели с `color_glyphs` он смотрит на следующий кодпоинт кластера, и `FE0F` (VS16) или `20E3` (enclosing keycap) уводят кластер в `FONT_EMOJI` (Segoe UI Emoji). На монохромной цели правило выключено, чтобы обещанная неизменность HwndRT-картинки сохранилась. Тест `render.stress_noncanonical_sequences` теперь терпим к двум шейпингам keycap-кластера (base-фолбэк даёт «цифра + плашка», emoji-слот — один глиф; оба в тех же 2 клетках).

**Проверка.** Живой запуск `assets/foo3.txt`: keycap-строка (`1️⃣ 2️⃣ 3️⃣ #️⃣ *️⃣`) цветная, `©️` в `vs:` тоже; сетка 2 клетки и клип в порядке; лог `target=d3d` + `color: ...`; закрытие по PID, `flo exit: 0`. Render-набор 69/69 на D2D и на D3D (`BRED4_RENDERER=d3d`), `test.bat full` 52/52, `gate.bat` perf 3/3.

**Осталось.** Пункт Settings для `renderer`, проверка потери устройства; лигатура RI-флагов — отдельная задача (шейпинг, не цвет).

## 2026-11-19 — Флаги emoji: ограничение Windows, решение не вендорить

**Вопрос.** Можно ли сделать RI-флаги (`🇯🇵`, `🇷🇺`, …) после включения цветного бэкенда? Проверено зондом DWrite: `CreateTextAnalyzer::GetGlyphs` для RI-пары даёт 2 глифа у `Segoe UI Emoji` (282, 288), `Segoe UI Symbol` и `Segoe UI`; перебор всех 231 семейства системной коллекции — **0 лигатирующих**. То есть флага-глифа в системных шрифтах Windows нет, это не потеря в нашем рендерере: Windows рисует флаги буквами RI.

**Решение.** Автор 19.11: собственный шрифт не вендорить, оставить RI-буквы. Флаги возможны только с приватным font collection и вендоренным шрифтом — Twemoji Mozilla (COLR, ~2 МБ, CC-BY 4.0; наши COLR-слои уже работают) или Noto Color Emoji (CBDT, ~10 МБ, OFL; bitmap-путь). Это отдельный этап с лицензией, загрузкой файла из `assets/` и правкой `brd_dw_create_text_format` под кастомную коллекцию; до решения — backlog.

**Записано.** `docs/notes/plan_m8_d3d_2026-11-19.md` (раздел флагов), `docs/PLAN.md` (M8), `memo/facts-windows.md` (результаты зонда и решение). Код не менялся; гейт и наборы остаются на предыдущем зелёном состоянии.

## 2026-11-19 — M8: центрирование цветных кластеров (косметика)

**Задача.** У лигатящихся ZWJ-цепочек (`🏳️‍🌈`, `👩‍🤝‍👨`) сетка резервирует клетки по компонентам, а шрифт рисует один-два глифа — в широком слоте оставалось пустое место. Решено (автор 19.11) не вендорить шрифт и не менять политику ширины ядра, а сделать косметику в рендерере.

**Правка.** Для цветного кластера `draw_color_cluster` получает прогон с **естественными** advances/offsets (для piece-кластеров — по-прежнему перекоординированный); если суммарная ширина прогона меньше слота, origin сдвигается на `(slot − run)/2` — лигатура встаёт по центру резерва. Клип остаётся прямоугольником кластера, сетка и core не менялись; монохромный путь не затронут. Естественная ширина прогона при `advances == NULL` считается по design-метрикам глифов.

**Проверка.** Сборка чистая; render-набор 69/69 на D2D и D3D, `test.bat full` 52/52, `gate.bat` perf 3/3. Живой запуск `assets/foo3.txt`: радужный флаг сместился к центру своего резерва, семейство из четырёх (4 глифа, ширина ≈ слот) осталось на месте, keycap/флаг не двигаются; закрытие по PID, `flo exit: 0`.

**Осталось.** Пункт Settings для `renderer`, проверка потери устройства; флаги — только с вендоренным шрифтом (отдельный этап).

## 2026-11-19 — Handoff M8 и синхронизация ARCHITECTURE

**Handoff.** `docs/notes/handoff_m8_d3d_2026-11-19.md` — состояние этапа M8: цель-объект `BrdRenderTarget` (Hwnd/Wic/D3D), выбор бэкенда (`brd_render_set_backend`, default D2D, приложение — Auto из `renderer`), создание D3D11+DXGI flip+DC4 только через runtime QI, Win10-заголовки в одном TU, цветные глифы (FONT_EMOJI, битовый диспатч форматов, COLR/bitmap/SVG, клип, естественные advances + центрирование), потеря устройства и resize, PNG остаётся WIC-монохромным. Зафиксированы ловушки: форматы-биты (`TRUETYPE|COLR` = 0x5), per-target fallback допустим только при per-component ширине ядра, ZWJ-лигатуры зависят от цепочки (family4=4 глифа, rainbow=1), флаги RI не лигатит ни один системный шрифт (231 семейство), A/B-числа скрытого окна искажают HwndRT.

**ARCHITECTURE.** §1 (C++-обёртки, реализованные бэкенды, Win10-заголовки только в TU рендера) и §6 (заголовок, Win7/цветные emoji, потеря устройства, `BrdRenderTarget` как объект, D3D- и цветной абзацы) приведены в соответствие с кодом: M8 больше не «будущее», описаны flip-свопчейн, QI-детект, цветной путь и центрирование.

**Состояние.** `test.bat full` 52/52, render 69/69 на D2D и D3D, `gate.bat` perf 3/3, дерево чистое. Остаток M8: пункт Settings для `renderer`, реальная проверка потери устройства, A/B на видимом окне/Release, Win7-VM и Win10-стенд, решение по флагам (свой шрифт).
## 2026-11-19 — Ре-дизайн диалога Settings: табы + пункт Renderer

**Задача.** Остаток M8 (пункт Settings для `renderer`) + backlog «Settings dialog UI» (список секций слишком широк для двух пунктов, «Current type: …» обрезается, ≤5 опций на вкладку). Сначала HTML-мокап (`temp/settings_redesign/settings-tabs-mockup.html`, палитра тёмной — фактические win_chrome/k_dark, рендер проверен скриншотами в обеих темах на всех вкладках); автор утвердил таб-стрип сверху и внёс два уточнения: Font size → Editor, тип и язык — в имя вкладки.

**Правки.** `res/bred4.rc`: в `IDD_SETTINGS` listbox + etched-frame заменены на SysTabControl32 (`IDC_SETTINGS_TABS`, 7,7,346,240); страницы переведены на 340×210: General (`IDD_SETTINGS_APP`: reload-блок, system file dialogs, Theme, Renderer-радио + hint), новый `IDD_SETTINGS_EDITOR` (4 чекбокса + Font size), Current type перепакован компактнее (hint первой строкой, шапки-типа нет, группы ужаты под высоту дисплея таба). `res/dlg_ids.h`: +2165–2168 (таб, renderer-радио), −2121/2122/2151. `win_dlg_settings.{h,c}`: `WinSettingsPage` — APP/EDITOR/TYPE (2→3), страницы создаются все три и ставятся по `TabCtrl_AdjustRect`; вкладки вставляются `TCM_INSERTITEMW` (третья — «Current type: %ls»), выбор `TCM_SETCURSEL` + `TCN_SELCHANGE` (WM_NOTIFY); collect/fill по enum-индексам; renderer-радио ↔ `WinSettings.renderer` (apply только persist — смена после перезапуска). `win_main.c`: `settings_flow(WIN_SETTINGS_PAGE_APP/WIN_SETTINGS_PAGE_TYPE)` вместо 0/1.

**Проверка.** `build.bat Debug` чисто (/WX); `test.bat fast` 51/51, `test.bat full` 52/52, `gate.bat` — Debug+perf 3/3. UI-тестов шаблона нет: тесты настроек используют только indent-шов с синтетическими контролов; живая приёмка (светлая/тёмная, вкладки, Apply/OK, перезапуск со сменой renderer) — за автором.

**Факты и план.** `memo/facts-windows.md`: «Settings → Application» актуализировано в General (2 места), пункт renderer отмечен сделанным, добавлен факт «Диалог Settings: табы (19.11)». `docs/PLAN.md`: backlog «Settings dialog UI» помечен СДЕЛАНО (иначе: табы), в M8 добавлен абзац «Пункт Settings — СДЕЛАНО 2026-11-19».
## 2026-11-19 — Приёмка диалога Settings (CUA, автор разрешил запуск)

**Метод.** Запуск Debug `bred4.exe` по явному разрешению автора, проверка через Computer Use (AX-дерево модального `#32770` читается полностью; скриншоты под модальным блокером недоступны — главное окно снималось после закрытия диалога).

**Проверено.** Alt+Enter открывает Settings на вкладке Current type, подпись вкладки динамическая («Current type: .txt (default) @ Plain Text»); три вкладки на месте; стрелки Left/Right на табе переключают вкладки и шлют TCN_SELCHANGE (UIA-клик по табу ставит только фокус — записано в факты CUA). Контент General (reload, system dialogs, Theme, Renderer-радио + hint), Editor (4 чекбокса + Font size = 16 из persisted), Current type (группы, disabled lang combo при Auto) соответствует мокапу. Смена Direct2D + Dark активирует Apply; Apply применил тему live (скриншот главного окна — полностью тёмный chrome) и persist в `%LOCALAPPDATA%\Bred4\settings.ini` (`theme=dark`, `renderer=d2d`). Перезапуск после d2d — `render: target=d2d`; возврат Auto/Auto через диалог и перезапуск — `render: target=d3d`. Три штатных закрытия taskkill по PID — `flo exit: 0` каждый раз. Настройки возвращены в исходные (auto/auto).
## 2026-11-19 — Windows: multi-owner пиннинг tier-A и гейт скрытой панели

**Контекст.** mac-коммит `8f54428` (multi-owner pinning: core `brd_lex_pin_rows_for`/`brd_lex_pin_clear` + mac per-panel owner) оставил Windows-часть — записка `docs/notes/split_tier_a_pinning_2026-11-19.md` §4/§8: обе панели делят один `BrdDoc`, каждая пиннит свой viewport через legacy owner 0 → последний тик перетирает пин соседа; скрытая при unsplit панель (`SW_HIDE`, документ и таймеры остаются) продолжает тикать, пиннить off-screen viewport и жечь VM.

**Правки** (`win_edit_input.c`). Все три вызова пиннинга (`lex_prime` ×2, `lex_step`) → `brd_lex_pin_rows_for(doc, (uintptr_t)st->pane, …)`: панель 0 = owner 0 (= legacy), панель 1 = owner 1; `st->pane` (ранее «индекс для лога») стал owner-ключом. Гейт в `scan_step_timer`: не-headless панель с `!IsWindowVisible(self)` снимает пин (`brd_lex_pin_clear`), глушит `TIMER_SCAN`, return — ни lex/diag/max/wrap-работы (pane 0 всегда видим и один несёт doc-глобальную работу). Новый `WM_SHOWWINDOW` в `edit_proc`: скрытие — немедленно снять пин и заглушить таймер (не дожидаясь тика), показ — `scan_timer_sync` перезапускает. Гейт обходит headless (hermetic-тесты со скрытыми родителями не изменились). Preview-панель проходит тот же путь (её early-switch не перехватывает WM_SHOWWINDOW); preview держит отдельный doc, пересечений owner'ов нет.

**Проверка.** Сборка чистая (/WX); `test.bat full` 52/52; `gate.bat` — Debug + perf 3/3. Платформенного теста на два одновременных пина нет — механизм покрыт core-тестами `pin_two_ranges_protect_both`/`pin_clear_restores_eviction`; проводка owner'ов гоняется всей split-батареей. Статус в записке §8 обновлён (Windows — сделано 19.11).

**Осталось.** Живая приёмка split/unsplit с активным сканом (мигание tier-B в непиненной панели должно уйти) — за автором или CUA по разрешению.
## 2026-11-19 — Приёмка split-пиннинга (CUA, автор разрешил запуск)

**Сценарий.** Debug-запуск с `assets/bench/sample.cpp` (3424 строки C++), split по Ctrl+/ не прошёл через CUA (OEM-клавиша `slash` не доходит до акселератора — проверены `ctrl+slash` и `ctrl+/`; по логу toggle не сработал), путь через меню: F10 → Right×3 → Down → мнемоника `s` — работает в обе стороны (`split: 1 (pane 1)` … `split: 0 (pane 0)`).

**Проверено.** Split: две панели, обе с точной tier-A подсветкой (ключевые слова/строки/комментарии); панели разнесены скроллом (верх — строки 1–9, низ — 3414–3425), каретка нижней Ln 3425 — верхняя осталась точной, а «прыжков» подсветки в ней нет (до фикса нижняя панель перетирала пин верхней через owner 0). Unsplit: вид активной панели передан оставшейся (конец файла, подсветка точная), скрытая панель не оставила артефактов. Закрытие по PID — `flo exit: 0`. Нюанс CUA дописан в факты: OEM-акселераторы (`Ctrl+/`) через CUA keypress не доходят, меню-путь с мнемоникой — рабочий обход.
## 2026-11-20 — M8 закрытие: Release-гейт и Release A/B

**Гейты.** По явному указанию автора: `gate.bat release` — Release-сборка агрегата чистая под /WX, `test.bat full Release` 52/52, perf 3/3 (повторено трижды `--repeat until-pass:3`). Асан-прогон не входил в этот гейт.

**A/B на Release** (perf-тесты `ctest -L perf -V`, `BRED4_RENDERER=d2d/d3d`, то же скрытое окно; методика та же, что в Debug-замере 19.11): h_scroll sweep median 16.66 → 9.48 мс (worst 17.36 → 13.36); wrap v_scroll jumps median 16.66 → 1.77 (worst 17.41 → 2.27); row-end caret в установившемся режиме 16.6–16.75 → 0.31 (первый кадр 16.56 → 0.98); range-edit median 16.72 → 1.02; two-pane keystroke worst 33.09 → 16.78; thumb-drag worst 8.51 → 9.16 (паритет в шуме); thumb COLD 1M 38.35 → 34.43; wrap cold frame 108.07 → 101.11. В Release d2d-кадры упёрлись в floor ~16.6 мс (throttling DWM) — CPU-стоимость HwndRT-кадра ниже floor в этом прогоне не видна; d3d везде под floor, кроме паритетных thumb-drag/cold. Вывод Debug-замера подтверждён на Release: flip-модель дешевле и без GDI-блита в EndDraw.

**Импорт-аудит Release** (`dumpbin /imports` по `build/Release/bred4.exe`): COMCTL32/d2d1/DWrite/d3d11/SHELL32/COMDLG32/UxTheme/ole32/dwmapi/GDI32/SHLWAPI/USER32/KERNEL32/ADVAPI32 + CRT — dxgi.dll нет, Win10-only статических импортов нет; `D3D11CreateDevice` есть на Win7. Чисто, как в Debug-аудите 19.11.

**Статус M8.** Остаток этапа: A/B на видимом окне (опционально — Release-числа сняты), Win7-VM/Win10-стенд, реальная проверка потери устройства; флаги RI — решение «не вендорить» зафиксировано. Пункт Settings — сделан 19.11 (таб-редизайн).
## 2026-11-20 — Serena line_ending: зеркальный фикс Windows

**Контекст.** mac-коммит `8df4f86`: правки серены переворачивали CRLF-файлы в LF (native на mac), в gitignored `.serena/project.yml` выставлен `line_ending: crlf`. Windows-зеркало: native здесь = CRLF, серена перевернула бы LF-файлы репо.

**Сделано.** Карта EOL репо снята: CRLF — код/res/docs/CMakeLists/facts-windows; LF — memo.md, memo/log-*.md, facts-common.md, AGENTS.md, README.md. `.serena/project.yml` (gitignored, локальный на машину): `line_ending:` пустой → зафиксирован `crlf` явно (защита от дрейфа глобального конфига; настройка действует с новой сессии серены). Аудит серенных правок 19–20.11 (facts-windows, PLAN, bred4.rc): окончания сохранились, урона нет. Практика записана в `facts-common.md` («EOL репо и Serena»): LF-файлы сереной не править (Edit/Write сохраняют как в файле), после сомнительных правок `git diff --numstat`, возврат unix2dos/perl; отдельный инцидент — `sed -i` переворачивает CRLF→LF (win_main.c 19.11), после sed проверять и чинить unix2dos. Попутно sed при правке project.yml сам перевернул его в LF — поймано и возвращено unix2dos (наглядная демонстрация ловушки).
## 2026-11-20 — Кап меню Syntax: 32 → 64 слота (mac добавила языки)

**Контекст.** mac-пул `f22a3fc` (Diff/Git/Docker/Makefile, A+B) довёл языки до 32 = весь блок `IDM_VIEW_SYNTAX_FIRST..+31`; mac-хендофф `b2e08d4` §4 пометил: следующее добавление языка требует расширения капа на Windows («согласовать»). Диспетчер команд молча игнорирует id вне диапазона — новый язык получил бы мёртвый пункт меню (а menu checks и подсветка галочки не находили бы его).

**Правки.** `win_main_internal.h`: `IDM_VIEW_SYNTAX_LAST = FIRST + 63` (530..593; 594..599 — запас до `IDM_EDIT_UNDO=600`), плюс `_Static_assert(BRD_LANG_COUNT - 1 <= кап)` рядом с enum — при переполнении сборка падает сама, без ручного слежения за инвариантом «BrdLang только дополняется в конец». Диспетчер и menu fill/checks диапазонные — правки не требуют. Проверено: язык 32 (`Make`) маппится в 561=старый LAST, свободные слоты 562+ для будущих языков.

**Проверка.** Сборка чистая (известные C4028 vendored ubench.h вне /WX), `test.bat fast` 51/51. Инвариант в `handoff_mac_m9_12_2026-11-20.md` §4 обновлён: кап 64, языки добавлять свободно до 64.
## 2026-11-20 — scratch_fit: шринк на путях без scratch (нашёл Windows-only тест mac)

**Контекст.** Пул mac `352b35a` (scratch_fit: рост с резервом гэпа + ленивое сжатие с гистерезисом 64 КБ) добавил heap-тест `ScratchShrinkReturnsHeapToBaseline` (`test_brd_doc.c`, `#ifdef _DEBUG`, `_CrtMemDifference`) — упал на Windows full-прогоне после pull. Причина: `_DEBUG` определяется только MSVC — на mac тест не компилировался и никогда не гонялся.

**Пробел.** Ленивое сжатие вызывалось только на flatten-вызове `brd_doc_line_bytes`; чтение **неактивной** строки (указатель в file text) или **припаркованной** активной (gap в конце блока) идёт мимо scratch — мега-кап (~225 КБ на 200 КБ строку) оставался до закрытия документа. Это ровно тот сценарий, который пункт backlog обещал закрыть («не сжимается до закрытия документа»): открыл файл с мега-строкой, посмотрел, проскроллил — cap висит.

**Фикс** (`brd_doc.c`): `scratch_fit(doc, 0)` на путях чтения, не использующих scratch — неактивная строка, припаркованная активная (gap_end==capacity), пустая активная, !gap. Хот-кейс обguarded: cache-hit и flatten пути имеют собственный `scratch_fit(len)`; содержимое кэша переживает realloc, ключ кэша не трогается; гистерезис (шринк только при cap > 2·want+64 КБ) не даёт чанковать на повторных чтениях. OOM-инъекция: неуспешный шринк сохраняет старый блок — контракт «чтения не падают» не тронут.

**Проверка.** Целевой тест OK; `gate.bat` Debug 52/52 + perf 3/3. Записано: PLAN (дополнение к scratch-абзацу), handoff §4 (инвариант «heap-тесты _DEBUG — только Windows, core-память валидировать виндового прогоном»), facts-common («Heap-тесты _DEBUG»).
## 2026-11-20 — Этап памяти Windows: deriv-eviction + превью на отдельный пул

**Задача 1 — deriv-eviction (win32-подключение, коммит `bcb6f54`).** Ядро mac уже в дереве (`brd_doc_deriv_evict`, водяная марка 16384, margin 256, budget за вызов). Правки: `win_edit_view.c` — экспорт `win_edit_visible_band(HWND, BrdDoc**, int*, int*)`: полоса `[v_scroll, v_scroll+visible_rows-1]`, при wrap оба конца через `brd_wrap_visual_to_row` (шаблон `win_edit_get_view`), кламп `last` в документ; `win_edit.h` — декларация; `win_main.c` — `EVICT_TIMER 2` (id 1 занят split-таймером; у main_wnd_proc нет WM_TIMER — TIMERPROC-callback по образцу `split_resize_timer`), `evict_timer_proc`: до 2 полос с гейтом `IsWindow && IsWindowVisible`, один вызов `brd_doc_deriv_evict(doc, bands, n, 4096)`, evicted>0 → разреженный INFO `deriv evict: %d rows (live %u)` для приёмки; SetTimer в стартовом блоке (рядом DragAcceptFiles), KillTimer в `app_shutdown`. Попутно: python-скрипт правки оставил смешанные EOL — поймано по `file`, unix2dos, дифф вернулся к 42 строкам.

**Задача 2 — превью на отдельный пул (коммит `6a6fa72`, спека pool_preview_squeeze §3).** `win_dlg_open.c`: статик `g_pool` → `g_preview_pool`, создаётся `flo_pool_create(512, win_vmem_ops())` в `win_dlg_open_file` (до GetOpenFileNameW — empty_preview в INITDIALOG уже строит doc), на выходе диалога `preview_close` + `flo_pool_destroy` (wholesale вместо обсуждавшегося squeeze), параметр `pool` удалён из сигнатуры (`win_dlg_open.h`) и вызова (`win_main.c:595`). Использования внутри (:113 guard, :173/:198 build) механически переименованы; fit-guard не нужен — `brd_doc_from_file` отказывает до аллокаций, превью ограничено `BRD_DETECT_SLICE`.

**Проверка.** `build.bat Debug` чисто; `gate.bat` — Debug 52/52 + perf 3/3. Документы: PLAN (память-буллет: win32-подключение СДЕЛАНО; пул-абзац: превью СДЕЛАНО; backlog + живая приёмка отдельным пунктом), handoff §6.6 (СДЕЛАНО + приёмка отложена), pool_preview_squeeze §3 (СДЕЛАНО). **Живая GUI-приёмка — отложена отдельной следующей задачей** (решение автора): большой файл + split-скролл (лог `deriv evict`), перевью диалога, `flo exit: 0`.
## 2026-11-20 — Приёмка этапа памяти (CUA): deriv-eviction и превью-пул

**Deriv-eviction (пройдена).** Debug-запуск с `temp/big_sample.cpp` (3.6 млн строк, 81 МБ, tier-A C++), split через меню, прокрутка нижней панели PageDown ~19 тыс. строк (CUA pressKey-пачками — канал медленный, ~0.45 с/нажатие). В `bred4_dbg.log` **98 строк** `deriv evict: N rows (live 16384)` с ровным 1-Гц интервалом (…13.043 → 14.044 → 15.045…), `live` держится ровно на водяной марке — таймер win_main вызывает эвикцию, ядро отдаёт бюджет 4096 и хранит полосы ±256. Прыжки Ctrl+Home (строка 1) и Ctrl+End (строка 3 600 006) после эвикции — подсветка точная (скриншоты), tier-A восстанавливается.

**Превью-пул (пройдена).** Ctrl+O в том же сеансе: 5 перевью подряд (AXSelect по строкам списка → rebuild каждые ~400 мс: wrap_counts.out → vsplit.out → vbase.out → validate_split.out → test_out.txt) — в логе 5 строк `open-dlg: preview …` без ошибок; Cancel; закрытие по PID — `flo exit: 0 live blocks, 0 bytes` (exit-аудит ловил бы утечку пула).

**CUA-факты (дополнение к Computer Use в facts-windows):** key `repeat` душится (~12 доставленных из 100), `holdSeconds` не генерирует автоповтор ОС, wheel-скролл и координатный drag не попадают в bred4 (drag уходит как выделение в текст — координатный offset), AXPress на кнопки scrollbar не работает; надёжные каналы — pressKey (~0.45 с/нажатие), AXSelect/AXPress на элементах диалогов, меню по F10+мнемонике.
## 2026-11-23 — T5.2 win32 W0: EditState переведён на BrdEditState

**Задача.** Mac-линия 23.11 закрыла T5.2a (core-API: scroll/view-entry, mouse/block/drag, env-сеттеры, find/reload) и оставила план `docs/notes/plan_t5_2_win32_2026-11-23.md`: Windows-линия мигрирует `win_edit_*` (≈10.3 тыс. строк) на `BrdEditState` срезами W0–W8. W0 — оболочка: состояние, init/close, set_doc, focus/brackets, поведение не меняется.

**Правки** (коммит `4a37da1`). `win_edit_internal.h`: `EditState` получил `BrdEditState core` (include `core/brd_edit_state.h`); удалены `view`, `wrap_layout`, `goal_cell/goal_width`, `anchor_*`, `banchor_*`, `wrap_scan_idle/wrap_doc_id/wrap_anchor*`, `ReloadAnchorState reload_src`, `find_hit*`, `brk_*`-ключи, `highlight_brackets`, `has_focus`. Механический ренейм по 7 `win_edit*.c` — 664 обращения (`st->`/`s->`/`d->`); `reload_src.X` → `core.reload_X`; `BrdView.brk_*` не трогали (уже в core.view). `WM_NCCREATE` — `brd_edit_state_init(&st->core, NULL, NULL)`; `WM_NCDESTROY` — `brd_edit_state_close` вместо `brd_wrap_destroy`; `win_edit_set_doc` — `brd_edit_swap_doc` с `BrdEditViewport{visible_rows, visible_cells-1}` плюс прежние платформенные сбросы (lex, drag-були, autoscroll, wheel, таймеры); `wrap_ensure_layout` заимствует `brd_edit_wrap()` (ленивого `brd_wrap_create` больше нет); focus-handlers — `brd_edit_set_focus`, brackets-setting — `brd_edit_set_highlight_brackets`; копия reload-анкора в `copy_view` и compound-literal в `restore_reload_anchor` разложены по полям.

**Ловушка.** Core init ставит `focused`/`brackets_enabled` = true (дефолты нужны tty), а win исторически полагается на calloc-нули и поднимает флаги из `WM_SETFOCUS`/prefs. Без явного гашения сразу после init `win_edit_set_highlight_brackets(true)` и `WM_SETFOCUS` становились no-op — упали `Edit.BracketHighlightFollowsCaret`, `Edit.BracketHighlightHiddenWithoutFocus`, `Edit.SplitKeyboardFocusRevealsPulledCaret`. Фикс — два core-сеттера после `brd_edit_state_init`.

**Ширина wrap.** Конвенция core-viewport — `cells = floor+1` (reveal/scroll), а win `wrap_width_cells` — floor. Для `swap_doc` передаётся `visible_cells-1`, чтобы layout сохранил прежние переносы; в W0 другие core-пути скролла не задействованы.

**Проверка.** `build.bat Debug` чисто (`/WX`, только известные C4028 в vendored ubench.h); `gate.bat` — 53/53 + perf 3/3; `test_edit_win32` 330/330, `test_edit_matrix_win32` 225/225. Дифф 612/671 строк, EOL сохранены (CRLF). План обновлён статусом W0; следующий срез — W1 (правка/undo, `brd_edit_codepoint/enter/tab/cmd`).
## 2026-11-23 — T5.2 win32 W1: правка и undo на BrdEditState

**Ритм.** Срез сделан по схеме «план → аудит → реализация»: план `docs/notes/plan_t5_2_win32_w1_2026-11-23.md`, независимый аудит по коду `docs/notes/audit_plan_t5_2_win32_w1_2026-11-23.md`, затем код.

**Правки** (коммит `322a8a8`). `win_edit_edit.c` сократился с 2172 до 1086 строк: удалены `type_cp/type_enter/handle_tab`, tab/indent/convert/trim, `backspace/delete_fwd/delete_word/delete_line`, `undo_redo`+`NoteChain`, `exec_find_escape/error`, `applied_group_ei`, `caret_line_len`, win-декодеры sel-snap, `kill_seal`. Остались env-хуки, `edit_exec`-диспетчер, hotkey-таблица, find/replace, `EditTxn` (нужен clipboard до W4), `delete_selection`/`after_edit`/`notify_doc_*`/`range_ei*` (clipboard+replace). Вход: `win_edit_state_init` в `WM_NCCREATE` (env: on_caret = blink/seal-timer/scrollbar/scan/invalidate/`BRED4WM_CARET`, on_doc_note = invalidate+`BRED4WM_DOC_CHANGED`), core-вызовы из `edit_char_input` и `win_edit_debug_tab`. Диспетчер: delete/undo/outdent/convert/trim/overwrite/next-prev-undecodable-error → `brd_edit_cmd`; BLOCK разбирает core; false мутирующих команд — ERROR-лог, undo/redo — DEBUG/ERROR по `brd_doc_can_*`, NEXT/PREV — тосты (только при живом doc). Seal: `TIMER_UNDO_SEAL` = `brd_edit_tick` + прямой `brd_doc_undo_seal` (win-пути find/replace/block/clipboard не arm'ят core-seal), `restart_seal_timer` экспортирован и зовётся из on_caret при `core.seal_armed`. `win_edit_viewport` — reveal-конвенция (`cells=floor+1`); ширина wrap-layout не трогается (floor, `visible_cells-1`).

**P1 аудита — sel-snap кодек.** Core хранит снапшот выбора явным LE-кодеком (`data[0]` bit0 has_sel/bit1 is_block, `data[1]` affinity, 11 int32 с offset 4), win писал `memcpy(WinSelSnap)` (is_block в [1], affinity в [48]). После перевода undo на core BLOCK-снапшоты от clipboard/block/replace декодировались как STREAM — падали `BlockCutCopiesDeletesAndRestoresBlockOnUndo`, `BlockPaste*`, monkey_block. `snap_encode` переписан на core-layout; win-декодеры удалены как мёртвые.

**Пробел core.** `es_backspace`/`es_delete_fwd` не перешагивали визуальный конец строки под wrap: порт потерял win-fallback `renderer col_step → brd_doc_col_step`, поэтому Delete на row end с END-affinity не удалял CJK-кластер (падал `Edit.WrapDeleteAtRowEndRemovesWholeCluster`). Fallback возвращён в обе функции core; `test_edit_state` 156/156 после правки.

**Проверка.** Debug `/WX` чисто; `test_edit_win32` 330/330, `test_edit_matrix_win32` 225/225, `test_edit_state` 156/156, `test_monkey_win32`/`test_monkey_split_win32`/`test_monkey_block_win32`/`test_find_win32` зелёные; `gate.bat` — 53/53 + perf 3/3. Дифф: 137 вставок / 1282 удаления, EOL сохранены. Следующий срез — W2 (движение, `win_edit_move.c` → `brd_edit_move`).
## 2026-11-23 — T5.2 win32 W2: движение на BrdEditState

**Ритм.** План `docs/notes/plan_t5_2_win32_w2_2026-11-23.md`, аудит по коду `docs/notes/audit_plan_t5_2_win32_w2_2026-11-23.md` (P1 нет; два P2 — perf-оракул и non-wrap PAGE — внесены), затем код.

**Правки** (коммит `274ed4c`). `edit_exec` свёл 14 движений, 4 BLOCK-команды и SELECT_ALL/CLEAR_SELECTION в одну метку-группу → `edit_move_cmd` → `brd_edit_move` (маппинг `edit_move_of`; `false` не логируется — легальный no-op BLOCK-под-wrap/без doc). `win_edit_move.c` удалён целиком (465 строк), запись из CMake убрана; `line_len_of` переехал в `win_edit_view.c` (им пользуются drag/word-click в input.c), мёртвые `goal_sync_layout` и `win_block_collapse_to_cell` удалены; `win_edit_internal.h` вычищен (`word_move`/`exec_move`/`exec_block_move`), комментарии core-модуля больше не ссылаются на удалённый файл, `ARCHITECTURE.md` обновлён. Мёртвый `len` в word-drag (`win_edit_input.c:233`) убран.

**Новый тест.** `Edit.PageDownMovesViewportRows` — non-wrap PAGE_DOWN/PAGE_UP на 200-строчном документе: каретка уходит ровно на `visible_rows` и возвращается в 0; закрывает дыру, что hotkey-таблица сравнивает hotkey с тем же `edit_exec` и не ловит неверный маппинг PAGE.

**Проверка.** Debug `/WX` чисто; `test_edit_win32` 331/331, `test_edit_matrix_win32` 225/225, `test_edit_state` 156/156, `test_monkey_win32`/`test_monkey_split_win32`/`test_monkey_block_win32`/`test_find_win32` зелёные; strict `test_edit_win32_perf` (`Edit.Mega*`, `BRED4_STRICT_TIMING=1`) прогнан явно — зелёный; `gate.bat` 53/53 + perf 3/3. Следующий срез — W3 (view/scroll/wrap/focus).
## 2026-11-23 — T5.2 win32 W3a: scroll/reveal на BrdEditState

**Ритм.** W3 разбит на три под-среза (W3a scroll/reveal, W3b wrap ownership, W3c caret/goal/brackets), потому что один срез затронул бы ~1300 строк view.c и все потребители. План — `docs/notes/plan_t5_2_win32_w3_2026-11-23.md`, аудит по коду — `docs/notes/audit_plan_t5_2_win32_w3_2026-11-23.md`.

**Правки** (коммит `a9a8c93`). `max_scroll_v/h`, `clamp_scroll`, `scroll_to_rows/cells`, `ensure_caret_visible`, `caret_in_viewport` стали тонкими обёртками над core (`brd_edit_max_scroll_*`, `clamp_scroll`, `scroll_to_*`, `ensure_caret_visible`, `caret_in_viewport`) с `win_edit_viewport`; win-математика (margin 3/4, anchor-нижняя граница, vspace caret_cell+1, wrap total) удалена — core её уже портировал. `clamp_scroll`/`ensure`/`caret_in_viewport` сохранили win-guard `!renderer`. Reveal-обёртка после core-вызова зовёт `scroll_changed` (update_scrollbar+Invalidate), только если скролл реально сдвинулся: core scroll'ит без уведомлений, а прежний reveal шёл через win `scroll_to_rows` с хвостом — иначе фокус/зум/Font size/tab-size оставили бы скроллбар со старым положением. Статические `caret_scroll_cell` и `ensure_caret_visible_impl` удалены (/WX C4505).

**Аудит W3 (итог).** W3a и W3c исполнимы; у W3b три P1, все внесены в план до реализации: (1) `wrap_anchor_clear`/`wrap_ensure_layout`/`wrap_measure_viewport` ещё зовутся из `win_edit_copy_view`/`win_edit_restore_view*` — в W3b copy/restore сначала переводятся на core, потом удаления; (2) `brd_edit_set_wrap` требует layout-vp `{rows, visible_cells-1}`, а его внутренние clamp/reveal — reveal-vp `{rows, visible_cells}` → в платформенный хвост добавлены `clamp_scroll`+`ensure_caret_visible`; (3) `brd_edit_scan_step` делает и max-cells шаг, и wrap — нельзя оставлять win max-блок: весь `scan_step_timer` делегируется core с гейтом `(max_scan_active || wrap_scan_pending)` и публикацией `BRED4WM_SCAN_PUBLISHED` по переходу max true→false. Для W3c безопасны две новые публичные обёртки: `brd_edit_goal_sync` и `brd_edit_refresh_brackets`; `caret_changed` после перевода click-путей удаляется.

**Проверка.** Debug `/WX` чисто; `test_edit_win32` 331/331, `test_edit_matrix_win32` 225/225, strict `test_edit_win32_perf` зелёный; `gate.bat` 53/53 + perf 3/3.

**Остаток.** W3b (wrap ownership: set_wrap/wrap_sync/wrap_note/scan + port copy/restore на core + тест `WrapScanTimerFollowsPending`) и W3c (set_caret/finish/goal/drop_block/bracket_refresh/vspace-setter). Планы и P1 уже зафиксированы в аудите — следующий шаг начинать с W3b.
## 2026-11-23 — Handoff T5.2 win32: W0–W3a, следующий W3b

**Документ.** `docs/notes/handoff_t5_2_win32_2026-11-23.md` — снапшот Windows-линии: что сделано в W0/W1/W2/W3a, инварианты и ловушки (core-дефолты focus/brackets, две viewport-конвенции, единый sel-snap layout, seal через tick+прямой seal, легальный false у движения, fallback `col_step` в delete, scan ownership), состояние тестов (edit 331/331, matrix 225, state 156, gate 53/53 + perf 3/3), остаток W3b/W3c с тремя P1 из аудита и W4–W8, карта файлов, команды проверки (ctest брать из VS) и git-состояние. Handoff создан по просьбе автора как точка входа для следующей сессии; код не менялся.
