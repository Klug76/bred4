# COM в bred4: C++-мост вместо MIDL/C

**Контекст.** Замечание знакомого программиста: «C++ wrapper для COM-объектов в программе выглядит как диссонанс; заголовки для COM получают через MIDL из IDL, в том числе для чистого C; для любого зарегистрированного COM-объекта можно выдернуть IDL и сгенерировать `.h`». Ниже — разбор применительно к проекту. Архитектура не меняется, это пояснение к уже принятому решению.

**Короткий ответ.** Для classic COM с IDL (shell, WIC) замечание верно, и MIDL там даже запускать не нужно — Microsoft уже положил в SDK C-совместимые заголовки. Для Direct2D/DirectWrite, на которых стоит рендер, IDL не существует: SDK не поставляет `d2d1.idl`/`dwrite.idl`; `dwrite.h` вообще не компилируется как C, а `d2d1.h` в C-режиме даёт только forward declarations без vtbl. WinRT-печать из C не пишется. Поэтому C++ в проекте — не «обёртка над COM», а граница C-API; по форме она совпадает с тем, что MIDL выдаёт потребителю.

## 1. Что в проекте называется «C++ wrapper»

- `src/platform/win32/d2d_com/win_d2d_wrap.h` — C-заголовок: forward-declared `struct ID2D1Factory;`, typedef'ы, `extern "C"`, HRESULT-функции, непрозрачные `BrdRenderTarget`/`BrdTextLayout`. Потребители — обычные C-файлы (`win_edit_renderer_d2d.c`, `win_main.c`); ни один SDK-тип в C-код не протекает.
- `win_d2d_wrap.cpp` — единственный TU, включающий `d2d1*.h`/`dwrite*.h`/`d3d11.h`/`dxgi1_2.h`. Внутри — C++ (`__uuidof`, `std::vector`, `std::mutex`, `try/catch`), наружу — только C-функции.
- `GridGlyphRenderer : IDWriteTextRenderer` — не обёртка, а реализация COM-интерфейса; раскладку vtable генерирует компилятор.
- Остальные C++-файлы — тоже платформенные швы: `win_d2d_print.cpp` (print machine), `win_print.cpp` (WinRT print UI + WRL), `win_dlg_system.cpp` (`IFileOpenDialog`/`IFileSaveDialog` и sinks), `win_dark.cpp` (Darkmodelib).
- Масштаб: по `.c`/`.cpp` в `src` — ~340k строк C и ~6.3k строк C++ (~1.8%). CMake: `project(... LANGUAGES C CXX)`, C++17.

По форме C-API моста — те же «непрозрачный указатель + функции + HRESULT», что даёт MIDL-заголовок потребителю. Разница только в реализации за швом.

## 2. Проверка тезисов

### 2.1 COM — это C ABI, MIDL генерирует C-заголовки

Верно. Но MIDL нужен, когда есть IDL. Для своих интерфейсов (свой COM-сервер, плагины, автоматизация) MIDL — стандарт: из IDL получаются и клиентский `.h`, и прокси/стаб. В bred4 своих COM-интерфейсов нет — потребляются системные.

### 2.2 «Для любого зарегистрированного COM-объекта можно выдернуть IDL»

Не для любого. Реестр хранит CLSID, путь к DLL и (если есть) путь к type library; IDL там не лежит. IDL можно восстановить из зарегистрированной TLB (OLE/COM Object Viewer и аналоги), но не из факта регистрации CLSID. У Direct2D/DirectWrite TLB нет и CLSID нет: фабрики создаются плоскими экспортами `D2D1CreateFactory`/`DWriteCreateFactory`, а не `CoCreateInstance`. Это не «зарегистрированные COM-объекты» в смысле `CoCreateInstance`.

### 2.3 Direct2D/DirectWrite: IDL в SDK отсутствует

- В Windows SDK 10.0.26100 есть `d3d11.idl`, `ShObjIdl_core.idl`, `wincodec.idl`; `d2d1.idl`/`dwrite.idl` нет.
- `dwrite.h` не компилируется как C: `cl /TC` даёт `error C2059: syntax error: ':'` на каждом `interface ... : public IUnknown` (начиная со строки 675).
- `d2d1.h` как C компилируется, но при `D2D_USE_C_DEFINITIONS` (C-режим) интерфейсы только forward-declared; ни одного `*Vtbl` struct в файле нет — метод из C по SDK-заголовку не вызвать.

Следствие: MIDL-путь для D2D/DWrite = вручную написать IDL на сотни методов (`ID2D1Factory`/1/2/3, `IDWriteFactory`/1/2/3, `IDWriteTextRenderer` и т.д.) и руками поддерживать порядок слотов vtable. Ошибка в порядке не диагностируется компилятором и падает в рантайме. Компилятор против официального `.h` — защита именно от этого, а не «обёртка ради красоты».

