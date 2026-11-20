# Аудит docs/notes/plan_tty_t3_1_2026-11-20.md (план T3.1)

Дата: 2026-11-20. Метод: вёрка адресов плана с кодом (символьный поиск
Serena + grep по определениям), проверка сигнатур швов. Код не менялся.

**Вердикт.** Противоречий нет. План подтверждён с уточнениями ниже
(внесены в план при реализации, в текст плана правок не вносится —
здесь и в статусе).

## Подтверждено

1. **`brd_wrap.h`** — сигнатуры: `brd_wrap_visual_to_row(w, doc, vrow,
   BrdWrapRow*)` (bool); `brd_wrap_byte_cell(w, doc, line, byte,
   uint32_t *out_cell)` (bool); `brd_wrap_cell_to_visual(w, doc, line,
   cell, BrdWrapAffinity)` → uint64_t; `BrdWrapRow{line, row,
   start_cell, end_cell, start_byte, end_byte}` — план §1/§2 точен.
2. **`brd_cluster.h`/`brd_sesc.h`/`brd_invis.h`** —
   `brd_invis_base(uint32_t)`, `brd_sesc_cp_at(const uint8_t*, size_t)`,
   `brd_sesc_seq_len(const uint8_t*, size_t)`;
   `BRD_CLUSTER_NORMAL/TAB/ESCAPE`; `BrdCluster{byte_off, byte_len,
   cells, kind, comp_cells[]…}`; `brd_width_cells` (brd_width.c:13) —
   таблица из шрифта win, дефолт 2 клетки → явный CUP обязателен.
3. **win_session.c** — `diag_lang_for`: JSON/HTML/XML/CSS/CSV(+SCSV/
   TSV→CSV); `diag_mode_for`: JSON — по расширению/базовому имени
   (jsonc/jsonl/code-workspace, tsconfig/jsconfig/settings/tasks/
   launch), CSV — диалект по lang (SCSV=SEMICOLON, TSV=TAB);
   `diag_limit = BRD_DIAG_MAX_SPANS_DEFAULT`;
   `win_session_install_new` :338 — UTF8, eol_policy NONE,
   **`doc->paste_eol = BRD_EOL_CRLF`**, lang NONE. Маппинг копируется в
   `tty_session.c` без schema-слоя (T4).
4. **win_main.c:1442-1448** — формат `flo exit: %Iu live blocks, %Iu
   bytes%s` + ` - LEAK`; на POSIX — `%zu`. `flo_live_state(pool,
   &live_blocks, &live_bytes)` (flo_pool.h).
5. **win_statusbar.c:47-54 + win_edit_ctl.c:718** — `Ln %d, Col %d`;
   Col **cell-first**: `caret_cell` при валидной клетке и без wrap,
   иначе `brd_grid_char_col(brd_grid_ensure_map_whole, byte_col)`
   (brd_grid.c:510); оба +1. TTY statusline повторяет правило.
6. **win_edit_edit.c** — `exec_hotkey` (~:1727): точный проход, затем
   shift-blind (`want & ~HKMOD_SHIFT`), `extend = shift && pass == 1`,
   `if (!shift) break;` — два прохода в tty_keys по образцу.
   `k_hotkeys`: `{ VK_PRIOR, HKMOD_CTRL, SCREEN_TOP }`/`{ VK_NEXT,
   HKMOD_CTRL, SCREEN_BOTTOM }`; Alt+PgUp/PgDn → SCROLL_PAGE_*;
   `{ '8', CTRL, TOGGLE_INVISIBLES }`, `{ '9', CTRL, TOGGLE_CROSSHAIR }`
   (crosshair в TTY не переносится — T4), `{ 'Z', ALT, TOGGLE_WRAP }`,
   `{ 'Z', CTRL, UNDO }`, `{ 'Z', CTRL|SHIFT, REDO }`.
