# Чек-лист: mac end session + recovery (ручная приёмка) — 30.11.2026

Проверяет то, что не покрывается headless-тестами: реальные logout/shutdown/
restart (`kAEQuitReason`), Dock Quit, fast user switching и диалоги `NSAlert`.
План и отклонения — `docs/notes/plan_mac_end_session_2026-11-30.md`; реализация
— `RecoveryStore.swift`, `QuitPolicy.swift`, `RestorePolicy.swift`,
`MacSession`/`AppController`. Автотесты: `test_recovery_mac`,
`test_session_mac`, `fs_policy_mac`, `test_hermetic`.

## 0. Безопасность

- [ ] Реальный logout/shutdown завершит **всю сессию**: сохранить работу в
      других приложениях.
- [ ] Проверка идёт на машине автора; приложение запускается с изолированными
      `CFFIXED_USER_HOME` и `BRED4_RECOVERY_DIR`, реальный
      `~/Library/Application Support/Bred4` не трогается.
- [ ] Закрыть посторонние экземпляры bred4: `pgrep -fl Contents/MacOS/bred4`
      (пусто). Чужой экземпляр не убивать по имени образа — только по PID.

## 1. Подготовка

```sh
TMP=$(mktemp -d /tmp/bred4-end.XXXXXX)
mkdir -p "$TMP/home" "$TMP/rec"
printf 'line1\nline2\n' > "$TMP/live.txt"
```

```sh
# все команды — из корня репозитория
./build.sh Debug
open -n --env "CFFIXED_USER_HOME=$TMP/home" \
        --env "BRED4_RECOVERY_DIR=$TMP/rec" \
        build/bred4.app --args "$TMP/live.txt"
pgrep -fl "Contents/MacOS/bred4"
```

- [ ] Debug собрался, тесты зелёные (гейт — `ctest --test-dir build -LE perf`).
- [ ] Окно `live.txt`, статус `Ln 1, Col 1   UTF-8   LF`.
- [ ] `ls "$TMP/rec"` пуст (документ чистый).
- [ ] `open -n --env …` даёт ровно один процесс. Прямой запуск
      `Contents/MacOS/bred4` из Bash-инструмента может создать лишний
      LaunchServices-инстанс без env — так не запускать.

Журнал:

```sh
/usr/bin/log show --last 10m --predicate 'subsystem == "com.bred4.app"' \
  --style compact | grep -E "quit reason|recovery|flo exit"
```

(`log` в zsh — встроенная math-функция, только `/usr/bin/log`.)

Контейнер:

```sh
ls -la "$TMP/rec"
xxd -l 8 "$TMP"/rec/*.brd        # ожидается "MCR4 0200" (v1 до 14.12 — 0100, читается)
```

## 2. Быстрый шов session end (до реального logout)

Проверяет классификатор и синхронный flush без завершения сессии.

```sh
open -n --env "CFFIXED_USER_HOME=$TMP/home" \
        --env "BRED4_RECOVERY_DIR=$TMP/rec" \
        --env "BRED4_QUIT_REASON=rlgo" \
        build/bred4.app --args "$TMP/live.txt"
```

- [ ] Ввести маркер (латиницу; в русской раскладке `⌘Q`/`⌘S` через keystroke
      не доходят — Quit брать из меню приложения).
- [ ] Меню bred4 → **Quit bred4**. Диалога Save/Cancel/Don’t Save нет.
- [ ] Процесс завершился, `live.txt` на диске не изменился.
- [ ] Контейнер `rec-*.brd` существует.
- [ ] В логе: `quit reason: logout session-ending=true`, `flo exit: 0 live
      blocks`.
- [ ] Relaunch без `BRED4_QUIT_REASON` → prompt «Unsaved changes were
      recovered.» → Restore → документ dirty → Save → файл получил маркер,
      контейнер удалён.

## 3. Реальный logout

Перед каждым пунктом: запуск с изолированным env (как в §1); маркер — любой
текст, которого нет на диске.

| # | Сценарий | Ожидание |
|---|----------|----------|
| 3.1 | Чистый документ → Apple menu → Log Out | Приложение выходит без prompt; контейнера нет; в логе `quit reason: logout session-ending=true` |
| 3.2 | Ввод → подождать 4 с (debounce) → Log Out | Контейнер уже на диске; выхода-блокировки нет; после входа контейнер на месте |
| 3.3 | Ввод → сразу Log Out (< 3 с) | Сработал session-end flush: после входа контейнер на месте, `live.txt` не изменён |
| 3.4 | Log Out, затем снова войти и relaunch с тем же путём | Prompt Restore/Discard/Cancel; Restore → маркер в буфере, dirty; Save → файл на диске с маркером, контейнер удалён |
| 3.5 | Prompt → Discard | Контейнер удалён, загружена дисковая копия, документ чистый |
| 3.6 | Prompt → Cancel | Контейнер остаётся, приложение показывает дисковую копию; следующий запуск снова предлагает Restore |

