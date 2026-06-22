# TASK-030: Wyciek QMetaObject::Connection i potencjalny UAF w showAddCredentialDialogAsync (deviceConnected)

## Priorytet: ŚREDNI

## Status: ✅ UKOŃCZONE (2026-06-23)

> Zaimplementowane: usunięto `new QMetaObject::Connection`; połączenie z `deviceConnected`
> ma kontekst = `dialog` (auto-disconnect przy zniszczeniu), trzymane w `std::shared_ptr`
> (single-shot `disconnect`), lambda strzeżona `QPointer<AddCredentialDialog>` (brak deref po
> zniszczeniu). Dodano `#include <QPointer>`/`<memory>`. Build daemona + clang-tidy bez błędów.
> Weryfikacja UAF/leak pod ASAN odłożona do TASK-008 (brak unit-testu dla tej ścieżki UI/async).

## Problem

W `CredentialService::showAddCredentialDialogAsync` (`src/daemon/services/credential_service.cpp`), gdy użytkownik wybierze w dialogu urządzenie, które aktualnie NIE jest podłączone, kod czeka na sygnał `OathDeviceManager::deviceConnected`. Realizuje to ręcznie alokowanym na stercie `QMetaObject::Connection`:

```cpp
// Connect to deviceConnected signal and wait
auto *connection = new QMetaObject::Connection();
*connection = connect(m_deviceManager, &OathDeviceManager::deviceConnected,
        this, [this, dialog, data, selectedDeviceId, connection](const QString &deviceId) {
    if (deviceId == selectedDeviceId) {
        // Update overlay
        dialog->updateOverlayStatus(i18n("Device connected - saving credential..."));

        // Disconnect signal to avoid multiple triggers
        disconnect(*connection);
        delete connection;
        // ... validateCredentialBeforeSave + saveCredentialToDeviceAsync(device, data, dialog)
    }
});

return;  // Exit early - wait for device
```

Dwa defekty:

1. **Wyciek `QMetaObject::Connection`** (pewny na ścieżce anulowania / urządzenie nigdy nie podłączone). `connection` jest alokowany przez `new`, a `disconnect(*connection); delete connection;` wykonuje się WYŁĄCZNIE wewnątrz lambdy, tylko gdy `deviceId == selectedDeviceId`. Jeśli użytkownik zamknie dialog czekając, albo urządzenie nigdy nie zostanie wpięte — obiekt `QMetaObject::Connection` wycieka, a samo połączenie sygnału wisi dalej.

2. **Latentny use-after-free `dialog`.** Kontekstem `connect()` jest `this` (`CredentialService`), a NIE `dialog`. Lambda przechwytuje `dialog` jako surowy wskaźnik i wywołuje `dialog->updateOverlayStatus(...)` oraz `saveCredentialToDeviceAsync(device, data, dialog)`. Handler `destroyed` dialogu robi tylko porządek na liście:

```cpp
connect(dialog, &QObject::destroyed, this, [this, dialog]() {
    m_activeDialogs.removeAll(dialog);
    qCDebug(OathDaemonLog) << "CredentialService: Dialog destroyed, removed from active list";
});
```

— ale NIE rozłącza tego połączenia z `deviceConnected`. Skoro kontekstem jest `this`, Qt nie rozłączy go automatycznie przy zniszczeniu dialogu. Jeśli więc użytkownik zamknie/anuluje dialog czekający na urządzenie, a potem pasujące urządzenie zostanie wpięte, lambda wystrzeli i wyłuska zwolniony `dialog` → use-after-free.

Dziś UAF jest „latentny", bo dialog jest tworzony bez rodzica i `deleteLater()` woła go tylko ścieżka sukcesu (`showSaveResult`), więc anulowany dialog wisi w pamięci zamiast zostać zniszczony. To jednak rozprzęga lifetime: wystarczy dodać `WA_DeleteOnClose` lub jawne czyszczenie anulowanych dialogów, by latentny UAF stał się realny. Wyciek `QMetaObject::Connection` na ścieżce anulowania jest pewny już teraz.

To ten sam antywzorzec, który naprawiono w TASK-011 (`new QMetaObject::Connection` + kontekst niepowiązany z lifetime), ale w innym pliku i przy innym sygnale — TASK-011 dotyczył `OathCredentialObject` i sygnału `codeGenerated`; to jest nowe, nieskorygowane wystąpienie w warstwie serwisów.

## Lokalizacja

- `src/daemon/services/credential_service.cpp` — `CredentialService::showAddCredentialDialogAsync()`:
  - handler `dialog`/`QObject::destroyed` (czyści tylko `m_activeDialogs`, nie rozłącza połączenia z `deviceConnected`)
  - blok `new QMetaObject::Connection()` + `connect(m_deviceManager, &OathDeviceManager::deviceConnected, this, ...)`
