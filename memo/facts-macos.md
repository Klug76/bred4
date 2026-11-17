# Факты: macOS (bred4)

Новый доп-target: на не-Windows хосте собирается только ядро (портативный
C17) и портативные тесты; GUI остаётся Win32-слоем.

## Сборка и тесты

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build -LE perf --output-on-failure
```

- Платформенный слой (`src/platform/win32`, приложение `bred4`, edit/render,
  clipboard и recovery-тесты) включается только при `WIN32`.
- `VMEM_SRC` на не-Windows — `tests/posix_vmem.c` (mmap/mprotect/madvise).
- Страница пула `FLO_PAGE_SIZE` привязана к ОС: 16 КиБ на Apple Silicon
  (`__APPLE__ && __aarch64__`), иначе 4 КиБ — guard-страницы и decommit-единицы
  не должны делить страницу с живыми данными.
- `test_render_glyphs` — чистый C с core-заголовками, собирается и на macOS;
  policy-тесты (`core_pure`, `fs_policy`, `test_hermetic`) сканируют исходники
  и ОС-независимы.
- Флаги `/W4 /utf-8 /WX` и MSVC-runtime — только MSVC; на clang/gcc включены
  `-Wall -Wextra` без `-Werror` (включать после чистки предупреждений).
- CI: `.github/workflows/macos-core.yml` — macos-latest, Debug, ctest без perf.

Заполненных mac-специфичных фактов пока нет: файл заводится под первый запуск
на Mac и дополняется по мере работы.