- [ ] loginwindow не показал «bred4 мешает завершению» ни в одном пункте.
- [ ] После реального logout в логе ровно один `quit reason: logout
      session-ending=true`; `flo exit: 0 live blocks`.
- [ ] `live.txt` не менялся до явного Save.

## 4. Shutdown

- [ ] Apple menu → **Shut Down…** → подтвердить; приложение не блокирует
      завершение, диалога нет.
- [ ] В логе `quit reason: shutdown session-ending=true`.
- [ ] После включения: контейнер на месте, `live.txt` не изменён; relaunch —
      Restore → маркер → Save → контейнер удалён.

## 5. Restart

- [ ] Apple menu → **Restart…** → подтвердить; диалога нет.
- [ ] В логе `quit reason: restart session-ending=true`.
- [ ] После перезагрузки: контейнер на месте; Restore/Save проходят как в §3.4.

## 6. Fast user switching (не завершение)

- [ ] С dirty-буфером: Apple menu → **Lock Screen** / Switch User.
- [ ] Приложение остаётся в процессах (`pgrep`), контейнер перезаписан при
      resign-active (мгновенно, не через 3 с).
- [ ] В логе нет `quit reason`/`flo exit`.
- [ ] Вернуться в сессию: буфер и каретка на месте, приложение не спрашивает
      Restore.

## 7. Обычный Quit / Dock Quit / Close

- [ ] Dock → Quit (или меню → Quit) с dirty: prompt Save/Cancel/Don’t Save;
      в логе `quit reason: none session-ending=false`.
- [ ] **Cancel** → приложение живёт, контейнер остаётся.
- [ ] **Don’t Save** → приложение вышло, контейнер удалён; no-arg relaunch не
      предлагает Restore.
- [ ] **Save** → файл записан, контейнер удалён.
- [ ] Закрыть окно `⌘W` с dirty → тот же prompt; Don’t Save → окно и
      приложение закрылись, контейнер удалён.

## 8. `kAEQuitAll`

- [ ] Реальный logout/shutdown → посмотреть строку `quit reason: …`.
      `kAEQuitAll` сейчас **не** session end (может быть пользовательский Quit
      All): если loginwindow реально присылает `quit-all`, решить, менять ли
      классификатор.
- [ ] Шов классификатора: `BRED4_QUIT_REASON=quia` + Quit → ожидается обычный
      prompt (не session end). Это проверка политики, не реального события.

Ожидаемые строки:

| Событие | `quit reason` | session-ending |
|---|---|---|
| Log Out | logout | true |
| Shut Down | shutdown | true |
| Restart | restart | true |
| `⌘Q` / Dock Quit | none | false |
| `kAEQuitAll` | quit-all | false (пока) |
| Fast user switch | нет quit | — |

## 9. Ветки диалогов, недоступные автоматизации

AX-кнопки `NSAlert` (Save Over, Don’t Save) через System Events не нажимаются
(пустые имена, `AXPress`/click по индексу не срабатывают) — только вручную.

- [ ] Есть контейнер для пути; файл на диске изменён → relaunch с путём →
      расхождение: «The file has changed on disk since the unsaved changes
      were captured.» + Restore Buffer / Open from Disk / Cancel.
- [ ] **Open from Disk** → контейнер удалён, загружена чистая дисковая копия
      (Save disabled).
- [ ] **Restore Buffer** → dirty; первый Save → changed-конфликт
      (Cancel / Reload from Disk / Save Over) — это ожидаемо.
- [ ] **Save Over** → файл получает содержимое буфера, контейнер удалён.
- [ ] **Reload from Disk** в том же конфликте → файл не меняется, контейнер
      удалён, документ чистый.
- [ ] **Don’t Save** в обычном Quit → контейнер удалён; no-arg relaunch не
      предлагает Restore.

## 10. Жизненный цикл снимка

- [ ] Ввод → через 3 с контейнер есть.
- [ ] Undo к сохранённому состоянию → через 3 с контейнер удалён.
- [ ] Save → контейнер удалён сразу.
- [ ] Reload / Reload As → контейнер удалён (после успешной загрузки).
- [ ] Уход в фон (Finder) → контейнер перезаписан меньше чем за 1 с.
- [ ] Clean-документ + уход в фон → контейнера нет.

## 11. Ограничения и известные свойства

- Автоснимок по таймеру — до 16 MiB текста; forced (resign/power-off/session
  end) — до 64 MiB. Выше — строка `recovery: skipped N bytes` и пропуск.
- Мульти-инстанс: на старте восстанавливается самый новый валидный контейнер;
  остальные остаются лежать.
- Путь из заголовка контейнера не `stat`-ится; конфликт с диском всплывает на
  первом Save (для no-arg restore). Для requested-пути stat идёт сразу.
- Битый/чужой контейнер переименовывается в `.bad`, не удаляется.
- Снимок не содержит undo/выделение/split; после Restore история пустая.

## 12. Уборка

- [ ] Приложение закрыто (Quit/по PID); `pgrep -fl Contents/MacOS/bred4` пуст.
- [ ] `rm -rf "$TMP"` (сначала глазами проверить, что это именно temp-каталог).
- [ ] Реальный `~/Library/Application Support/Bred4/Recovery` не получил новых
      файлов от этого прогона (env override работал).
