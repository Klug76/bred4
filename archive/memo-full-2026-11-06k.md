
## 2026-11-06 — B: все 13 языков

**Добавлено.** В `lex_probe1/b_runtime` добавлены C#, PowerShell, HTML, XML, INI, BAT, CSV, PHP. C#: preprocessor (`#`), типы, имена методов/переменных после типов, `namespace`/`using`/`new`, свойства после `.`; PS: `$var`, cmdlet'ы `Verb-Noun`, типы; HTML/XML: теги/атрибуты/строки/комментарии/CDATA/entities; INI: ключи/комментарии/строки; BAT: `REM`/`::`, первая команда, `%VAR%`; CSV: поля в кавычках/числа; PHP: комментарии/строки/ключевые слова/`$var` (без HTML-встраивания). JS/TS: regex-литералы и свойства после `.`.

**Результаты (Release/Debug).** Release 240–1161 МБ/с (min PHP 240, JSON 252, JS 308, TS 234, CSS 377, MD 644, CS 313, PS 435, HTML 784, XML 767, INI 1150, BAT 1161, CSV 820); Debug 82–479 МБ/с. Frame Debug ≤24.1 мкс; approx JSON 0.060 мс, JS 8/32 КБ 0.090/0.440 мс (Debug); Release approx JSON 0.024, JS 0.031/0.172. Все бюджеты B (50 МБ/с, Debug ≥10, кадр ≤2 мс, approx ≤1 мс) пройдены с запасом.

**Качество vs oracle (coverage agreement).** JSON 95.52, JS 80.40, MD 88.25, C# 82.84, PS 89.31, XML 98.75, HTML 87.20, INI 98.80, BAT 89.65%; FP 0–40. Для CSS/CSV/PHP oracle-дампов нет. B лучше r6 на MD/INI/HTML/PS, ниже на JS/C#/XML/BAT; lsh — B лучше на CS/XML/MD, примерно равен на JSON, ниже на JS/PS. Классы грубее (class 62–98%). Отчёт: `b_runtime/report.md`; таблица `oracle_b.md`.

**Не трогал.** Код bred4, SVN, `bred4.exe`; правки только в `lex_probe1` и доках.
## 2026-11-06 — M7.6: старт интеграции яруса B (`brd_lex`)

**План.** Утверждён B-only вертикальный срез: tier A (TextMate/Pike VM, watermark, фон) отложен; B не пишет `BrdLine.pad`, состояние — отдельный `uint8_t state[]` (1 Б/строка) в `BrdLex`; при прыжке >2048 строк — принятый нейтральный fallback; `dim` и `style` — два независимых поля (`BrdGlyphCluster` использует `pad[3]`, размер не растёт; `BrdDisplayCluster` +1 байт).

**Сделано.** `src/core/brd_lang.h/.c` (13 языков по расширению); `tools/lexdefs.py` + `tools/gen_lex_tables.py`; сгенерированы `src/core/brd_lex_tables.h`, `brd_lex_tables_registry.c` и 13 `brd_lex_tables_<lang>.c`; `src/core/brd_lex.h` (типы/API) и `src/core/brd_lex.c` (B-сканер: comments/strings/numbers/keywords, JSON/CSS/CS/PS/PHP, MD с фенсами JSON/JS/TS, HTML/XML, INI, BAT, CSV; state-байт, one-entry span cache, `ensure_states`). В `BrdDoc` добавлены `BrdLex *lex` и `uint32_t lex_gen`; `brd_doc_close` освобождает lex; в `CMakeLists.txt` добавлены исходники и `bred4_add_test(test_brd_lex)`.

**Сборка пока не зелёная.** Причины: (1) `tests/test_brd_lex.c` отсутствует, а CMake уже на него ссылается; (2) в `brd_lex.c` осталась старая сигнатура `brd_lex_line(doc,row,text,len,start,end,...)`, в `brd_lex.h` — новая `(doc,row,start,end,...)`; (3) после замены возможны `/W4 /WX` warnings. Важно: новая функция должна сама брать `brd_doc_line_len/bytes` **после** `ensure_states`, иначе state-fill перезапишет `doc->scratch` и `lb.ptr`.

