# Ярус A2: VM и golden-сверка с oracle

Дата: 2026-11-07. Статус: A2 закрыт; цифры обновлены после A4
(`lex_a_captures.md`). Движок — `src/core/brd_lex_a.{h,c}`;
фикстуры — `tests/assets/lex_a/*.gold`; тест — `tests/test_brd_lex_a.c`.

## Что реализовано

- Pike-VM: приоритетные потоки, visited-битмап на позицию, fast-path без
  захватов (`has_caps == 0`), путь с захватами (CapNode-цепочки, пул `1<<17`),
  `CHAR/SPLIT/JMP/ASSERT/LOOK/MATCH/SAVE/LOOK_SIMPLE/LOOK_SET/XML_EMPTY_TAG`,
  trie-быстрый путь, XML-специализации `simple_kind` 5/6/7.
- `\G` = `scan_start` (начало строки, затем конец предыдущего матча), не позиция
  попытки. BOL/EOL/word/nonword/text-start/text-end — как в r6.
- `brd_lex_a_match` — один program; `brd_lex_a_state_try` — правила состояния в
  порядке таблицы с `bol`/first-mask отсечением; `brd_lex_a_line_flat` —
  строка с локальным стеком; `brd_lex_a_text_flat` — весь буфер с постоянным
  стеком контекстов (форма r6 `tokenize`, без `pad`/watermark — это A3).
- Backrefs (A4): внутренние (`match`) и внешние (begin → end/while) идут
  через детерминированный `OP_BACKREF` caps-пути; begin-захваты хранятся
  текстом в ext-атомах. Group 0 эмитится как whole-match span; фон берётся
  из `contentName`/`name` (последний ненулевой scope списка).

## Синтетические тесты (23)

literal, char-class, split/alternative, BOL, text-end, word-boundary, `\G`,
lookahead, negative lookahead, `LOOK_SIMPLE` lookbehind, `LOOK_SET` lookbehind,
zero-length/`require_end`, captures (SAVE-слоты), flat/stacks, плюс A4:
internal backref, group-0 capmap, heredoc external backref, label identity,
unset slot, label too long, cap-limit OOM, JSON background spaces.

## Golden-сверка

Фикстуры построены `tools/make_lex_a_golden.py` из `lex_probe1/r3_oracle`:
текст строк + класс на байт (16-классовая карта генератора, 0 = не подсвечено).
Прогон — `brd_lex_a_text_flat` по всему файлу; спаны применяются «последний
побеждает» (как `compare.py`); метрики — agreement по маске подсветки и
class agreement на обоих подсвеченных байтах.

| Фикстура | Язык | Байт | Agreement | FP | FN | Class | A2 baseline (agree/class) |
|---|---|---:|---:|---:|---:|---:|---|
| `json_small` | JSON | 825 | **100.00%** | 0 | 0 | 99.4% | 99.39% / 77.4% |
| `ini_small` | INI | 333 | **87.69%** | 9 | 32 | 90.2% | 87.69% / 88.5% |
| `batch` | BAT | 715 | **98.04%** | 12 | 2 | 99.3% | 97.20% / 96.9% |
| `csv` | CSV | 920 | **94.46%** | 51 | 0 | 100.0% | 94.46% / 100.0% |

Пороги в `test_brd_lex_a` (ctest):
JSON ≥99.5 agree / ≥99.0 class; INI ≥87.0 / ≥89.5; BAT ≥97.5 / ≥98.5;
CSV ≥93 / ≥99. Цифры после A4 (captures, group 0, contentName) —
подробности в `lex_a_captures.md`.

## Известные расхождения

- **JSON 100.00% / 99.4%** — agreement байт-в-байт с oracle; class-остаток —
  единичные байты, где внутренний scope oracle не попадает в 16-классовую
  карту. Многострочный block-comment проходит благодаря `text_flat`.
- **INI 87.69% / 90.2%** — комментарии с CRLF и внешний wrapper
  `(^[ \t]+)?(?=#)`; остаток — `entity.name.section` (class 0) и пунктуация
  скобок. A3 зафиксировал состояние через `pad`, A4 дал `contentName`-фон.
- **BAT 98.04% / 99.3%** — остаток: контексты `for/if`, `%%F` и подобные
  аппроксимации генератора.
- **CSV 94.46%** — oracle `rainbow_csv` красит колонки по индексу (класс n/a),
  движок — по синтаксису полей; class 100%, FN 0.

## Команды

```bat
python -I tools/make_lex_a_golden.py
build\test_brd_lex_a.exe
set LEX_A_GOLD_DEBUG=1 && build\test_brd_lex_a.exe   :: построчные диффы
```
