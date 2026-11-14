## 2026-11-14 — остаток аудита: A7/A9 и property-тест

**A7.** В `brd_diag.c` добавлен `span_merge`: EOF-спаны в `converge` вливаются в опубликованный список одним O(count+n) слиянием вместо поштучного `span_insert`; одиночные вставки остаются в порядке скана, а out-of-order ограничен глубиной стека (512) и UI-cap 100. Unlimited-режим остаётся тестовым; добавлен `unlimited_cap_keeps_all_errors`.

**A9.** Удалены мёртвые поля `MarkupState.tag_close`/`entity_kind` и `JsonState.string_bad`; добавлен тест `markup_tag_table_sorted` (проверка алфавитного порядка `k_tags` для бинарного поиска). 63-байтовый префиксный cap имён тегов/атрибутов задокументирован в `html_xml_diag_2026-11-14.md`.

**Property-тест.** `randomized_edits_match_fresh_scan` (16 JSON + 10 HTML seed): случайные insert/backspace/delete/enter перемежаются с `brd_diag_scan_step` разного бюджета; финальный текст сериализуется, сканируется с нуля, спаны сравниваются по `(row,start,end,code)`. Тест ловит нарушения resume/convergence/checkpoint, не полагаясь на конкретный сценарий.

**Числа.** `test_brd_diag` 54/54; `test_session_win32` 28/28; `test_edit_win32` 173/173; `test.bat fast` 50/50; `gate.bat` Debug 51/51 + perf 3/3. Обновлены `audit_2026-11-14.md`, `handoff_html_xml_diag_2026-11-14.md`, `html_xml_diag_2026-11-14.md`; на момент записи Release/ASan/GUI ещё не запускались (см. запись ниже).

## 2026-11-14 — Release и DebugAsan прогоны

**Release.** `build.bat Release` собрался (`/WX`; единственные warning'и — vendored `ubench.h`, он вне `/WX`-цели). `test.bat full Release` — 51/51 блокирующих, включая `test_brd_diag` 54/54; `test_brd_doc_stress` 16.1 с. Release perf — 3/3 (`test_render_win32_perf`, `_big`, `test_edit_win32_perf`).

**DebugAsan.** `build.bat DebugAsan` собрался, ASan runtime скопирован рядом с бинарниками. `test.bat full Asan` — 51/51; `test_brd_doc_stress` 51.9 с; известный флейк `sample_minified_h_scroll_frames` не проявился. Ручная GUI-приёмка не запускалась.

**Доки.** `audit_2026-11-14.md`, `handoff_html_xml_diag_2026-11-14.md`, `html_xml_diag_2026-11-14.md` — статусы Release/ASan обновлены.

## 2026-11-14 — handoff аудита

**Handoff.** Создан `docs/notes/handoff_audit_2026-11-14.md` — текущее состояние после аудита и фиксов: A1–A9, property-тест, Debug/Release/DebugAsan (по 51/51, Release perf 3/3), инварианты, ограничения, ручной чек-лист и команды. `handoff_2026-11-14.md` оставлен точкой входа с актуальными числами и ссылкой на новый файл; `handoff_html_xml_diag_2026-11-14.md` и `audit_2026-11-14.md` ссылаются на него. В SVN новый handoff не добавлен, коммит — за автором.
