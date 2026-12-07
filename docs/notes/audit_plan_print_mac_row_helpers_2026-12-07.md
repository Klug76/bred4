# Аудит плана: mac PrintPainter на core-хелперы строк — 2026-12-07

Проверка плана по коду, а не по памяти. Сверялись
`src/core/brd_print_row.{h,c}`, `src/core/brd_print_spans.h`,
`src/platform/win32/win_gdi_page.c`, `win_d2d_print.cpp`,
`src/platform/mac/print/PrintPainter.swift`, `tests/test_print_mac.swift`,
`CMakeLists.txt`, `src/platform/mac/bridging/bred4core.h`.

**Подтверждено.**

1. `brd_print_row_clusters` уже делает всё, что делает mac-конвейер:
   `brd_print_row_at` → `brd_print_layout_line_bytes` → `brd_glyphs_build`
   (invisibles off, `tab_size`, `row.start_cell`) и затем
   `brd_print_apply_span_styles`. Отдельного API для cell base нет, и это
   нормально: GDI-painter тоже зовёт `brd_print_row_at` и
   `brd_print_row_clusters` парой.
2. Семантика спанов совпадает с текущим `applyStyles`: `line >= 0`
   фильтрует по строке клона; побеждает последний спан (идут в порядке
   массива); спан, начавшийся до среза, применяется с первого кластера
   (бинарный поиск даёт `lo = 0`); спан, кончившийся до среза, не
   применяется (условие цикла не выполняется). Расхождения поведения нет.
3. `brd_print_apply_span_styles` обнуляет стили и при `spans == NULL` —
   отдельная монохромная ветка в painter'е не нужна.
4. Контракт буферов тот же (`brd_glyphs_build`): 0 = слишком мало места;
   размеры в painter'е (`sliceLen*2+8` UniChar, `sliceLen+8` кластеров)
   не меняются, значит поведение на патологических рядах прежнее.
5. Других потребителей `applyStyles` в mac-коде нет (grep), удаление
   безопасно.
6. `test_print_mac` и `bred4_mac` линкуют `bred4_glyphs`
   (`bred4_add_test_mac` → `target_link_libraries(... bred4_glyphs)`),
   символ доступен; `PrintPainter.swift` — LF, новые docs — LF.
7. `BrdDisplayCluster.style` — uint8, 0 = plain; в `styles` для
   `CoreTextGrid.drawClusters` значение переносится один в один.

**Найдено и поправлено в плане.**

1. Без `#include "core/brd_print_row.h"` в `bred4core.h` Swift не увидит
   функцию — шаг добавлен в план (в исходной формулировке его не было).
2. Пустой срез: core сам вернёт 0, но ранний `continue` оставляем —
   иначе на каждый пустой ряд аллоцируются два массива; это же делает
   GDI-painter. Семантика не меняется.
3. Тест-пробел: существующие mac-кейсы покрывают стили в одной строке
   (`testMonoAndColor`) и wrap-геометрию без спанов
   (`testContinuationRow`), но не wrapped-row с lex-спанами — добавлен
   `testWrappedRowSpans`. Он же страхует line-scoping через core-хелпер.
4. Оговорка про Swift: `UnsafeMutablePointer` в const-параметр на вызове
   конвертируется; если компилятор не примет — `UnsafePointer(spans)`.

**Ограничения.** Пиксельный тест не сравнивает PDF-байты; эквивалентность
доказывают те же пиксельные проверки и общий core-код, покрытый
`test_brd_print` (`RowClusters*`). Реальный принтер в приёмку не входит.

Итог: план полон, четыре уточнения внесены; можно реализовывать.
