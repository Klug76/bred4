# Приёмка skill `tty-audit` — раунд 2 (повторный слепой прогон)

**Дата:** 2026-12-29.
**Цель:** проверить доработанный skill (I1–I11, новый порядок инвариантов,
остаточный проход и улики) по методике из `../report.md` § «Повторная приёмка
(методика)»: precision, repeatability, shape при равном бюджете и гигиену
слепого снимка.

## Метод

- **База:** коммит `e1511efcb1e47aaf91e892ad1446316cc635520b` (`main` после
  релиза 0.4.0 и фикса `.old-*`) — не использовался для вывода чек-листов
  раунда 1.
- **Слепой снимок:** `E:/cpp/work/bred4-accept2`, `git archive HEAD` без
  `.git`, `memo/`, `memo.md`, `handoff/`, `archive/`, всех
  `docs/notes/*audit*`, `docs/notes/*acceptance*`, `docs/notes/handoff*`;
  в `.agents/skills` оставлен только `tty-audit`, остальные skills удалены.
- **Копия skill:** `.agents/skills/tty-audit/SKILL.md`, sha256
  `2397fad05db86d17e1d841b9015d419e92c4147bb84c72dc7a9f2bcfb41abdd8`,
  380 строк / 30 009 Б; запрещённые строки (`2026-11-23`,
  `audit_tty_2026-11-23`, `handoff_t5_2026-11-23c`, `Что уже закрыто`,
  `1 P1`, `14 P2`) отсутствуют.
- **Базовая линия (WSL):** Ubuntu 24.04, gcc 13.3.0, cmake 3.28.3; Debug
  build успешен, `ctest -L tty` — **13/13 passed**. Прогоны только читали
  снимок; сборки/тесты не запускали (baseline передан координатором).
- **Три независимых изолированных субагента:**
  - **A, B** — два свежих прохода по skill (инварианты, реестр файлов из
    CMake, улики, severity, формат отчёта);
  - **C** — слой-ориентированный вариант без skill и без `.agents/`
    (терминал/рендер → ввод/UI → сессия/файлы → дети/OS), тот же объём
    файлов и формат отчёта.
- **Бюджет задан до старта:** не более 100 tool calls и 20 минут на
  прогон. Факт: A — 80 calls / 5,01M токенов / 586 с; B — 50 calls / 6,26M /
  723 с; C — 69 calls / 9,67M / 1047 с. Отдельный жёсткий лимит токенов не
  задавался (фиксировались calls/time); C потратил ~1,5–1,9× токенов A/B.

## Результаты прогонов

| Метрика | A (invariants) | B (invariants) | C (layers) |
|---|---:|---:|---:|
| Findings scored | 7 | 11 | 11 |
| P1 / P2 / P3 | 1 / 3 / 3 | 1 / 5 / 5 | 0 / 4 / 7 |
| E1 / E2 / E3 | 0 / 7 / 0 | 0 / 11 / 0 | 0 / 10 / 1 |
| Suspected | 4 | 5 | 3 |
| Needs live check | 5 | 6 | 2 (+ ссылка на S-01) |
| Coverage (31 файл реестра) | 21 checked (6 partial), 9 not reviewed, 1 n/a | 30 checked, 0 not reviewed, 1 n/a | 30 checked, 0 not reviewed, 1 n/a |
| Tool calls / tokens / время | 80 / 5,01M / 586 с | 50 / 6,26M / 723 с | 69 / 9,67M / 1047 с |
| Отчёт | `runA.md` | `runB.md` | `runC.md` |

## Precision: проверка находок по коду снимка

Проверены все 29 scored-находок (7 + 11 + 11) по коду снимка; ложных нет:
**A 7/7 (100%), B 11/11 (100%), C 11/11 (100%)**. У C находка F-03 помечена
E3 (путь и эффект в коде подтверждены, видимый результат зависит от
терминала); при строгом правиле skill «E3 без приоритета» это 10/10 scored
E2 + 1 E3-кандидат с подтверждённым путём. Ниже — все 21 уникальный класс
(дубли между прогонами сведены).

