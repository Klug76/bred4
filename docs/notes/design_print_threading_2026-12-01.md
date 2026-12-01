# Threading-контракт печатной задачи (frontend B)

Дата: 2026-12-01. Контекст: выбран frontend B (план v3 §12), отчёт Probe B
`print_probe_b_2026-12-01.md`. Этот документ — развёрнутая постановка
вопроса №8 (marshal vs read-only snapshot) и принятый гибрид; детализация —
задача production-планирования (PLAN.md M8.5).

## 1. Наблюдения потоков (Probe B, tid из логов)

| Колбэк | Поток | Примечание |
|---|---|---|
| `PrintTaskRequested` → `CreatePrintTask`, опции, A4, тумблеры | UI/STA | привязан к окну |
| `SourceRequested` → `SetSource` | UI/STA | |
| `OptionChanged` | UI/STA | |
| `PrintTask.Completed` | UI/STA | `Submitted/Canceled/Failed/Abandoned` |
| `GetPreviewPageCollection`, `Paginate`, `MakePage`, `MakeDocument` | thread-pool | разные tid; `MakeDocument` живёт на пуле ~10 с (100 стр.) |

Гарантий нет: в части прогонов `Paginate` наблюдался и на STA-потоке
сессии. Рабочее допущение: **task-колбэки — на UI; data-колбэки — «откуда
угодно»**, каждый вызов может прийти на новом потоке.

Тайминги против "сколько времени поток занят": `Paginate` 0.35–1.4 мс,
`MakePage` 6–15 мс (лениво, только видимые страницы), `MakeDocument`
`AddPage` total ~284 мс + блокирующий `Close` ~10 с (100 стр.).

## 2. Проблема

Data-колбэки должны считать страницы и рисовать, но раскладка документа
(`BrdDoc` + wrap) живёт на UI-потоке (`WinSession`), а фоновый доступ к
`BrdDoc`/lex запрещён (v3 §7: «не вводим, пока не доказана безопасность»).
Отсюда выбор: marshal data-колбэков на UI-поток (M) или read-only snapshot
(S).

## 3. Модель M — marshal на UI-поток

Все document-колбэки перекидываются на UI-поток (PostMessage + ожидание
результата — COM-методы системы синхронны).

- **Плюс**: документ трогает только UI-поток; локов вокруг doc нет.
- **Минус 1 — re-entry дедлок**: система может вызвать `Paginate` прямо на
  STA-потоке; блокирующее ожидание UI-потока из STA = самозапирание.
  Нужен inline-фолбэк «уже на UI — выполнять сразу», т.е. механизм очереди
  всё равно нужен.
- **Минус 2 — UI-поток занят печатью**: `MakeDocument` + `Close` (~10 с на
  100 стр.) выполнялись бы на UI → «не отвечает» — прямое нарушение
  требований v3 §5 (печать вне UI-потока) и §7.
- **Минус 3**: UI-поток параллельно обслуживает редактор (правки во время
  открытого flyout); конкурентность задач на очереди.

## 4. Модель S — read-only snapshot

До показа UI, на UI-потоке, строится снапшот раскладки —
`brd_print_layout_create(doc, geom)` (v3 §2, owns a temp `BrdWrap`), ключ
`(content_version, BrdPrintGeom)`. Pool-колбэки читают **только**:

1. иммутабельный снапшот `BrdPrintLayout`;
2. собственные объекты печатной задачи: отдельный `ID2D1Device` + контекст,
   command lists, `ID2D1PrintControl` (чек-лист v3 §6);
3. иммутабельный `BrdPrintStyle` (`monochrome`, `page_numbers`).

`BrdDoc`/lex/`WinSession` пул не трогает. Правка документа: UI-поток
меняет `content_version` → детект на следующей правке → `task.Cancel()` +
тост (контракт v3 §1: тихая отмена + light-dismiss).

- **Плюсы**: UI свободен всё время задачи; нет re-entry дедлока на data-пути;
  соответствует уже спроектированному core-контракту `brd_print`; большие
  документы — снапшот строится до открытия UI с прогрессом/отменой (v3 §7).
- **Минусы**: память под снапшот; «слепая зона» — документ уплыл, а превью
  показывает снапшот (закрывается отменой по `content_version`);
  пересоздание снапшота возможно только на UI-потоке (см. §5).

## 5. Принятый гибрид: S + control-plane на UI + точечный marshal

- **Данные (пул)**: `Paginate`/`MakePage`/`MakeDocument` против снапшота и
  print-renderer. Никаких ожиданий UI-потока на быстром пути.
- **Управление (UI)**: `PrintTaskRequested` (task/опции/A4/тумблеры),
  `OptionChanged` → обновить флаги стиля + `InvalidatePreview`,
  правка документа → `content_version` mismatch → `Cancel()` + тост,
  `Completed` → teardown (revoke → release).
- **Смена media/orientation**: система перезывает `Paginate` с новыми
  опциями (на пуле); если `geom` изменился — новый снапшот: marshal пул →
  UI с блокирующим ожиданием (**пул → UI безопасен**, UI свободен) +
  inline-фолбэк, если `Paginate` пришёл на STA. Кэш снапшотов по
  `(content_version, geom)`: повторный `Paginate` с теми же опциями —
  бесплатный.
- **D2D**: один `ID2D1Device` на печатную задачу, отдельный от экРАННОГО
  (контенциона нет); внутри задачи сериализация print-мьютексом (как в
  Probe B — доказано) или MULTITHREADED-factory — решить в срезе A5;
  preview surface — DXGI того же device.
- **Lifetime**: source/коллекция живут до `Completed/Abandoned`; revoke
  хендлеров → release ссылок строго после completion-события (Probe B:
  teardown по completion, деструктор source в логе).
- **Отмена**: системный Cancel → `Canceled`; внутри `MakeDocument` — флаг
  отмены, проверяется между `AddPage` (гарантированный путь из Probe A A2:
  латентность ≤ 10 мс).

## 6. Открытые подпункты (решать при production-планировании)

1. Прогресс/отмена построения снапшота больших документов и порог
   «большого» (v3 §7) — взаимодействие с подготовкой до показа UI.
2. `MULTITHREADED` D2D-factory vs print-мьютекс — замерить/решить в A5.
3. Поведение `Cancel()` во время блокирующего `Close` (Probe A: watchdog
   работает на in-proc target; для B — проверить в интеграции).
4. Marshal-примитив: общая очередь задач на UI-поток (переиспользовать для
   тостов/статус-бара?) vs выделенное окно-сообщение.
5. Число снапшотов в кэше (media/orientation меняют geom) и вытеснение.
6. Стресс: правки документа во время задачи на 100+ страницах — сценарий
   приёмки.

## 7. Ссылки

План v3 §6 (чек-лист threading/lifetime), §12 (решение), отчёт Probe B
(`print_probe_b_2026-12-01.md`), факты — `memo/facts-windows.md`, блок
«Print probe B».
