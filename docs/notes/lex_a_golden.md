# Ярус A2: VM и golden-сверка с oracle

Дата: 2026-11-07. Статус: A2 закрыт. Движок — `src/core/brd_lex_a.{h,c}`;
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
- Backrefs не портированы: правило с `has_backref` даёт «нет совпадения»
  (осознанная деградация плана §2.4).

## Синтетические тесты (13)

literal, char-class, split/alternative, BOL, text-end, word-boundary, `\G`,
lookahead, negative lookahead, `LOOK_SIMPLE` lookbehind, `LOOK_SET` lookbehind,
zero-length/`require_end`, captures (SAVE-слоты). Все на вручную собранных
таблицах, без грамматик.

## Golden-сверка

Фикстуры построены `tools/make_lex_a_golden.py` из `lex_probe1/r3_oracle`:
текст строк + класс на байт (16-классовая карта генератора, 0 = не подсвечено).
Прогон — `brd_lex_a_text_flat` по всему файлу; спаны применяются «последний
побеждает» (как `compare.py`); метрики — agreement по маске подсветки и
class agreement на обоих подсвеченных байтах.

| Фикстура | Язык | Байт | Agreement | FP | FN | Class | r6 baseline (agree/class) |
|---|---|---:|---:|---:|---:|---:|---|
| `json_small` | JSON | 825 | **99.39%** | 0 | 5 | 77.4% | 99.39% / 77.4% |
| `ini_small` | INI | 333 | **87.69%** | 9 | 32 | 88.5% | 87.39% / 88.6% |
| `batch` | BAT | 715 | **97.20%** | 12 | 8 | 96.9% | 97.20% / 96.9% |
| `csv` | CSV | 920 | **94.46%** | 51 | 0 | 100.0% | — (не было в r6) |

Пороги в `test_brd_lex_a` (ctest):
JSON ≥99.0 agree / ≥75 class; INI ≥86 / ≥87; BAT ≥96 / ≥96; CSV ≥93 / ≥99.

## Известные расхождения (не регрессии A2)

- **JSON 99.39%** — совпадает с r6 байт-в-байт: 5 FN на известных
  аппроксимациях генератора (классовые скобки/капчеры), class 77.4% — грубая
  16-классовая карта scope'ов. Многострочный block-comment теперь проходит
  благодаря `text_flat`.
- **INI 87.69%** — чуть лучше r6: комментарии с CRLF и внешний wrapper
  `(^[ \t]+)?(?=#)`; остаток — `entity.name.section` (class 0) и пунктуация
  скобок. A3 с `pad` зафиксирует состояние, A4 — `contentName`-фон.
- **BAT 97.20% / 96.9%** — идентично r6 (контексты `for/if`, `%%F` и т.п.).
- **CSV 94.46%** — oracle `rainbow_csv` красит колонки по индексу (класс n/a),
  движок — по синтаксису полей; class 100%, FN 0.

## Команды

```bat
python -I tools/make_lex_a_golden.py
build\test_brd_lex_a.exe
set LEX_A_GOLD_DEBUG=1 && build\test_brd_lex_a.exe   :: построчные диффы
```