- [ ] `git status` чистый (кроме намеренно untracked файлов).

Критерий готовности: §2–§8 пройдены без блокировки logout, все dirty-сценарии
оставляют контейнер, Restore/Save его удаляют, обычный Quit и Don’t Save
работают как раньше.

## Результаты 07.12.2026 (CUA, изолированный env)

Изолированный запуск: `CFFIXED_USER_HOME=/tmp/bred4-end-2026-12-07/home`, `BRED4_RECOVERY_DIR=/tmp/bred4-end-2026-12-07/rec`, файл `live.txt`; реальный `~/Library/Application Support/Bred4/Recovery` пуст и не тронут; temp-каталог удалён.

**Пройдено.**
- §1/§2: clean → контейнера нет; magic `MCR4 0100` подтверждён (rlgo-шов, debounce и kill -9 → Restore → Save пройдены 30.11).
- §7: Quit с dirty → Save/Don't Save/Cancel; Don't Save → выход, контейнер удалён, файл не изменён; Save → файл записан, контейнер удалён, `flo exit: 0`.
- §9: disk-changed prompt: Open from Disk → контейнер удалён, дисковая копия; Restore Buffer → dirty; Save → changed-conflict: Save Over → файл получил буфер, контейнер удалён; Reload from Disk → файл не изменён, контейнер удалён, документ чист. Кнопки NSAlert через CUA/AX доступны (System Events их не видел).
- §10: debounce 3 с → контейнер; undo к saved → удалён; Save → удалён сразу; Reload (dirty → Don't Save) → удалён; clean + фон → контейнера нет; dirty + фон → снимок сразу.
- §8 (шов): `BRED4_QUIT_REASON=quia` + Quit → обычный dirty-prompt, лог `quit reason: quit-all session-ending=false`; Cancel оставляет приложение и контейнер.

**Осталось за автором.** §3–§6 (реальный logout/shutdown/restart, fast user switching), реальное поведение `kAEQuitAll` при logout.

**Наблюдения CUA.** Привязка `getApp` к уже завершившемуся приложению перезапускает его (LaunchServices) — после Quit не биндиться; AX-дерево закрытого меню отдаёт устаревшие enabled-состояния (проверять по раскрытому меню).
## Результаты 11.12.2026 (реальный logout)

- §3.2/§3.4: dirty-буфер → автоснимок `rec-6383-…brd` (227 Б, `MCR4 0100`) → Log Out без диалога → `quit reason: none session-ending=true (workspace power off)`; `live.txt` не изменён; relaunch → Restore → Save → маркер в файле, контейнер удалён.
- §6: Fast user switching — процесс **7323** жив, контейнер `rec-7323-…brd` (239 Б) обновлён, `MARKER-FUS-1` внутри снимка, диск не изменён, `quit reason`/`flo exit` нет; Save → маркер в файле, контейнер удалён.
- §3.5 Discard: снимок `rec-7559-…brd` (255 Б, `MARKER-DISCARD-1`) → prompt → Discard: контейнер удалён, загружена дисковая копия без маркера.
- §3.6 Cancel: снимок `rec-7611-…brd` (254 Б, `MARKER-CANCEL-1`) → Cancel: контейнер остался, дисковая копия без маркера; следующий запуск снова дал prompt, Discard удалил контейнер.
- §4 Shutdown: PID 7784, `MARKER-SHUTDOWN-1` → без диалога, лог `quit reason: none session-ending=true (workspace power off)`, `flo exit: 0`; survival контейнера не проверен — стенд был в `/tmp`, macOS 27 очистил его при загрузке.
- §5 Restart: persistent `~/bred4-end-restart-2026-12-11`, PID 1382, `MARKER-RESTART-1` → reboot без диалога, лог `quit reason: none session-ending=true (workspace power off)`; контейнер `rec-1382-…brd` (252 Б) пережил reboot, `live.txt` не изменён; relaunch → Restore → Save → маркер в файле, контейнер удалён.
- Найден и исправлен дефект: quit AppleEvent без `kAEQuitReason`; session-end теперь также по `NSWorkspace.willPowerOffNotification` (`67ca443`).
- Осталось: §8 реальный `kAEQuitAll`.

## Результаты 14.12.2026 (§8 закрыт)

- Системный logout/restart/shutdown не присылает `kAEQuitReason`: `loginwindow` шлёт `willPowerOffNotification` и стандартный quit без атрибута (`reason == nil`); подтверждено реальным logout 14.12 (`workspace: power off` → `quit reason: none session-ending=true (workspace power off)`) и справкой `docs/notes/macos-quit-events.md`. Реальный `kAEQuitAll` в `applicationShouldTerminate` AppKit-приложения не приходит; reason-ветка остаётся резервной для внешних отправителей, шов `BRED4_QUIT_REASON=quia` проверяет классификатор (обычный prompt, `session-ending=false`). Пункт закрыт как не требующий системного триггера.
