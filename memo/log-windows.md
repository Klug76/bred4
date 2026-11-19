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
