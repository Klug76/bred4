## 2026-11-13 — invalid-класс в палитре (этап 0)

**Проблема.** A-тир уже отдаёт `invalid.*` → kind 15 (JSON `expected-*-separator`, HTML `unexpected-equals-sign`/`bad-angle-bracket`, XML `bad-ampersand`), но рендер их не показывал: `style = kind + 1 = 16`, `slot = style - 2 = 14`, `BRD_LEX_SYNTAX_COUNT = 14` → `slot < syntax_count` ложно → обычный цвет текста.

**Фикс.** `BRD_LEX_SYNTAX_COUNT`/`BRD_LEX_KIND_MAX` → 15, в `BrdLexKind` добавлен `BRD_LEX_K_INVALID = 15`, `_Static_assert` держит `SYNTAX_COUNT == KIND_MAX == K_INVALID`. В `win_theme.c` добавлена 15-я запись обеим темам (VS Code: light `#cd3131`, dark `#f44747`). Массивы кистей, PNG-палитра и `syntax_count` подхватили macro; B-тир kind 15 не эмитит, генератор/блобы не менялись.

**Ассеты.** Новые `assets/acceptance/invalid_tokens.json|html|xml`: `lex:`-строки уже красные (kind 15), `struct:` (trailing/missing comma, чужой closing) — пока обычные, это этапы 1–3. XML `--` в комментарии не помечается: правило с begin без end скипается генератором. README обновлён.

**Тесты.** `lex_a_flat.grammar_invalid_class` (kind 15 для JSON/HTML/XML, валидный `&amp;` — не 15); `render.invalid_token_style` (style 16 доезжает до глифов); `render.theme_invalid_color` (палитра обеих тем). `test.bat fast` 49/49, `gate.bat` 50/50 + perf 3/3. Golden не менялись. Ручная GUI-приёмка ассетов — за автором.
