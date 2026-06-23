# TASK-032: Przeniesienie blokujących operacji SavePassword/ChangePassword poza wątek GUI w KCM

## Priorytet: ŚREDNI

## Status: ✅ UKOŃCZONE (2026-06-23)

> Zaimplementowane: w `PasswordDialogHelper::showDialog` blokujące `session->savePassword(password)`
> i w `ChangePasswordDialogHelper::showDialog` `device->changePassword(...)` przeniesione na
> `QtConcurrent::run` + `QFutureWatcher` (slot `finished` na wątku GUI = parent). `QPointer` guard
> na dialogu zachowany; watcher `deleteLater()`. changePassword zwraca `std::pair<bool,QString>`
> (zachowany szczegółowy errorMessage). `parent` dodany do capture; `#include <QtConcurrent>`,
> `<QFutureWatcher>`, `<utility>`. Build KCM + krunner + clang-tidy bez błędów (Qt6::Concurrent
> linkowane). Brak unit-testu (UI helper) — weryfikacja build + przegląd; responsywność GUI podczas
> weryfikacji sprzętowej do potwierdzenia manualnego w KCM.

## Problem

W procesie KCM (`kcm_krunner_yubikey.so`) lambda obsługująca wprowadzenie hasła wykonuje synchroniczne, blokujące wywołanie D-Bus bezpośrednio na wątku GUI. `PasswordDialog::onOkClicked` emituje `passwordEntered` przez `QTimer::singleShot(0, ...)`, więc sygnał trafia na pętlę zdarzeń wątku GUI. Lambda podpięta w `PasswordDialogHelper::showDialog` (receiver = `parent`) działa zatem na wątku GUI i wywołuje synchronicznie:

```cpp
// src/shared/ui/password_dialog_helper.cpp — PasswordDialogHelper::showDialog (lambda passwordEntered)
// Test and save password via session proxy (blocking call)
const bool success = session->savePassword(password);
```

`OathDeviceSessionProxy::savePassword` to klasyczne, blokujące wywołanie:

```cpp
// src/shared/dbus/oath_device_session_proxy.cpp — OathDeviceSessionProxy::savePassword
const QDBusReply<bool> reply = m_interface->call(QStringLiteral("SavePassword"), password);
```

Identyczny wzorzec występuje dla zmiany hasła w `ChangePasswordDialogHelper::showDialog`:

```cpp
// src/shared/ui/change_password_dialog_helper.cpp — lambda passwordChangeRequested
QString errorMessage;
const bool success = device->changePassword(oldPassword, newPassword, errorMessage);
```

gdzie `OathDeviceProxy::changePassword` również używa blokującego `m_interface->call("ChangePassword", ...)`.

Po stronie daemona `SavePassword`/`ChangePassword` weryfikują hasło wobec sprzętu po PC/SC (transakcja + authenticate, throttling `PcscRateLimitMs`, a przy zmianie hasła możliwy także touch), więc wywołanie potrafi trwać kilka sekund.

**Dlaczego to problem:** `QDBusInterface::call()` używa trybu `AutoDetect`, który podczas oczekiwania przetwarza lokalną pętlę zdarzeń (re-entrant), ale **wyklucza zdarzenia wejścia użytkownika**. W praktyce oznacza to:
- okno KCM przez kilka sekund nie reaguje na wejście użytkownika (brak możliwości anulowania) podczas weryfikacji sprzętowej, w skrajnym przypadku przy oczekiwaniu na dotyk klucza,
- powstaje hazard reentrancji (pętla zdarzeń kręci się wewnątrz wywołania D-Bus — mogą dotrzeć inne sygnały/sloty w trakcie blokady).

To słabsza patologia niż twardy freeze bez repaintu (spinner `ProcessingOverlay` najpewniej dalej się animuje, bo repaint nie jest blokowany), ale nadal jest to wielosekundowe okno braku reakcji na input, bez możliwości anulowania.

Uwaga: komentarz w `password_dialog_helper.cpp` ("Dialog already shows spinner before emitting this signal") sugeruje, że spinner informuje użytkownika — `setVerifying(true)` ustawia jednak tylko stan, a fakt że input jest zablokowany sprawia, że użytkownik nie może w tym czasie zareagować.

## Lokalizacja

- `src/shared/ui/password_dialog_helper.cpp` — `PasswordDialogHelper::showDialog`, lambda podpięta do `PasswordDialog::passwordEntered` (wywołanie `session->savePassword(password)`).
- `src/shared/ui/change_password_dialog_helper.cpp` — `ChangePasswordDialogHelper::showDialog`, lambda podpięta do `ChangePasswordDialog::passwordChangeRequested` (wywołanie `device->changePassword(...)`).
- `src/shared/dbus/oath_device_session_proxy.cpp` — `OathDeviceSessionProxy::savePassword` (blokujące `m_interface->call("SavePassword")`).
- `src/shared/dbus/oath_device_proxy.cpp` — `OathDeviceProxy::changePassword` (blokujące `m_interface->call("ChangePassword")`).
- Wywoływane z `src/config/oath_device_list_model.cpp` — `OathDeviceListModel::showPasswordDialog` i `OathDeviceListModel::showChangePasswordDialog`.

