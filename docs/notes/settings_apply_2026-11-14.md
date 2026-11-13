# Settings dialog: Apply (14.11)

Статус: реализовано, Debug-гейт зелёный. Связанный код —
`win_dlg_settings.{h,c}`, `win_main.c`, `res/bred4.rc`, `res/dlg_ids.h`.
Предыстория настроек — `handoff_ui_polish_2026-11-05.md`.

## Решение

Вместо «без OK, всё сразу» добавлен классический **Apply/OK/Cancel**:

- **Apply** — читает текущие значения, применяет их к редактору и сохраняет
  в `settings.ini`, диалог остаётся открытым.
- **OK** — применяет финальные значения (дельту после последнего Apply) и
  закрывает диалог.
- **Cancel** — закрывает; изменения после последнего Apply отбрасываются,
  уже применённые Apply остаются (стандартная семантика Apply).

Live-apply без OK отклонён для текущего модального диалога: нет undo,
запись settings.ini на каждый клик, дорогие переприменения (40 мс lex prime,
diag rescan), а `highlight_policy_apply`/`diag_policy_apply` читают
`win_prefs_get()` — для live-preview понадобился бы draft/транзакция и
передача `const WinSettings *` во все policy-функции.

## Реализация

- В `IDD_SETTINGS` добавлена кнопка `Apply` (`IDC_SETTINGS_APPLY 2123`) между
  секциями и OK.
- `win_dlg_settings` принимает `WinDlgSettingsApply apply, void *apply_ctx`;
  диалог вызывает callback на Apply с текущим `WinSettings`.
- Чтение контролов вынесено из IDOK в `settings_collect()`; его вызывают
  Apply и OK.
- В `win_main.c` тело применения вынесено из `settings_flow` в
  `settings_apply(old, s)`: diff → `win_prefs_set` → ui/lex/diag apply.
  `settings_flow` держит `SettingsApplyState { WinSettings applied; }`;
  callback обновляет baseline только при успешном сохранении. После IDOK
  применяется дельта `settings_apply(&st.applied, &s)`.
- Ошибка save логируется; Apply не закрывает диалог, OK закрывает (как
  раньше).

## Проверка

`build.bat Debug`, `gate.bat` — **51/51 + perf 3/3**. Автотестов на сам диалог
нет; ручная проверка: Apply меняет тему/шрифт/номера строк/подсветку/
диагностику не закрывая окно; Cancel после Apply оставляет применённое и
отбрасывает последующие правки; OK применяет финальную дельту.

## Файлы

- `src/platform/win32/win_dlg_settings.{h,c}` — callback, `settings_collect`,
  Apply handler.
- `src/platform/win32/win_main.c` — `settings_apply`, `settings_apply_cb`,
  baseline.
- `res/dlg_ids.h`, `res/bred4.rc` — кнопка Apply.
