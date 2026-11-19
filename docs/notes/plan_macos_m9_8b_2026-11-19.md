# План: macOS M9.8 (срез 2) — перф-гейты и tag-сборка `.app`

Второй срез полировки M9.8. Первый (`.app` bundle, иконка, native-меню)
закрыт 19.11 и прошёл GUI-приёмку. Здесь — то, что осталось по
мастер-плану: перф-гейты по образцу Windows и сборка `.app` по тегу.
Windows-файлы не трогаются.

**Статус: выполнено 19.11.** Debug `ctest -LE perf` — **44/44**,
strict perf — 5/5 повторов (1.3 с). Baseline Debug: h-scroll median
10.4 мс, v-scroll 7.6 мс, ввод 6.0 мс, paste 64 КиБ 13.6 мс, lex
2.35 МБ за 210 мс (10.7 МБ/с). Release-сборка и `ctest -LE perf` —
44/44, strict perf 0.45 с; найден и исправлен Release-only дефект
`test_render_mac` (side-effect внутри Swift `assert`, в `-O` не
вычисляется). Версия из `-DBRED4_APP_VERSION` доходит до Info.plist;
workflow валиден по YAML.

## 0. Объём

- **Перф-гейты.** Новый Swift-тест `test_perf_mac` (скрытый view и
  offscreen-рендер, без окон): h-scroll кадры на `sample_minified.js`,
  v-scroll на `sample_lang.json`, ввод в мега-строку, paste/undo
  крупного блока, полный lex-скан. Бюджеты проверяются только при
  `BRED4_STRICT_TIMING=1` — как `TIMING_ASSERT` в Windows; обычный
  прогон печатает замеры и не блокирует.
- **CTest.** `test_perf_mac` — метка `fast;core` (нестрогий прогон,
  baseline печатается), `test_perf_mac_strict` — метка `perf` +
  `BRED4_STRICT_TIMING=1` (блокирующая проверка в perf-прогоне, вне
  обычного гейта). Повтор — `--repeat until-pass:3`, как в `gate.bat`.
- **Версия из тега.** `BRED4_APP_VERSION`/`BRED4_APP_BUILD` становятся
  cache-переменными CMake (дефолты `0.1.0`/`1`), Info.plist берёт их.
- **Tag-сборка.** Новый workflow `macos-release.yml`: `push` по тегам
  `v*` (и ручной запуск с версией), Release + Ninja, `ctest -LE perf`,
  `ditto`-zip бандла, `upload-artifact`. Push-триггеры mac-core не
  включаются — очередь раннеров по-прежнему не трогаем.
- **Release-проверка** локально (конец крупного этапа, по плану):
  Release-сборка и `ctest -LE perf` в `build-release`, затем каталог
  удаляется. Это единственный запуск Release в срезе.

## 1. Перф-гейты

`tests/mac_perf.swift` — общий помощник:

- `MacPerf.strict()` — чтение `BRED4_STRICT_TIMING` (как
  `test_strict_timing`);
- `MacPerf.measure` — wall-clock в миллисекундах;
- `MacPerf.check(name, ms, under:)` — печать `perf <name>: ... ms
  (budget ...)`; при превышении — `FAIL` только в strict-режиме, иначе
  `timing (non-strict) missed: ...`;
- `MacPerf.median`.

`tests/test_perf_mac.swift` — кейсы:

1. **`render_hscroll_frames`.** `sample_minified.js` (2.35 МБ, одна
   мега-строка): offscreen-кадр 1920×1280 px, Retina scale 2, 16 позиций
   h-scroll до ~1.5M клеток, `RowSource.fetch` + `RowPainter.draw` каждый
   кадр. Бюджет по медиане — как у Windows h-scroll (100 мс Debug).
2. **`render_vscroll_frames`.** `sample_lang.json` (2963 строки): кадры
   с началом на строках 0/500/…/2500, по 40 видимых строк, свежий
   fetch+draw. Бюджет по медиане 100 мс, worst — с запасом.
3. **`typing_mega_line`.** Скрытый `EditView` на `sample_minified.js`,
   каретка в начале строки, 120 однобуквенных вставок через
   `debugType`; медиана/worst на нажатие, затем один undo всей серии.
   Дополнительно 400 шагов стрелками — медиана шага.
4. **`paste_undo_block`.** Вставка 64 КиБ текста через `debugPaste`,
   затем undo: оба замера с бюджетом (Windows-аналог paste/undo —
   100 мс; здесь бюджет с запасом на Debug).