- `src/daemon/services/credential_service.cpp` — `CredentialService::saveCredentialToDeviceAsync()` (wywoływane z lambdy z surowym `dialog`)
- `src/daemon/services/credential_service.h` — `QList<class AddCredentialDialog*> m_activeDialogs`

## Proponowane rozwiązanie

Powiązać czas życia połączenia z dialogiem i zabezpieczyć lambdę przez `QPointer`, tak by ani wyciek, ani UAF nie były możliwe na ścieżce anulowania.

1. **Kontekst `connect()` ustawić na `dialog`, nie na `this`.** Wtedy Qt automatycznie rozłączy połączenie przy zniszczeniu dialogu — znika zarówno wycieк (po zniszczeniu nie ma połączenia do utrzymania), jak i UAF (lambda już nie wystrzeli po zniszczeniu dialogu).

2. **Usunąć `new`/`delete` `QMetaObject::Connection`.** Zamiast surowego wskaźnika użyć lokalnej `QMetaObject::Connection` i jednorazowego rozłączenia w lambdzie (single-shot), żeby uniknąć wielokrotnego wyzwolenia.

3. **`QPointer<AddCredentialDialog>` jako strażnik** w lambdzie — defensywnie, dla pewności że nawet gdyby lifetime się rozprzągł, brak dereferencji wiszącego wskaźnika.

Szkic:

```cpp
dialog->updateOverlayStatus(i18n("Waiting for device connection..."));

QPointer<AddCredentialDialog> guard(dialog);
auto connection = std::make_shared<QMetaObject::Connection>();
*connection = connect(m_deviceManager, &OathDeviceManager::deviceConnected,
        dialog,  // kontekst = dialog → auto-disconnect przy zniszczeniu
        [this, guard, data, selectedDeviceId, connection](const QString &deviceId) {
    if (deviceId != selectedDeviceId || !guard) {
        return;
    }
    QObject::disconnect(*connection);  // single-shot

    guard->updateOverlayStatus(i18n("Device connected - saving credential..."));

    QString errorMessage;
    auto *device = validateCredentialBeforeSave(data, selectedDeviceId, errorMessage);
    if (!device) {
        guard->showSaveResult(false, errorMessage);
        return;
    }
    saveCredentialToDeviceAsync(device, data, guard);
});

return;  // Exit early - wait for device
```

(`std::shared_ptr<QMetaObject::Connection>` pozwala lambdzie rozłączyć samą siebie bez `new`/`delete`. Alternatywnie można przechowywać połączenie w polu/strukturze powiązanej z dialogiem.)

Opcjonalnie warto rozważyć `WA_DeleteOnClose` na dialogu lub jawne czyszczenie anulowanych dialogów — wtedy anulowany dialog nie wisi w `m_activeDialogs` w nieskończoność. Po wprowadzeniu kontekstu = `dialog` jest to bezpieczne, bo połączenie z `deviceConnected` zostanie automatycznie rozłączone przy zniszczeniu.

## Acceptance Criteria

- [ ] Brak `new QMetaObject::Connection()` w `showAddCredentialDialogAsync`
- [ ] Kontekstem `connect(... deviceConnected ...)` jest `dialog` (auto-disconnect przy zniszczeniu dialogu), nie `this`
- [ ] Lambda używa `QPointer<AddCredentialDialog>` i nie dereferencjonuje wskaźnika, gdy dialog został zniszczony
- [ ] Połączenie z `deviceConnected` jest rozłączane jednorazowo (single-shot) po pierwszym dopasowaniu urządzenia
- [ ] Anulowanie dialogu podczas oczekiwania na urządzenie nie pozostawia wiszącego połączenia ani wyciekłego `QMetaObject::Connection`
- [ ] Późniejsze wpięcie wybranego urządzenia po zamknięciu dialogu nie powoduje UAF (brak wywołań na zwolnionym `dialog`)
- [ ] Istniejące testy przechodzą; brak wycieków/UAF w ASAN

## Effort: S (< 2h)

## Powiązane pliki

- `src/daemon/services/credential_service.cpp`, `src/daemon/services/credential_service.h`
- `src/daemon/oath/oath_device_manager.h` (sygnał `deviceConnected`)
- TASK-011 (`011-fix-connection-leak-credential-object.md`, status DONE) — naprawiono ten sam antywzorzec, ale w `OathCredentialObject` (warstwa D-Bus, sygnał `codeGenerated`). To zadanie jest NOWYM, sąsiednim defektem w innym pliku/symbolu (warstwa serwisów, sygnał `deviceConnected`), a nie regresją TASK-011.
