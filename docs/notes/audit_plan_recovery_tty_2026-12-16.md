# Аудит плана tty-recovery: TCR4 v1

Дата: 2026-12-16. План: `plan_recovery_tty_2026-12-16.md`. Независимый
статический аудит по коду (`tty_app/session/file_io/menu/render/keys`,
`brd_snapshot`, `brd_edit_core`, win/mac recovery как референсы), без сборки
и правок. Вердикт: **approve-with-changes** — архитектура и границы верны,
но до реализации обязательны P1: порядок cleanup/claim, лимиты и безопасность
путей, гонка restore, повтор записи после ошибки, флаг `recovered`.

## Подтверждено

- `brd_doc_snapshot`/`brd_doc_from_snapshot_ex` — готовый общий формат
  (`BDR4` v2, CRC, аудит строк); контейнеру остаётся заголовок. Snapshot
  хранит encoding/BOM/binary/paste_eol/mixed_eol и per-line EOL, поэтому
  текст и EOL восстанавливаются без перекодирования.
- `brd_doc_from_snapshot` **не** ставит `has_saved`/`saved_state_id` (это
  делает `brd_doc_mark_loaded` только в `tty_session_open_file_enc`), значит
  `brd_edit_dirty(doc, true)` на восстановленном документе даёт `true` —
  механика mac (`saved_once = recovered`) переносится без правок ядра.
- `brd_edit_dirty` короткозамыкается на `has_saved`: после первого Save
  восстановленный буфер становится clean, `recovered` можно не сбрасывать.
- `tty_app_install` — единственная точка смены документа (open/reload/new/
  restore), в ней же безопасно дропать собственный контейнер; при `doc ==
  NULL` она выходит до подмены, значит drop надо ставить после проверки.
- `TtySession` уже хранит path/encoding/bom/eol_policy/lang/lang_manual/disk;
  view снимается `brd_edit_capture_persist`, ставится
  `brd_edit_restore_persist`; порядок «restore view → `tty_scan_prime`»
  совпадает с open.
- Каталог `state.lock`/`mru.ini` и FS-policy уже устроены так, что новый
  модуль обязан ходить только через `tty_file_*`; добавление обёрток —
  штатный путь (`check_fs_policy_tty.cmake` ищет и сырые вызовы, и имена
  обёрток вне списка владельцев).
- `tty_app_init` вызывается без экрана; prompt/list требуют alt-screen,
  поэтому разделение `startup_prepare` (до) и `startup_begin` (после) верно.
- `g_sig_quit`/`g_sig_stop` — «флаг + store», запись в обработчике
  запрещена; flush в `tty_app_iterate` — единственный async-safe путь.
- `ttyscan`/`app_idle_ms` не мешают: 120 мс слоу-идл даёт задержку снимка
  ≤120 мс, что укладывается в окно 3 с.

## P1 — исправить план до реализации

**P1.1. Порядок cleanup и claim, иначе cleanup удалит свой же lock.**
План: claim в `tty_app_init`, `startup_prepare` делает cleanup. Cleanup по
правилу «`.lock` без контейнера удалить» увидит только что созданный lock
нашего процесса (контейнера ещё нет) и удалит файл, на который мы держим
`flock`. После этого наш живой контейнер для сканера выглядит незалоченным —
другой инстанс предложит его как крашевый и сможет удалить. Исправление:
порядок `ensure dir → cleanup(now) → claim → scan`; cleanup либо до claim,
либо с явным исключением `claim.lock_path`. Тест: после `tty_app_init` файл
`<container>.lock` существует и не удалён cleanup'ом.

**P1.2. «Сигналы без лимита» противоречит cap чтения/валидации.**
В плане `snapshot_len <= 64 MiB` — это suspend-порог, а не предел формата.
Документ до `BRD_MAX_FILE_SIZE` (256 MiB) плюс line index (12 Б/строка,
до миллионов строк) даёт blob заметно больше 64 MiB; контейнер, снятый по
SIGTERM, читатель отверг бы как invalid. Исправление: 16/64 MiB — только
пороги записи; валидация/чтение — `TTY_REC_MAX_CONTAINER = 2 *
BRD_MAX_FILE_SIZE + 64 KiB` (с запасом на индекс), а `snapshot_len` сверять
с размером файла, не с порогом. Тест: контейнер с `snapshot_len` 65 MiB
(можно сжать лимит швом) читается.