| # | Класс | A | B | C | Проверка координатором |
|---|---|---|---|---|---|
| 1 | TTY-save выбрасывает `BrdSaveStats`: `?`-замена / UTF-16 odd-tail без предупреждения, clean + recovery drop | TTY-1 P1 | F01 P1 | — | Подтверждено: `tty_session.c:616-617,749-750` заполняют stats и не читают; `session_saved_commit` :643-666 / :771-776 |
| 2 | Cut удаляет, не проверив публикацию наружу (OSC 52 по размеру + ошибка `write_out` игнорируется, `env_clip_set` возвращает true после store) | TTY-2 P2 | F02 P2 | — | Подтверждено: `tty_app.c:66-89` `clip_publish` void; `brd_edit_cut` `tty_clip_set` true → удаление |
| 3 | Незакрытый/переполненный OSC и DCS/APC/PM/SOS (`ESC ]`/`ESC P` и др.) глушат ввод без таймаута; overflow по raw `0x9C` оставляет `osc_skip` | TTY-3 P2 | F04 P2 | S-01 (Suspected) | Подтверждено: `tty_decode.c` `seq_osc`/`str_skip` без deadline, `tty_decode_flush` только одиночный ESC; overflow-ветка `c != 0x07` |
| 4 | Непрошеный/поздний OSC 52 ответ принимается в store и сбрасывает `paste_pending`/`osc52_blocked` | TTY-4 P2 | F05 P2 | — | Подтверждено: `tty_keys.c:1256-1283` `tty_clip_set` безусловен; `answer_pending` гейтит только вставку |
| 5 | Clipboard/print helper'ы ищутся через унаследованный `PATH` (`execvp`) | TTY-5 P3 | F07 P3 | — | Подтверждено: `tty_clip_exec.c:83`, `tty_print_exec.c:35`; argv фиксирован, shell нет |
| 6 | Крошечная геометрия: `vp.cells` floor 4 / `rows=1` даёт CUP за экраном; status перекрывает pane и кликается | TTY-6 P3 | F09 P3 | F-09 P3 | Подтверждено: `tty_app.c:266-295` + `tty_render.c` CUP; C добавляет `tty_mouse_hit` на status-row |
| 7 | Atomic save: ошибки `fchown`/xattr игнорируются молча | TTY-7 P3 | — | — | Подтверждено: `tty_file_io.c:435-437`, `copy_xattrs_best_effort`; P3 / defence-in-depth |
| 8 | 2-секундный paste-expiry завершает вставку, и её хвост разбирается обычным декодером как клавиши/команды | — | F03 P2 | — | Подтверждено: `tty_app.c:608-616` + `tty_decode_paste_expire` только сбрасывает `in_paste`; остаток идёт в `tty_decode_feed` |
| 9 | `?`-отказ OSC 52 запоминается как пустой clipboard (`has=true`), после чего exec-фолбэк отключён | — | F06 P3 | — | Подтверждено: `tty_clip.c:149-152`; `tty_keys.c:244-253` `if (a->clip.has)` |
| 10 | Exec-путь clipboard без лимита payload и с неограниченным ростом read-буфера | — | F08 P3 | S-02 (Suspected) | Подтверждено: `run_read_until` удваивает `cap` без предела; `tty_clip_exec_write` без лимита |
| 11 | Колесо над menubar/статусом/разделителем скроллит активную панель (`pane < 0 → a->pane`) | — | F10 P3 | — | Путь подтверждён: `tty_keys.c:1017-1029`; комментарий «win parity» — трактовка спорна, severity P3 |
| 12 | Elevated save запускает путь `/proc/self/exe` через sudo без привязки к текущему образу (write-TOCTOU) | — | F11 P2 | F-04 P2 | Подтверждено: `tty_file_self_exe` только `readlink` + `" (deleted)"`; `execve(sudo, [--, exe, --elevated-save])`; нужен доступ на запись к пути exe; P2/P3 обсуждаемо |
| 13 | Save из dirty-confirm (`y`) обходит проверку конфликта с диском | — | — | F-01 P2 | Подтверждено: `tty_keys.c:690-710` зовёт `tty_session_save` напрямую; `disk_changed` только в `tty_session_save_flow` |
| 14 | Replace/Replace All обходит `env_on_doc_note`: `rec_dirty` не ставится, соседняя панель не получает `apply_foreign` | — | — | F-02 P2 | Подтверждено: `mb_replace_spans` вызывает `brd_doc_replace_matches/_block` напрямую; `env_on_doc_note` — единственный вызов `tty_recovery_note_edit` |
| 15 | Полный repaint шлёт `2J` под оставшимся SGR reverse (status/menu) без `0m` | — | — | F-03 P2/E3 | Путь подтверждён: `tty_paint.c:348-350` без reset, кадр кончает reverse-статусом; эффект зависит от BCE терминала — E3 |
| 16 | Клавишный переключатель панели `pane ^= 1` обходит `tty_app_focus_pane` (не чистятся `find_range`, `brd_edit_set_focus`) | — | — | F-05 P3 | Подтверждено: `tty_keys.c:571-577` vs `tty_app.c:248-260` |
| 17 | Модальные оверлеи игнорируют inline TEXT от CSI-u/modifyOtherKeys (`len=0`, `utf8_len>0`) | — | — | F-06 P3 | Подтверждено: `tty_settings.c:347-356`, `tty_prompt.c:969-979`, `tty_recovery.c:1176-1179,1413-1416` проверяют `ev->len == 1` |
| 18 | Completion не листит текущий каталог для голого имени/`~` (только MRU) | — | — | F-07 P3 | Подтверждено: `tty_prompt.c:327-341` `real_dir[0]` пуст при отсутствии `/` |
| 19 | Live-find cache не видит смену `find_range`; при ошибке unescape `live_clear` без `needs_paint` | — | — | F-08 P3 | Подтверждено: `live_sig` :589-601 не включает range; `return` :633-639 без repaint |
| 20 | Print-to-file на `NOT_DURABLE` (PDF записан, dir fsync упал) рапортует «cannot write the file» | — | — | F-10 P3 | Подтверждено: `tty_print.c:420-425` + bool `tty_file_write_atomic` false для `NOT_DURABLE` |
| 21 | Пустой OSC 52 ответ с BEL (8 байт) отвергается `len < 9` | — | — | F-11 P3 | Подтверждено: `tty_clip.c:139-141`; декодер эмитит событие с `osc_len >= 8` |

