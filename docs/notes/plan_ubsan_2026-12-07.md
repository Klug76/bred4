# План D2: UndefinedBehaviorSanitizer

Источник: `plan_core_fixes_2026-12-07.md` §D2. Цель — отдельный
clang/gcc-гейт, который ловит shift/overflow/alignment/UB в core+tty;
в обычный Debug-гейт не входит, пока шум не оценён.

## 1. Конфигурация

- CMake: `option(BRED4_UBSAN "Build with UndefinedBehaviorSanitizer" OFF)`.
  Не-MSVC: `-fsanitize=undefined -fno-sanitize-recover=all
  -fno-omit-frame-pointer` на C/CXX compile и link (genex'ы, как у
  ASan). MSVC → `FATAL_ERROR`; одновременный `BRED4_ASAN` → `FATAL_ERROR`
  (держать санитайзеры раздельно).
- Swift-таргеты в UBSan-дереве не создаются (как в Asan): Swift не
  инструментируется, C-статик не должен линковаться в неинструментированный
  бандл. Условие `APPLE AND Ninja AND NOT BRED4_ASAN AND NOT BRED4_UBSAN`.
- `build.sh` получает конфиг `UBSan` → `build/UBSan`,
  `-DBRED4_UBSAN=ON`, smoke `test_core` (без LSAN-переменной).

## 2. Гейт

```sh
./build.sh UBSan
ctest --test-dir build/UBSan -LE perf --output-on-failure
```

Ожидаемый набор — C+tty, как в Asan (**51 тест**). Release/Windows не
запускаются.

## 3. Находки

Каждое срабатывание UBSan — отдельный коммит с минимальной правкой и
пояснением в журнале. Если срабатывание окажется в вендорном
`ubench.h`/бенч-целях, не входящих в ctest, — зафиксировать и
исключить цель из UBSan-сборки, не «чинить» вендор.

## 4. Что не входит

- Включение UBSan в обычный Debug/`gate.bat` — только после оценки
  шума.
- TSan/ASan-изменения; Release-прогон; Swift-инструментирование.

## 5. Статус (2026-12-07)

D2 выполнен:

- `BRED4_UBSAN` в CMake (`-fsanitize=undefined
  -fno-sanitize-recover=all`, genex'ы C/CXX, MSVC и комбинация с ASan →
  `FATAL_ERROR`), Swift-таргеты в UBSan-дереве не создаются.
- `build.sh UBSan` → `build/UBSan`, smoke `test_core`.
- **Найдена и исправлена реальная UB:** `FLO_GRANULARITY` был `4u`, а
  `FloHeader` содержит `size_t`/указатели и требует 8-байтового
  выравнивания; UBSan падал на каждом заголовке. Granularity заменён на
  `_Alignof(FloHeader)` — каждая граница блока теперь выровнена по
  заголовку. Это меняет округление блоков (до нескольких байт на
  аллокацию), поведение не меняет.
- Других срабатываний на core+tty нет.
- Гейты: UBSan `ctest -LE perf` **51/51**, Debug **63/63**, DebugAsan
  **51/51**. Release/Windows не запускались.