**P1.3. Приватный writer/reader не должны идти по симлинкам.**
`tty_file_write_atomic` резолвит симлинк и пишет в его цель — это правильно
для пользовательских файлов и **недопустимо** для recovery: подложенный в
каталог `rec-….tcr` симлинк (или `.lock`) даст запись/чтение чужого файла.
План должен явно требовать: приватный writer — `mkstemp` рядом + `fchmod
0600` + `rename` поверх имени (rename заменяет симлинк, а не идёт по нему),
без `resolve_write_target`; приватный reader/prefix — `O_NOFOLLOW`, проверка
`S_ISREG`, отказ на не-regular. Тест: симлинк `rec-…tcr -> user.txt` не
перезаписывает `user.txt` и отвергается при чтении.

**P1.4. Гонка restore/delete между двумя инстансами.**
Сканер видит контейнер мёртвого владельца незалоченным; два стартующих
инстанса могут одновременно показать его в списке. Плана «взять источник под
lock перед restore/delete» нет. Исправление: перед `load`/`remove` взять
`LOCK_NB` на `<container>.lock` (создать при необходимости); не удалось —
обновить список и сообщить `recovery: container is in use`; удалось —
держать до конца restore (после adopt/delete). Тест: lock, взятый «другим
инстансом», не даёт restore/delete.

**P1.5. Ошибка записи не должна обнулять дедлайн.**
План: после неуспешной записи `rec_dirty` остаётся, но due/deadline
сбрасываются — тик больше не повторит попытку до следующей правки. При
read-only каталоге/ENOSPC dirty-буфер остаётся без снимка, пока пользователь
не напечатает ещё символ. Исправление: при ошибке `due = now + 3s`, deadline
не сбрасывать (жёсткий максимум продолжает действовать), notice — один раз
за сессию.

**P1.6. Флаг `recovered` и dirty-хелпер.**
Зафиксировать в плане: `TtySession.recovered` сбрасывается в
`tty_app_install` (как `saved_once`), restore ставит его после install;
`tty_session_dirty(a)` = `brd_edit_dirty(doc, saved_once || recovered)`.
Заменить **все** прямые `brd_edit_dirty(doc, s->saved_once)` (grep: keys,
render, session, тесты) — иначе статус, quit-confirm и dirty-гейты
разойдутся. Тест: после restore `M` в статусе, quit спрашивает, после Save
— нет.

**P1.7. EOL/язык после restore — через существующие точки.**
План говорит «восстановить encoding/eol/lang», но не фиксирует вызовы:
`eol_policy != BRD_EOL_NONE` → `brd_doc_set_paste_eol(doc, eol_policy)`
(как mac), язык — `auto_lang` по path/head, затем `s->lang` из header при
`lang_manual`, затем `tty_session_apply_policy` (attach syntax/diag) и только
потом `tty_scan_prime`. Без `apply_policy` восстановленный буфер останется
без подсветки/диагностики до первой смены настроек.

## P2 — внести в план

1. **Точный fixed-размер заголовка.** Таблица полей не задаёт смещения;
   writer должен собирать заголовок курсором, а reader — проверять
   `header_size == TCR4_FIXED + path_len` и `header_size <= 8192`.
   Обязателен roundtrip-тест «поле → байты → поле» с граничными значениями
   (path 4095, view flags 0, src_off UINT64_MAX, baseline missing).
2. **Scan API.** План одновременно говорит «cap-массив в store» и
   «динамический список в app». Зафиксировать одно: `tty_recovery_scan`
   аллоцирует массив (malloc/realloc), cap например 256, `out_seen` — для
   сообщения о переполнении; app освобождает. Иначе реализация начнёт
   угадывать.
3. **Два буфера при записи.** «Заголовок + snapshot в один буфер» — лишняя
   копия до 256+ MiB на signal-flush. Writer принимает два диапазона
   (header, payload) и пишет их в temp последовательно; атомарность та же.