## Proponowane rozwiązanie

Przenieść blokujące wywołanie proxy poza wątek GUI, korzystając z istniejącego w repozytorium wzorca: `QtConcurrent::run` + `QFutureWatcher` (precedens: `AddCredentialDialog::onCaptured` w `src/daemon/ui/add_credential_dialog.cpp`). Wynik wraca do wątku GUI przez `QFutureWatcher::finished` (slot wykonywany na wątku, w którym żyje watcher), gdzie aktualizujemy dialog.

Szkic dla `PasswordDialogHelper::showDialog` (analogicznie dla `ChangePasswordDialogHelper`):

```cpp
const QPointer<PasswordDialog> dialogPtr(dlg);

QFuture<bool> const future = QtConcurrent::run([session, password]() -> bool {
    // savePassword wywołuje blokujący D-Bus call — teraz poza wątkiem GUI
    return session->savePassword(password);
});

auto *watcher = new QFutureWatcher<bool>(parent);
QObject::connect(watcher, &QFutureWatcher<bool>::finished, parent,
    [watcher, dialogPtr, onPasswordSuccess]() {
        watcher->deleteLater();
        if (!dialogPtr) {
            return; // dialog zamknięty zanim weryfikacja się zakończyła
        }
        if (watcher->result()) {
            dialogPtr->accept();
            if (onPasswordSuccess) {
                onPasswordSuccess();
            }
        } else {
            dialogPtr->showError(i18n("Invalid password. Please try again."));
        }
    });
watcher->setFuture(future);
```

Uwagi implementacyjne:
- Zachować istniejący `QPointer` guard na dialogu (sprawdzanie `dialogPtr` przed dostępem).
- `OathManagerProxy`/proxy są obiektami D-Bus żyjącymi na wątku GUI; upewnić się, że wskaźniki (`session`, `device`, `manager`) pozostają ważne na czas operacji — pobrać je przed startem zadania i nie używać po stronie GUI w sposób kolidujący z wątkiem roboczym. Bezpiecznie jest wykonywać w wątku roboczym wyłącznie samo blokujące `call()` na `m_interface` proxy (`QDBusInterface::call` jest bezpieczne do wywołania z innego wątku).
- Alternatywa równoważna: przerobić metody proxy na `asyncCall` + `QDBusPendingCallWatcher` i emitować wynik sygnałem; mniej inwazyjne dla wątków, ale wymaga zmiany API proxy.
- Dodać `#include <QtConcurrent/QtConcurrent>` i `#include <QFutureWatcher>` w plikach helperów; upewnić się, że `Qt6::Concurrent` jest linkowane dla targetu KCM (jest już zależnością projektu).

## Acceptance Criteria

- [ ] `session->savePassword(...)` w `PasswordDialogHelper::showDialog` jest wykonywane poza wątkiem GUI (przez `QtConcurrent::run`/`asyncCall`), a wynik trafia z powrotem do dialogu na wątku GUI.
- [ ] `device->changePassword(...)` w `ChangePasswordDialogHelper::showDialog` jest wykonywane poza wątkiem GUI analogicznie, z zachowaniem szczegółowego `errorMessage`.
- [ ] Wątek GUI KCM pozostaje responsywny na wejście użytkownika podczas weryfikacji hasła wobec sprzętu (w tym podczas oczekiwania na dotyk klucza).
- [ ] Zachowany `QPointer` guard — zamknięcie dialogu przed zakończeniem operacji nie powoduje dostępu do zwolnionego obiektu.
- [ ] `QFutureWatcher` jest zwalniany po zakończeniu (`deleteLater`), brak wycieku watcherów przy wielokrotnych próbach hasła.
- [ ] Ścieżki sukcesu i błędu (poprawne/niepoprawne hasło, brak device/session) zachowują dotychczasowe zachowanie UI (accept + callback / `showError`).
- [ ] Build przechodzi (`cmake --build build-clang-debug`), clang-tidy bez błędów.

## Effort: M (2-8h)

## Powiązane pliki

- `src/shared/ui/password_dialog_helper.cpp`
- `src/shared/ui/change_password_dialog_helper.cpp`
- `src/shared/ui/password_dialog.cpp` (`PasswordDialog::onOkClicked` — źródło sygnału emitowanego przez `QTimer::singleShot(0, ...)`)
- `src/shared/dbus/oath_device_session_proxy.cpp` (`OathDeviceSessionProxy::savePassword`)
- `src/shared/dbus/oath_device_proxy.cpp` (`OathDeviceProxy::changePassword`)
- `src/config/oath_device_list_model.cpp` (`showPasswordDialog`, `showChangePasswordDialog`)
- `src/daemon/ui/add_credential_dialog.cpp` (`AddCredentialDialog::onCaptured` — istniejący precedens wzorca `QtConcurrent::run` + `QFutureWatcher`)
- `relation_to_existing`: none. Defekt dotyczy wyłącznie procesu KCM; KRunner nie jest dotknięty (oba wywołania są tylko w ścieżce KCM).