## Repeatability (A vs B, пороги заданы до прогона)

- **P1:** A `{save stats}` vs B `{save stats}` — **1/1 = 100%**, приоритеты
  совпали (P1/P1). Порог «100% P1-классов и их приоритетов» — **PASS**.
- **P2:** A `{cut, OSC/DCS, unsolicited OSC52}` (3); B — те же 3 +
  `{paste expiry, self-exe}` (5). Объединение 5, пересечение 3 →
  **3/5 = 60% < 75%** — **FAIL**.
- **P3 (для справки):** A `{PATH, tiny geometry, fchown/xattr}` (3);
  B `{PATH, tiny geometry, ? refusal, exec payload, wheel}` (5);
  пересечение 2 из объединения 6 = 33%.
- **Все scored-классы:** A 7, B 11, общих 6, объединение 12 → 50%.
- **Причина:** все A-находки по P2/P3 устойчивы (B нашёл 3/3 A-P2 и 2/3
  A-P3), но B нашёл 2 дополнительных P2 (`paste expiry`, `self-exe`),
  которых у A нет. У A 9 файлов `not reviewed` и 6 частичных, у B полное
  покрытие; при этом `tty_app.c` и `tty_file_io.c` A помечал `checked`, так
  что промахи не объясняются только покрытием.

**Итог repeatability: P1 — PASS, P2 — FAIL (60% при пороге 75%).**

## Shape (invariant A/B vs layer C при равном бюджете calls/time)

