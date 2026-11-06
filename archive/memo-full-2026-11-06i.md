## 2026-11-06 — r6: round 3 (trie в VM, direct lookbehind, XML begin, статика)

**Профилирование.** Добавлены `--profile` в `rt.c` и `prog_sources*.txt` в генераторе (prog id → роль/паттерн): счётчики VM-lookbehind по инструкциям, bt по программам, rule attempts/hits, hit rate LB-кэша. Подтверждено: горячие JS/CSS/TS-lookbehind — многовариантные (`^await|[^id]await|return|…`), а не «широкие».

**Lookbehind.** Новый `OP_LOOK_SET`: генератор раскладывает `Look(lb)` в альтернативы фиксированной ширины (литералы/классы/`^`-якорь/ограниченные повторы, до 48 альтернатив, ширина ≤16), рантайм сравнивает назад от `pos`, tail-byte prefilter одним mask-lookup, кэш `(set,pos)` на 14 бит с epoch. VM-lookbehind JS/CSS/TS/MD → **0**; у C# осталось 13 134 попытки (широкий/несвязываемый остаток). JS: 2.04M direct-вызовов, кэш 30% hits.

**XML begin-backref.** `(?=(\s[^>]*)?></\2>)` распознаётся генератором и заменяется `OP_XML_EMPTY_TAG`; для правила `meta.tag.no-content` в no-caps работает специализированный матчер всего begin (`sk=6`), в full — он же с заполнением begin-захватов 1–5 (`sk=7`). XML bt 676 504 → **0**, class agreement XML 76.9 → 77.5%.

**Trie в VM.** Ordered alternation (не longest): `Prog.simple_kind=4`, `TrieProg` (trie, lb-set, tail-mask, flags), `TrieNode.word_id` + таблица длин; побеждает слово с минимальным индексом среди прошедших tail-условие. Покрыто 11 уникальных правил (CSS property/color/font/keyword-списки, BAT commands, PHP constants и др.). BAT в no-caps 9.4 → **21.0** МБ/с; в full 7.7 → 14.8. CSS/PHP в корпусе не горячие (PHP-корпус не входит в `source.php` из-за root-only injections).

**Статические таблицы.** PE RCDATA-ресурс (`static_tables.rc`, `build_static.bat [nocap]`, `-DSTATIC_TABLES`): `rt_o2_static_nocap.exe` без `programs.bin`. Загрузка 2.43 → **0.09 мс**; MB/s в пределах шума (JSON 28.9 vs 30.2, XML 42.4 vs 43.3, BAT 21.6 vs 21.0, CSS 2.4 vs 2.3, JS 1.7 = 1.7). Вывод: разрыв JSON 29.9 vs r5 51.8 — не лоадер/бинарь, а общий движок (captures/while/VM).

**Debug-оптимизации.** Отложенная инициализация `mcaps` (не memset'ить 512 Б на каждый неудачный rule attempt; для simple-путей — только при push), `memset`/`memcpy` вместо 128-итерационных циклов слотов, выравнивание секций таблиц по 64 Б.

**Release (full / no-caps).** JSON 25.1/30.2, XML 33.4/**43.3**, INI 10.2/17.7, HTML 36.7/35.8, CSS 1.8/2.3, JS 1.2/1.7, TS 1.2/1.7, C# 1.3/2.1, PS 5.4/6.0, MD 1.6/1.8, BAT 14.8/**21.0**, PHP 34.4/33.7, CSV 1.7/4.0 МБ/с. Debug (full/no-caps): JSON **13.5/15.1**, XML **16.4/19.2**, INI 7.3/9.7, HTML 16.9/16.3, JS 0.8/0.9, CSS 1.0/1.1, TS 0.7/0.8, C# 0.8/1.1, PS 2.6/2.8, MD 1.0/1.1, BAT 9.0/10.9, PHP 15.5/13.7, CSV 1.2/1.7.

**Кадр 50 строк Debug, full/no-caps, мс.** JSON 0.153/0.137, INI 0.070/0.050, XML 0.156/0.130, HTML 0.070/0.066, CSS 1.297/1.141, JS 0.474/0.373, TS **1.810/1.522**, C# 0.373/0.281, PS 0.356/0.327, MD 0.895/0.853, BAT 0.081/0.067, PHP 0.048/0.046, CSV 1.698/1.112. **Все 13 языков ≤2 мс — кадровый гейт Debug закрыт.**

**Approx 8 КБ (Debug/Release, мс).** JSON 0.461/0.246 full, 0.395/0.210 no-caps, 0.228 static Release — JSON PASS. JS 11.59/6.10 full, 10.20/4.88 no-caps, 4.90 static Release; JS 32 КБ 119.3/55.95 full, 115.5/51.41 no-caps — JS fail (полная грамматика; нужна упрощённая approx-грамматика).

**Таблицы.** full 6 115 528 Б (code 331 531, progs 10 451, rules 53 724, states 2 502), no-caps 6 029 696 Б (324 595/10 449/53 724); round 2 было 6.22/6.13 МБ, код сократился на ~20k инструкций за счёт trie. Глобально 4 МБ — fail; per-language оценка (states·108+rules·16+progs·58+ins·12): MD ≤1.6 МБ, PHP 0.77, C# 0.49, HTML 0.46, JS/TS 0.20, CSS 0.094, BAT 0.016 — split обязателен. Стеки ≤5 574, max depth 256 (TS/C#/PS), overflow 0. Покрытие не изменилось: JSON 99.39, XML 99.52, BAT 97.20, C# 93.60, JS 92.98, INI 87.39, PS 85.73, HTML 73.55, MD 60.86%.

**Вердикт H0.** Закрыты: кадр Debug ≤2 мс (все языки), Debug JSON/XML ≥10, approx JSON ≤1 мс. Не закрыты: Release ≥50 (max HTML 38.6/PHP 34.4/XML 43.3 no-caps), Debug INI ≥12 (9.7), approx JS ≤1 мс (10.2), глобальные таблицы ≤4 МБ (6.03–6.12). Остаток — per-rule Pike-VM/captures в JS/TS/CSS/MD, MD-backrefs (810k bt) и отсутствие `captures.*.patterns`, PHP root-only injections. Отчёт дополнен §14 (`lex_probe1/r6_runtime/report.md`); README, handoff_t7_t10, plan_t7_t10 обновлены.

**Не трогал.** Код bred4, SVN, `bred4.exe`; правки только в `lex_probe1` и доках.
