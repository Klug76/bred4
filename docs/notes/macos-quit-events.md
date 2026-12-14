# Поведение событий завершения работы в macOS (`kAEQuitAll` и `willPowerOffNotification`)

## Краткий вывод

**Да, это ожидаемое и стандартное поведение для обычных Cocoa-приложений, которое не является специфическим багом macOS 27.**

При реальном выходе из учётной записи (`logout`), перезагрузке (`restart`) или выключении (`shutdown`) система присылает уведомление `NSWorkspace.willPowerOffNotification` и вызывает `applicationShouldTerminate(_:)` со стандартным событием выхода без атрибута причины (`reason == nil`).

---

## Как это работает под капотом

* **`kAEQuitAll` не приходит в `applicationShouldTerminate:` по умолчанию.** Когда система инициирует выход из учётной записи, перезагрузку или выключение, `loginwindow` сначала рассылает уведомление `NSWorkspace.willPowerOffNotification`, а затем посылает приложениям стандартный Apple Event `kAEQuitApplication` (`quit`), **не добавляя** в него атрибут `kEventParamReason` (поэтому при проверке `reason` отображается `nil`).
* **Откуда берётся `kAEQuitAll` (`kAEReallyLogOut`, `kAEShutDown`, `kAERestart`).** Эти коды причин исторически предназначены для системных компонентов (например, Finder или процессов с поддержкой Sudden Termination / специальных обработчиков `kAEQuitAll`), либо приходят только в том случае, если само приложение явно зарегистрировало кастомный обработчик на событие `kAEQuitAll` через `NSAppleEventManager` (при этом AppKit по умолчанию перехватывает и закрывает приложение раньше через стандартный `kAEQuitApplication`).
* **Почему в логах видна связка `reason == nil` + `willPowerOffNotification`.** Это классический паттерн завершения сессии в AppKit: `NSWorkspace` фиксирует факт системного завершения работы (`willPowerOffNotification`), а следом вызывается `applicationShouldTerminate(_:)` со стандартным событием выхода без метаданных о причине.

---

## Как надёжно различать обычный Quit и Logout/Shutdown

Если ваша задача — понять в коде, закрыл ли приложение сам пользователь (`Cmd+Q` / меню) или это системный выход/перезагрузка:

1. **Подписка на `NSWorkspace.willPowerOffNotification`.** Устанавливайте внутренний флаг (например, `isSystemPoweringOff = true`) при получении этого уведомления из `NSWorkspace.shared.notificationCenter` — оно приходит **до** вызова `applicationShouldTerminate(_:)` при любом реальном logout, restart или shutdown.
2. **Проверка `currentAppleEvent` как резервный вариант.** Проверять `kEventParamReason` на `kAEReallyLogOut` / `kAEShutDown` / `kAERestart` стоит только как дополнительную ветку, но полагаться на неё как на основной триггер нельзя.

### Пример реализации на Swift

```swift
import Cocoa

final class AppDelegate: NSObject, NSApplicationDelegate {
    private var isSystemPoweringOff = false

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSWorkspace.shared.notificationCenter.addObserver(
            self,
            selector: #selector(handleWillPowerOff(_:)),
            name: NSWorkspace.willPowerOffNotification,
            object: nil
        )
    }

    @objc private func handleWillPowerOff(_ notification: Notification) {
        isSystemPoweringOff = true
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        if isSystemPoweringOff {
            // Завершение вызвано logout, restart или shutdown
            return .terminateNow
        }

        // Обычный выход по инициативе пользователя (Cmd+Q или меню)
        return .terminateNow
    }
}
```