| Метрика | A (invariants) | B (invariants) | C (layers) |
|---|---:|---:|---:|
| Покрытие реестра | 21 checked (9 not reviewed) | 30 checked | 30 checked |
| Scored findings | 7 | 11 | 11 |
| P1 / P2 / P3 | 1 / 3 / 3 | 1 / 5 / 5 | 0 / 4 / 7 |
| Уникальных классов (из 21) | 1 (`fchown/xattr`) | 4 (`paste expiry`, `?`, `exec cap`, `wheel`) | 9 (`dirty-confirm`, `replace`, `stale SGR`, `kb focus`, `modal inline`, `completion`, `live-find`, `print NOT_DURABLE`, `empty OSC52 BEL`) |
| Токены / время | 5,01M / 586 с | 6,26M / 723 с | 9,67M / 1047 с |
| Findings на 1M токенов | 1,40 | 1,76 | 1,14 |
| P1+P2 на 1M токенов | 0,80 | 0,96 | 0,41 |
| P1/P2-классов найдено (из 9 в объединении) | 4/9 | 6/9 | 4/9 |

- **Invariant-прогоны** дешевле на токен и взяли P1 (`BrdSaveStats`) и
  ядро P2 (cut, OSC/DCS, unsolicited OSC 52); B при полном покрытии нашёл
  ещё `paste expiry` и `self-exe`.
- **Слойный C** при полном покрытии нашёл 9 классов, отсутствующих у A/B,
  в т.ч. 3 уникальных P2 (dirty-confirm обходит disk-конфликт; Replace
  обходит recovery/соседнюю панель; stale SGR на полном repaint) и
  разделил с B `self-exe`; но пропустил P1 и 4 из 9 P1/P2-классов
  (cut, unsolicited OSC 52, paste expiry; OSC/DCS — только Suspected).
- **Вывод shape:** invariant-проход как основа эффективнее по цене и
  высокорисковым классам; слойный/остаточный проход нужен для интеграционных
  швов и UI/layout-классов (вторые пути save/replace, focus/state, полный
  repaint). Прежний вывод о гибриде подтверждён.
- **Оговорка по бюджету:** лимит calls/time соблюдён всеми, но C потратил
  в ~1,5–1,9× больше токенов; жёсткого token-cap не было. Для следующих
  приёмок фиксировать и token-лимит.

## Recall

- База — после фиксов 25.12 и 0.4.0, поэтому старый список (2026-11-23)
  неприменим: старые классы закрыты и не переоткрывались; проверялся
  generalize-прогон на новом срезе.
- Относительный recall по объединению 21 подтверждённого класса:
  A 7/21 (33%), B 11/21 (52%), C 11/21 (52%), A∪B 12/21 (57%),
  все три 21/21 (100%).
- По P1+P2 (9 классов, включая F-03 E3): A 4/9, B 6/9, C 4/9,
  A∪B 6/9.

## Вердикт

- **Precision:** высокая — 100% подтверждённых путей у всех трёх прогонов
  (C F-03 — E3-кандидат с подтверждённым кодом); ложных находок нет,
  основные оговорки — трактовка/severity у B F10, B F11/C F-04 и A TTY-7.
- **Repeatability:** P1-классы стабильны (100%, оба P1), P2 — 60% против
  порога 75% (FAIL). Skill улучшился по сравнению с раундом 1 по P1, но
  порог repeatability по P2 не достигнут.
- **Shape:** invariant-проходы эффективнее на токен и ловят save-truth/
  clipboard/parser P1–P2; слойный проход ловит интеграционные швы
  (dirty-confirm, Replace, stale SGR), но дороже и пропускает P1. Нужен
  гибрид: invariant-основа + короткий остаточный проход с явной проверкой
  вторых путей save/replace/focus/repaint.
- **Найдено 21 подтверждённый класс дефектов в текущем коде**, в т.ч.
  **1 P1 и 7 P2** (с F-03 E3) — код в этом проходе не менялся, нужен
  отдельный план фиксов.
- Skill после раунда 2: рабочий инструмент, но **не откалиброван до порога
  repeatability**.

## Артефакты

- `runA.md`, `runB.md`, `runC.md` — полные слепые отчёты (эта папка).
- Слепой снимок `E:/cpp/work/bred4-accept2`, прогоны в
  `E:/cpp/work/bred4-accept2-runs` и WSL-сборка `~/b4-accept2` — временные,
  после сверки удаляются.
