# Приёмка обновления на HTTPS-стенде (2026-12-25)

**Статус: PASS по двум сценариям** — отказ при испорченной подписи и полный
happy path 0.3.3 → 0.3.4. Прогон в одноразовом клоне Hyper-V
`updstand-20261225-013542-01` (win11-24h2), реальные клики не использовались:
диалоги прогонялись сообщениями `WM_COMMAND`/`TDM_CLICK_BUTTON` из
гостевой сессии, сервер — локальный HTTPS-стенд.

## Стенд

- Клиент: `ReleaseStatic` 0.3.3 с **тестовым** ключом (публичный блоб вшит в
  временную сборку) и прошитым URL стенда
  `https://localhost:8443/api/releases`.
- «Новая» версия: `ReleaseStatic` 0.3.4 (реальный ключ в exe; для payload это
  неважно), манифест подписан тестовым ключом через `tools/sign_manifest.ps1`.
- Сервер: `guest_server.ps1` в госте, самоподписанный сертификат `localhost`
  в `LocalMachine\My`/`Root`, `netsh sslcert/urlacl`, `HttpListener`.
- Артефакты вне git: `C:\HyperV\WinRT\projects\updatestand`
  (`client-0.3.3.exe`, `new-0.3.4.exe`, `root\`, `cert\`, `run-failure\`,
  `run-happy\`).

## Отказ: испорченная подпись

Подпись в стенде заменена 64 нулями; клиент 0.3.3, папка пользователя.

```
13:57:05 INF update: on disk 0.3.3
13:57:05 INF update: check started
13:57:05 ERR update: manifest rejected (v0.3.4)
```

Версия на диске осталась **0.3.3**, `.old-*` не появился, установка не
началась. Диалог ошибки — `Could not check for updates: the update v0.3.4
failed verification.` с кнопками `Release page`/`Close`.

## Happy path: 0.3.3 → 0.3.4

```
14:00:58 INF update: on disk 0.3.3
14:00:59 INF update: check started
14:00:59 INF update: manifest v0.3.4 verified
14:00:59 INF update: v0.3.4 available
14:01:00 INF update: installed v0.3.4
14:01:00 INF update: install complete
14:01:00 INF update: installed 0.3.4, restart required
```

- Диалог обновления: `You have 0.3.3. Version 0.3.4 is available.`, notes из
  маркерной секции, кнопки `Update`/`Cancel`/`Release page`.
- На диске: `bred4.exe` 6 736 896 Б с `VERSIONINFO` **0.3.4**;
  рядом `<exe>.old-<hex>` (старая 0.3.3).
- Новый запуск: `INF update: on disk 0.3.4` — установленный бинарник работает.
- Очистка `.old`: следующий старт удалил `<exe>.old-*` (проверено: остался
  только `bred4.exe`).
- Скриншоты диалогов: `C:\HyperV\WinRT\projects\updatestand\run-happy\shots`
  (`01..03`). На снимках поверх диалога висит системный error-диалог
  `MSVCP140D.dll not found` — артефакт более ранней **Debug**-попытки в этом же
  клоне, к продукту отношения не имеет.

## Ограничения прогона

- Ключ **тестовый**: реальная цепочка (attestation + подпись настоящим ключом)
  проверяется на первом настоящем релизе 0.3.4 → 0.3.5.
- Папка пользователя, без UAC; ветка elevation (Program Files) и отмена UAC
  ещё не прогонялись.
- Смена пункта меню на `(restart required)` подтверждена логом, визуально не
  снималась.
- Остальные отказы (чужой `sha256`, не-PE, 404, даунгрейд, отмена, нет места)
  не прогонялись.

## Следующие шаги

1. Прогон в `C:\Program Files\Bred4` с WMI-одобрением UAC и отменой.
2. Отказы по чек-листу §15.2 спеки на этом же стенде.
3. Визуальная проверка `(restart required)` и `.old-*` в `Program Files`.