4. **Confirm-цели.** `TTY_CONFIRM_RECOVERY_OPEN` и
   `TTY_CONFIRM_RECOVERY_DELETE` обязаны иметь явные ветки в
   `confirm_answer`, `handle_confirm` (Esc) и `status_details`; generic-путь
   `confirm_answer` иначе сохранит текущий документ/Save As. `d`-подтверждение
   возвращает в `TTY_MODE_REC_LIST`, а не в NONE.
5. **Startup и ошибка CLI.** `startup_prepare` до `enter_screen`, чтобы
   `br4 missing.txt` без контейнера по-прежнему печатал причину в stderr и
   выходил 1 до alt-screen. `startup_begin` — только после enter.
6. **Cancel в in-app vs startup** — уточнение плана верно, но его надо
   отразить в keys.md и тестами: startup-Cancel оставляет пустой документ,
   in-app-Cancel возвращает к текущему.
7. **Staleness списка.** Между scan и Enter контейнер мог исчезнуть/быть
   залочен: restore/delete обязаны обрабатывать `IO` (убрать строку, notice)
   и `in use` (оставить строку, notice), не падать и не зацикливаться.
8. **Сортировка и tie-break.** `timestamp` в секундах даёт равные значения;
   сортировать `(timestamp, session_start, name)` по убыванию, иначе «самый
   новый» недетерминирован. В списке показывать `timestamp` (время снимка),
   размер — humanized от `snapshot_len`, `untitled` для пустого/невалидного
   path.
9. **`tty_app_close`.** Освободить `rec_list.items`, снять lock
   (`have_lock` guard — тест `CloseOnZeroedApp` передаёт нулевой app, где
   `fd == 0`), best-effort unlink своего `.lock`. Контейнер не удалять.
10. **fs_policy.** Все новые обёртки — в `tty_wrappers` и в списки
    владельцев (`tty_recovery.c`); `tty_file_state_dir` — только
    `tty_recovery.c`. `test_tty_file_io` получает кейсы на каждую обёртку;
    `test_tty_recovery` — app-test (нужны app-объекты).
11. **Герметичность тестов.** `test_tty_app` — единственный бинарник с
    `tty_app_init`; в его `main` (рядом с `XDG_CONFIG_HOME`) поставить
    `BRED4_RECOVERY_DIR` в `mkdtemp`. Иначе каждый прогон создаст lock в
    реальном `~/.local/state/bred4/recovery`.
12. **Header path.** Флаг «absolute» при записи всегда true (сессия
    канонизирует путь), при чтении path без ведущего `/` или с NUL —
    трактовать как untitled, но контейнер не браковать (текст важнее пути).
13. **`brd_doc_text_bytes` и лимит.** Проверять до snapshot; после snapshot —
    фактический `snapshot_len`. Если snapshot вылез за 16 MiB — free,
    paused-notice, `due=0`; уменьшение ловится следующей правкой/undo
    (`note_edit`) и снимает paused при успешной записи.

## P3 — желательно

- `app_idle_ms` можно не трогать: 120 мс против 3 с — шум; отдельный дедлайн
  в idle усложнит цикл без пользы.
- Текст paused-сообщения и сообщения об ошибке записи — фиксированные
  английские (win/status-строка), без `strerror`.
- В списке: клик/колесо — по образцу Settings; если это раздует этап, R5
  можно закрыть клавиатурой, мышь — отдельным микро-срезом.
- После restore MRU не трогать (решение); первый Save сам сделает touch.
- Живая приёмка: `kill -TERM`, `kill -KILL` (контейнер остаётся, следующий
  старт предлагает), Ctrl+Z + `fg`, закрытие Terminal.app, два инстанса,
  restore → Save → файл, пустой редактор после Not now.
- Замерить signal-flush большого документа: одна синхронная запись в
  главном цикле, приемлемая пауза — часть приёмки этапа.

## Итог

План можно брать в реализацию после правок P1.1–P1.7 и внесения P2 в
соответствующие этапы. Границы (win/mac не трогаем, core snapshot не меняем,
worker/fork не вводим) аудит подтверждает: они согласуются с текущим кодом и
политиками.