7. **tty-заголовки** (перечитаны целиком) — `tty_paint.h`
   (`BrdTtyCell{cp,fg,bg,flags,width}`, `BrdTtyPaintState{crow,ccol,
   have_pos,fg,bg,flags,have_attr}`, `tty_paint_diff(cur,prev,st,out)`,
   full-repaint при смене размера :243); `tty_clip.h` (store/get/set/
   osc52_encode/decode — как в плане §2); `tty_file_io.h`
   (`tty_file_read_bytes` с 2-NUL и fstat-байзлайном, write_atomic,
   stat_ex/stat_equal) — совпадают.
8. **tty_decode.c** — TEXT: inline-форма `utf8[4]/utf8_len` для C0-
   нормализации (ctrl+буква, строчная) и CSI u/modifyOtherKeys;
   срез-форма `bytes/len` (заём фида) для обычного текста/alt-префикса;
   PASTE — заём: потребитель копирует до следующего feed (план §1 —
   paste_buf). ESC-alone — только `tty_decode_flush`.
9. **utest** — `UTEST_STATE()` + `main` из макроса utest.h в тестовом
   файле; app-objs без main линкуются безопасно. Fake-фейки
   `test_tty_term.c` — именованные поля; расширение `BrdTtyOps` требует
   обновить контракт-тест (новые указатели не NULL).
10. **brd_file.h** — `brd_file_from_mem[_enc/_force](uint8_t *raw_buf,
    size_t raw_size, …)` забирают владение malloc'd буфером (2-NUL
    паддинг — контракт tty_file_read_bytes); `brd_doc.h:210
    brd_doc_from_file(file, pool)`, `:510 brd_cells_max_prime(doc)`;
    `brd_oom.h` — `BrdOomFn(const char *source, const char *site,
    size_t bytes, const char *detail)`.
11. **Рендер-итерация** (win_edit_renderer_d2d.c:826-915): map окна
    (seeded под wrap / plain), `brd_grid_slice(off,len)`, диапазон
    записей карты по байтам (`cmap_index_of_byte`… `byte_off < off+len`),
    спаны из `BrdCmapEntry{byte_off, byte_len, first_cell, cells, kind}`.
    TTY-рендер идёт тем же диапазоном записей (без glyphs_build —
    кластерные байты эммитятся сырыми), §1 плана корректен.
12. **CMake** — пары objs/test_objs — прецедент `bred4_log_objs`/
    `bred4_log_test_objs` (:448/:452), `bred4_core`/`bred4_core_test`
    (:221/:223); tty-блок :226-240 (`bred4_tty_test_objs`,
    FLO_DEBUG_MODE=2), `bred4_add_tty_test` :557, `fs_policy_tty`
    :948-952. Прод-objs — без форсированного FLO_DEBUG_MODE.
13. **tty_term.c** — poll() пока нет: `wait_ms` добавляет poll() на
    fd 0 в POSIX-имплементацию (фейк — стаб).

## Примечания (принято)

- **Ctrl+цифры в legacy xterm** неотличимы от цифр (код 0x38 без
  модификатора): привязка invisibles дублируется Alt+8; Ctrl+8 работает
  в kitty/modifyOtherKeys-терминалах. Crosshair — T4 (не в таблице).
- **diag attach в T3.1** — безусловный (diag_enabled=true, limit по
  умолчанию); schema-слои JSON — T4.
- **SERENA-ПОИСК НЕРАБОЧИЙ в сессии** (fs.search_for_pattern молча
  возвращает пустые результаты даже на известных строках — file-scoped
  и по корню). Символьные функции работают. Grep-фолбэк применялся по
  правилу «последняя инстанция».
- **Порядок alt-входа**: raw_enter → `1049h` → `2004h` → кадр; выход:
  `2004l` → `1049l` → raw_leave → `flo exit:` в stderr. Ошибка
  `raw_enter` → exit(1) до alt-входа.
- **W≥3-филлеры**: base width 2 + continuation + (W−2) пробелов —
  стирание хвостов без доверия терминальному advance; проверяется
  тестом «после правки цепи хвост не остаётся».
- **Bracket-cache highlight** (view.brk_*) — T4 (план §0 корректно
  исключает).