**Следующий шаг.** Заменить `brd_lex_line` по рецепту в handoff, создать `tests/test_brd_lex.c` (13 языков, `pad==0`, кэш/инвалидация, gen, multi-line state, MD-fence, slice, neutral fallback), затем `build.bat Debug` + `test.bat core`. После зелёного шага 1 — шаг 2 (dim+style, палитра, RowKey.lex_gen, session attach, render style test), затем параллельно oracle CSS/CSV/PHP в `lex_probe1`.

**Не трогал.** SVN, `bred4.exe`; правки только в рабочей копии bred4 и `lex_probe1`. Полный статус: `docs/notes/handoff_lex_b.md`.
## 2026-11-06 — M7.6: шаги 1–2 яруса B — сборка и тесты зелёные

**Шаг 1 (ядро).** `brd_lex_line` переведена на сигнатуру `(doc,row,start,end,&spans,&tier)`: длина и байты строки берутся внутри **после** `ensure_states` (state-fill перезаписывает `doc->scratch`); пустая строка — 0 спанов и tier B; `!lb.ptr` при непустом срезе — 0. В `brd_lex.c` константные `(uint8_t)~LS_*` заменены на `clear_bits()` — C4310 при `/W4 /WX`. Создан `tests/test_brd_lex.c` (14 кейсов: расширения/`brd_lang_name`, JSON/JS kinds, block comment, MD fence, `pad_invariant`, cache/`lex_gen`/detach, смена JS→TS, нейтральный fallback при прыжке >2048 строк, slice, empty line, smoke по 13 языкам, `attach_none`, bounds).

**Шаг 2 (рендер и сессия).** `BrdDisplayCluster` получил `style` (+pad), builder ставит 0. `BrdGlyphCluster`: `dim, style, pad[2]`; `BrdGlyphPos` + `style`. `brd_dw_draw_grid_text` принимает `syntax`/`syntax_count`; `cluster_brush()` = `dim ? dim_brush : (style>=2 ? syntax[style-2] : brush)`, суб-run режется по указателю кисти в fast path и обычном; recorded-путь пишет style кластера. `EditRenderer`: `brush_syntax[BRD_LEX_SYNTAX_COUNT]` (14 классов kind 1..14, `COL_SYNTAX`), общие `create_syntax_palette`/`release_syntax_palette`, вызовы в `create_standard_brushes` и PNG (memcpy swap/restore, локальная палитра освобождается), release в `release_device_resources`. `RowKey`/`RowCache` + `lex_gen` (hash/eq/init/store), ключ из `view->doc->lex_gen`. `ensure_row_cache_at`: slice → `brd_lex_line` (≤32 КБ целиком, длиннее — `off,off+len`) → перечитать `brd_doc_line_bytes`; `apply_lex_styles` кладёт `kind+1` по стартовому байту, промежутки 0; `fill_draw_cl` копирует style. `win_session.c`: `attach_language()` (UTF-8 через `WideCharToMultiByte`) в `install_file`/`install_recovery`/`install_new`; preview в `win_dlg_open.c` не подключён. `tests/test_render_win32.c`: `render.style_recording` (JSON `"key": 42 // c` → style 7/5/2; после attach JS без правки текста → 3, т.е. `lex_gen` инвалидирует кэш).

**Проверка.** `build.bat Debug` зелёный; `test.bat core` 24/24; `test.bat fast` 42/42; `test_render_win32` 45/45 (включая новый кейс). Доки: `ARCHITECTURE.md` §12.1/12.2/12.4/12.7 и `PLAN.md` M7.6 — два яруса, B не пишет pad, 50 МБ/с — гейт B; `docs/notes/handoff_lex_b.md` обновлён (шаги 1–2 сделаны, грабли, отклонения).

**Дальше.** Шаг 3 — oracle CSS/CSV/PHP в `lex_probe1` (bred4 не меняется); затем ярус A (Pike-VM/watermark/фон) и H4 (UI выбора языка, настройки, MRU/recovery `lang`). Полный `gate.bat` — в конце этапа.

**Не трогал.** SVN, `bred4.exe`; правки только в рабочей копии bred4.