5. **`lex_full_scan`.** `sample_minified.js` как JS: полный скан через
   production-путь `debugAdvanceMs(15)` до `!brd_lex_scan_pending`;
   печатаются миллисекунды, число тиков и МБ/с; бюджет — по суммарному
   времени с большим запасом (гейт против деградации кратного порядка,
   не микро-бенчмарк).

Бюджеты калибруются на этой машине в Debug: цель — 4–10× запаса над
фактическим медианным временем, чтобы флейки не блокировали perf-прогон.
Ассеты ищутся как `assets/`, `../assets/`, … (ctest работает из
`build/`); при отсутствии — тест печатает `skipping` и не падает.

CMake: общий список `BRED4_MAC_TEST_SOURCES` (вместо повторов в
`bred4_add_test_mac`), в него добавляется `mac_perf.swift`;
`test_perf_mac` собирается тем же хелпером, строгий прогон — отдельной
ctest-записью:

```
add_test(NAME test_perf_mac_strict COMMAND test_perf_mac)
set_tests_properties(test_perf_mac_strict PROPERTIES
  TIMEOUT 300 LABELS perf ENVIRONMENT "BRED4_STRICT_TIMING=1")
```

## 2. Версия и tag-сборка

CMake (top-level, рядом с `project`):

```
set(BRED4_APP_VERSION "0.1.0" CACHE STRING "macOS bundle short version")
set(BRED4_APP_BUILD "1" CACHE STRING "macOS bundle build number")
```

`set_target_properties(bred4_mac ...)` использует их вместо литералов.

`.github/workflows/macos-release.yml`:

- триггеры: `push: tags: ['v*']`, `workflow_dispatch` с input `version`
  (по умолчанию `0.0.0-dev`);
- версия: из тега без `v`, иначе input; build — `github.run_number`;
- `runs-on: macos-latest`, timeout 30 мин;
- `cmake -G Ninja -DCMAKE_BUILD_TYPE=Release
  -DBRED4_APP_VERSION=… -DBRED4_APP_BUILD=…`, сборка, `ctest -LE perf`;
- `ditto -c -k --sequesterRsrc --keepParent build/bred4.app
  bred4-<version>-macos.zip`, `actions/upload-artifact@v4`;
- бандл не подписан: артефакт для локального запуска, не для
  распространения (подпись/нотаризация — backlog).

## 3. Верификация

- Debug: сборка без предупреждений, `ctest -LE perf` — 44 теста
  (43 + `test_perf_mac`), `test_perf_mac` печатает baseline.
- Strict: `ctest -L perf --repeat until-pass:3 --output-on-failure`
  — `test_perf_mac_strict` зелёный, затем 3 повтора вручную для
  проверки стабильности бюджета.
- Release: отдельная сборка `build-release` (Ninja, Release, `/WX`
  аналог — `-Werror`), `ctest -LE perf`; проверка, что `test_perf_mac`
  и policy-тесты не падают на оптимизации. Каталог после проверки
  удаляется.
- `plutil -p build/bred4.app/Contents/Info.plist` — версия из
  cache-переменных (проверка переопределения на `-DBRED4_APP_VERSION`).
- YAML workflow проверяется `ruby -ryaml -e 'YAML.load_file(...)'`.
- Живой запуск не нужен (изменений UI нет); приложение не запускается.

## 4. Вне среза

- Отдельный mac bench-бинарь на ubench (профилировщик, не гейт).
- Подпись/нотаризация release-артефакта.
- Возврат push/PR-триггеров `macos-core`.

## 5. Риски

- **Бюджеты машинозависимы.** Strict включается только явно/perf-меткой;
  запас 4–10×. Если CI-раннер медленнее — perf-прогон не входит в
  блокирующий CI (его там нет), локальный — с `until-pass:3`.
- **Release-only предупреждения** (`-Werror`, wholemodule) в Swift могут
  всплыть впервые — чинятся в этом же срезе.
- **Мега-строка в тестах.** `sample_minified.js` — 2.35 МБ одной строкой;
  все операции идут через штатные пути, но тест обязан освобождать
  pool/doc/view (defer), иначе ASan-прогон покажет утечки.
- **Артефакт без подписи** не запустится с другого Mac после скачивания
  без обхода Gatekeeper — это осознанно вне среза.
