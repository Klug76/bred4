# md-frontmatter: document anchors и захваты из lookahead (13.11)

Статус: сделано, Debug-гейт зелёный. Пробник — `assets/acceptance/md_frontmatter.md`,
тесты — `test_brd_lex_a` (`lex_a_vm.text_start_document_scope`,
`lex_a_vm.text_end_document_scope`, `lex_a_flat.md_frontmatter_document_anchors`).

## Симптом

`frontMatter` в `markdown-basics` открывался на любой строке `---` (включая
горизонтальную линейку), и остаток файла оставался YAML. Даже при закрытии
`---` блок не закрывался: end-паттерн `^ {,3}\1-*[ \t]*$` использует `\1` из
begin `\A(?=(-{3,}))`.

## Две причины

1. **`\A`/`\z` были границами строки.** В row-модели субъект — одна строка
   (контент + синтетический `\n`), поэтому `assert_ok` сводил
   `BRD_LEX_VM_AS_TEXT_START` к `pos == line_start`, а `TEXT_END` — к
   `pos == line_limit`. Внутренний begin `\A(-{3,})(.*)$` переоткрывал
   frontmatter на закрывающей `---` (у outer end `applyEndPatternLast: 1`,
   поэтому end пробуется после паттернов).
2. **Захваты из positive lookahead терялись.** `OP_LOOK` вызывал под-программу
   с `out = NULL`, поэтому группа 1 из `\A(?=(-{3,}))` не попадала в
   begin-захваты; `\1` в end не разрешался (`backref_bytes` возвращает 0 для
   незаданного слота), и блок не закрывался даже на `  ---`, где внутренний
   begin не мешает. Проверка до второго фикса: весь остаток файла — класс 0.

## Семантика (сверено с vscode-textmate)

- `allowA = isFirstLine` (`_tokenize` ставит его только при `prevState == NULL`);
  на строке он сбрасывается после первого продвижения. У нас `doc_start` —
  флаг строки, а `\A` дополнительно требует `pos == line_start`, т.е. позицию 0.
- `\A` в capture-подскане: `isFirstLine && captureIndex.start === 0`. У нас
  `doc_start = parent_doc_start && s == 0`, `\z` — конец подстроки capture.
- `\z` в vscode переписывается в `$(?!\n)(?<!\n)` и практически не срабатывает
  на строке с `\n`; в наших грамматиках `\z`/`\Z` — только cpp, в
  `(?=\]|\z|$)`/boundary-альтернативах, где `$`/`\b` и так покрывают позицию.
  `\A` — md frontMatter, js shebang, css @charset, cpp boundary.
- Захваты positive lookahead видны объемлющему правилу (Oniguruma). В
  `caps_merge` переносятся только слоты, отличающиеся от `linit`; при
  `prog_save == 0` под-программа матчится как раньше (`out = NULL`).
- `lb_item`/`lb_seq` больше не трактуют `text_start` как line-start: для
  lookbehind с `\A` оптимизация отключается (generic-путь проверяет assert с
  doc-флагами). Таблицы после правки генератора не изменились (`--all --check`).
- Захваты из lookbehind в цепочку не переносятся — это поведение не менялось;
  отдельная задача, если встретится end-backref на группу из lookbehind.

## Результат

- Repro: `---`/YAML/`---`/`# H` — заголовок после блока класс 14 (markup),
  линейка посередине — class 0 (separator), JSON-fence подсвечивается.
- Golden: python **99.12 → 100.00 %** agree (был внешний backref, чей захват
  приходит из lookahead); остальные без изменений (md 100/97.0, cpp
  99.44/98.4, c_sample 76.22/96.2).
- Perf Debug: md realistic 10 МиБ 4.11 с (было 3.99–4.02), synthetic 5.10 с
  (4.8–5.5), `sample.cpp` 424.7 мс, `brd_doc.c` 562.2 мс, open 10 МиБ 285.2 мс.
- `test.bat fast` 49/49; `gate.bat` 50/50 + perf 3/3;
  `gen_lex_vm.py --all --check` и `make_lex_a_golden.py --check` зелёные.