### 2.4 Где MIDL-путь есть и не нужен

`wincodec.h` и `shobjidl_core.h` — MIDL-выход с C-веткой (`#if defined(__cplusplus) && !defined(CINTERFACE)` / `#else /* C style interface */`): есть `IWICImagingFactoryVtbl`, `IFileOpenDialogVtbl` и call-макросы. `wincodec.h` компилируется как C (`cl /TC` rc=0). То есть для shell/WIC MIDL уже выполнен Microsoft; достаточно include из C, запускать MIDL не требуется.

Почему в проекте там всё равно C++:

- `FileDialogSink`/`OpenDialogSink` реализуют `IFileDialogEvents` (7 методов + `IUnknown`): в C это ручной vtbl и `AddRef`/`Release` на каждый sink. Слой не исчезнет, а переедет в C.
- WIC используется в print machine (`ID2D1Device::CreatePrintControl`) и в диагностическом PNG; print machine всё равно C++ (`ID2D1PrintControl`, `std::mutex`, `std::vector`).
- Печать WinRT (`windows.graphics.printing.h`, `IPrintManagerInterop`) — C++-only: те же заголовки WinRT не имеют C-ветки (`#if defined(__cplusplus) && !defined(CINTERFACE)`, `#else` отсутствует). C++/WRL/`ComPtr`/`HString` — единственный вменяемый путь; MIDL тут неприменим (WinRT — `.winmd`/проекции, не classic COM IDL).

## 3. Почему C++ в шве оправдан

1. **Реализация COM-интерфейсов.** `IDWriteTextRenderer` (`GridGlyphRenderer`), `IFileDialogEvents` (два sink'а), WinRT `PrintDocumentSource` — класс и компилятор вместо ручной таблицы указателей.
2. **`__uuidof` для QI** на Win10-интерфейсы (`ID2D1DeviceContext4`, `IDWriteFactory4`); в C — явные IID-константы.
3. **`std::vector`/`std::mutex`/`thread_local`** для метрик кластеров и кэшей; в C — ручные массивы и `CRITICAL_SECTION`.
4. **`try/catch` на границе.** `bad_alloc` из `std::vector` не должен разворачиваться через C-кадры: `brd_dw_draw_grid_text` и `_recorded` обёрнуты.
5. **WRL `ComPtr`** в print-фронтенде.
6. **Изоляция Win10-заголовков.** Только TU моста собирается с `NTDDI_WIN10_RS2`, остальное — Win7-база `0x0601`. От языка не зависит, но требует, чтобы SDK-типы не протекали в C-код; это уже выполнено.

## 4. Цена переписывания на C

- Объём вырастет: vtbl-таблицы, refcount, IID-константы, ручные динамические массивы.
- Риск ошибок ABI/refcount выше, а компилятор такие ошибки не ловит.
- WinRT-печать всё равно останется C++ — «чистого C» не будет.
- CRT не меняется: тот же vcruntime/ucrt; в `ReleaseStatic` — статический. Дополнительной зависимости от C++ нет.
- Выгода — только «один язык в сборке», и она недостижима.

## 5. Когда MIDL был бы обязателен

Если бы проект определял свои COM-интерфейсы (плагины, автоматизация, внешний API): IDL + MIDL — правильный путь, заголовки и прокси/стабы генерируются. Сейчас таких интерфейсов нет, поэтому MIDL в сборке не нужен.

## 6. Итог

Замечание — корректная общая теория COM, но она про API, у которых есть IDL. У D2D/DWrite IDL нет; у WinRT другая модель. C++ в bred4 — не обёртка, а изолированный шов; C-поверхность уже MIDL-образная: непрозрачные handle'ы, функции, HRESULT. Оставляем как есть.

## Проверка (2026-12-18)

- `find "C:/Program Files (x86)/Windows Kits/10/Include/10.0.26100.0" -iname "*dwrite*" -o -iname "*d2d1*.idl"` — только `.h`, IDL для D2D/DWrite нет.
- `cl /TC probe_dw.c` (include `<dwrite.h>`) → rc=2, `C2059` на `:` (dwrite.h, строка 675).
- `cl /TC probe_d2d.c` (include `<d2d1.h>`) → rc=0, но в C-режиме файл содержит только forward declarations.
- `cl /TC probe_wic.c` (include `<wincodec.h>`) → rc=0; `rg "IWICImagingFactoryVtbl|IFileOpenDialogVtbl"` в SDK — структуры и call-макросы есть.
- `rg "Vtbl" d2d1.h` — 0 совпадений.
