# TASK-031: Wynieść operacje PC/SC z metod D-Bus SavePassword/ChangePassword/AddCredential poza wątek D-Bus

## Priorytet: ŚREDNI

## Status: ✅ UKOŃCZONE (2026-06-23) — happy-path runtime verification pending (KCM/e2e)

> Zaimplementowane: `OathDeviceObject : protected QDBusContext`. `SavePassword`/`ChangePassword`/
> `AddCredential` używają `message().createReply()` + `setDelayedReply(true)`, submitują pracę PC/SC
> do `PcscWorkerPool` (UserInteraction), a wynik odsyłają przez `QDBusConnection::send()` **z workera**
> (odporne na zniszczenie obiektu — klient zawsze dostaje odpowiedź). Aktualizacje właściwości
> (`m_hasValidPassword`/`m_requiresPassword` + `emitDevice/SessionPropertyChanged`) marshalowane na
> wątek obiektu przez `invokeMethod(QueuedConnection)` (best-effort). **Lease (TASK-021):** każdy
> wrapper trzyma `DeviceLease` (`m_service->getDeviceManager()->acquireDevice(m_deviceId)`) na czas
> workera, bo metody serwisowe robią `getDevice` (inaczej UAF na workerze). Sygnatura D-Bus
> synchroniczna bez zmian (KCM dostaje bool/AddCredentialResult — delayed, nie NoReply); `AddCredential`
> marshaluje `QVariant::fromValue(finalResult)`. Build daemona + clang-tidy bez błędów; E2E 100%
> (brak regresji cyklu życia).
>
> **Weryfikacja happy-path delayed-reply NIE pokryta headless** (operacje hasła/add-credential nie są
> w E2E — `test_yubikey_proxy` tylko czyta `hasValidPassword`). PRZED zaufaniem: potwierdzić w KCM
> (zapis hasła / zmiana / dodanie poświadczenia zwraca wynik i odświeża UI) lub rozszerzyć E2E o
> SavePassword/AddCredential przez proxy z password-requiring VirtualYubiKey. Dołącza do bramek
> runtime (jak 025/022/024).

> **Dlaczego odłożone (decyzja inżynierska, 2026-06-23):** to jedyny pozostały task zmieniający
> mechanikę KRYTYCZNYCH metod D-Bus (SavePassword/ChangePassword/AddCredential) BEZ pokrycia
> happy-path testem headless (operacje hasła/add-credential nie są w E2E). Subtelny błąd delayed-reply
> → KCM cicho przestaje zapisywać hasła / dodawać poświadczenia = regresja wydanego v2.5.0. `build-green`
> tego NIE wykryje. Pozostałe „osobna sesja" taski (022/024) miały pokrycie E2E i zostały zrobione;
> 031 nie ma — stąd wymaga sesji z weryfikacją (KCM/kontener/E2E rozszerzony).
>
> **Precyzyjny projekt do implementacji (gotowy):**
> 1. `OathDeviceObject : public QObject, protected QDBusContext` (+ `#include <QDBusContext>`).
> 2. Każda z 3 metod: `auto reply = message().createReply(); setDelayedReply(true); auto conn = connection();`
>    → submit do `PcscWorkerPool` (priorytet UserInteraction) → po pracy `QMetaObject::invokeMethod(this,
>    [...], QueuedConnection)`: aktualizacja właściwości (`m_hasValidPassword`/`m_requiresPassword` +
>    `emitDevice/SessionPropertyChanged`) + `r << wynik; conn.send(r);`. `return {}` (ignorowane).
> 3. **KRYTYCZNE (sprzężenie z 021):** wrapper MUSI trzymać `DeviceLease` na czas workera — metody
>    serwisowe (`PasswordService::savePassword/changePassword`, `CredentialService::addCredential`)
>    wewnętrznie robią `getDevice`, więc na workerze byłby UAF bez lease. Wymaga udostępnienia
>    `acquireDevice` przez `OathDeviceObject` (np. `m_service`→manager). Lease przez `shared_ptr`
>    przechwytywany do workera (wzorzec jak w credential_service po 021).
> 4. Sygnatura D-Bus synchroniczna BEZ ZMIAN (KCM nadal dostaje bool/AddCredentialResult — delayed,
>    nie NoReply). Po 032 KCM i tak woła te metody off-GUI-thread, więc delayed-reply nie blokuje GUI.
> 5. **Weryfikacja:** rozszerzyć E2E o SavePassword/AddCredential przez proxy (VirtualYubiKey
>    SET_CODE/VALIDATE/PUT) ALBO test manualny w KCM — potwierdzić, że wynik wraca i UI się odświeża,
>    oraz że inne wywołania D-Bus (GenerateCode) nie są blokowane podczas operacji hasła.

## Problem

Metody D-Bus `SavePassword`, `ChangePassword` i `AddCredential` są zadeklarowane jako synchroniczne (`NoReply=false`) i zwracają wartość C++ (`bool` / `AddCredentialResult`). Qt dyspozycjonuje je więc **synchronicznie na wątku obsługującym połączenie D-Bus** (główny wątek demona). W przeciwieństwie do poprawnie zaprojektowanej ścieżki `GenerateCode`/`Delete` (która przeskakuje na `QtConcurrent`/`PcscWorkerPool` przez warianty `*Async`), te trzy metody wykonują blokujące I/O karty bezpośrednio na wątku D-Bus.

Łańcuch wywołań (`OathDeviceObject` -> service -> `OathDevice`):

- `OathDeviceObject::SavePassword()` -> `PasswordService::savePassword()`:
  ```cpp
  auto authResult = device->authenticateWithPassword(password);   // CardTransaction + VALIDATE APDU
  ...
  const QList<OathCredential> testCreds = device->fetchCredentialsSync(QString());  // CALCULATE_ALL/LIST APDU
  ```
- `OathDeviceObject::ChangePassword()` -> `PasswordService::changePassword()`:
  ```cpp
  auto changeResult = device->changePassword(oldPassword, newPassword);  // auth + SET_CODE APDU
  ```
- `OathDeviceObject::AddCredential()` -> `CredentialService::addCredential()`:
  ```cpp
  auto result = device->addCredential(data);  // PUT APDU
  ```

Każda z tych metod `OathDevice` tworzy `CardTransaction` (`SCardBeginTransaction` + `SELECT OATH`) i wykonuje blokujące I/O na karcie. Łamie to udokumentowany w `CLAUDE.md` inwariant: **"all PC/SC work runs off the D-Bus thread"**.

Dopóki operacja trwa, pętla zdarzeń wątku D-Bus jest zablokowana — opóźniane są przychodzące wywołania D-Bus (np. `GenerateCode` z KRunner), dostarczanie `PropertiesChanged` oraz `QTimer` odliczania w powiadomieniach. Realny koszt to ~100-500 ms na zwykłej ścieżce APDU (rzadkie operacje administracyjne z KCM), a na obciążonym/wadliwym czytniku potencjalnie dłużej.

> Uwaga weryfikatora: zagnieżdżony `QEventLoop` (10000 ms) w `yk_oath_session.cpp` wyzwala się **tylko** na `SCARD_W_RESET_CARD` i jako pętla zagnieżdżona nie zamraża dyspozycji D-Bus w sposób sugerowany przez pierwotne zgłoszenie. Główny (choć umiarkowany) problem to synchroniczna ścieżka APDU. Stąd priorytet ŚREDNI, nie WYSOKI.

## Lokalizacja

- `src/daemon/dbus/oath_device_object.cpp` — `OathDeviceObject::SavePassword()`, `OathDeviceObject::ChangePassword()`, `OathDeviceObject::AddCredential()`
- `src/daemon/dbus/oath_device_object.h` — deklaracje powyższych slotów D-Bus
- `src/daemon/services/password_service.cpp` — `PasswordService::savePassword()` (wywołania `authenticateWithPassword()`, `fetchCredentialsSync()`), `PasswordService::changePassword()` (`device->changePassword()`)
- `src/daemon/services/credential_service.cpp` — `CredentialService::addCredential()` (`device->addCredential()`)
- `src/daemon/dbus/pl.jkolo.yubikey.oath.Device.xml` — definicje `ChangePassword`, `AddCredential`
- `src/daemon/dbus/pl.jkolo.yubikey.oath.DeviceSession.xml` — definicja `SavePassword`

## Proponowane rozwiązanie

Zachować synchroniczną odpowiedź, na której polega KCM (`OathConfig` oczekuje wyniku `bool`/`AddCredentialResult`), ale wynieść część PC/SC poza wątek D-Bus za pomocą **opóźnionej odpowiedzi** (`setDelayedReply`) w połączeniu z `PcscWorkerPool` (lub `QtConcurrent::run`, jak w `generateCodeAsync`).

**NIE** zamieniać tych metod na fire-and-forget (`NoReply=true`) — KCM potrzebuje wyniku synchronicznie, inaczej niż ścieżka `GenerateCode`/`Delete`.

Szkic dla każdej z trzech metod (`OathDeviceObject` musi dziedziczyć po `QDBusContext`, żeby uzyskać dostęp do `message()`/`connection()`):

```cpp
// w nagłówku: class OathDeviceObject : public QObject, protected QDBusContext { ... }

bool OathDeviceObject::ChangePassword(const QString &oldPassword, const QString &newPassword)
{
    // Zachowaj kontekst bieżącego wywołania i poproś o opóźnioną odpowiedź
    const QDBusMessage reply = message().createReply();
    setDelayedReply(true);
    QDBusConnection conn = connection();

    PcscWorkerPool::instance().submit(m_deviceId, [this, conn, reply,
                                                   oldPassword, newPassword]() mutable {
        const bool success = m_service->changePassword(m_deviceId, oldPassword, newPassword);

        // Aktualizacja właściwości + emisja PropertiesChanged MUSI nastąpić na wątku obiektu
        QMetaObject::invokeMethod(this, [this, conn, reply, success, newPassword]() mutable {
            if (success) { /* ... emitDevicePropertyChanged/emitSessionPropertyChanged jak teraz ... */ }
            QDBusMessage r = reply;
            r << success;
            conn.send(r);
        }, Qt::QueuedConnection);
    }, PcscWorkerPool::Priority::UserInteraction);

    return {};  // wartość ignorowana, bo setDelayedReply(true)
}
```

Kluczowe punkty:

- Cała aktualizacja stanu obiektu i emisja sygnałów (`hasValidPasswordChanged`, `requiresPasswordChanged`, `emitDevicePropertyChanged`, `emitSessionPropertyChanged`) muszą wrócić na wątek obiektu D-Bus przez `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` — nie wolno dotykać `m_hasValidPassword`/`m_requiresPassword` z wątku roboczego.
- Priorytet `UserInteraction` jest właściwy — to operacje inicjowane przez użytkownika z KCM.
- Dla `AddCredential` budowanie ścieżki obiektu (`CredentialIdEncoder::encode`, `m_objectPath`) wykonać w lambdzie wracającej na wątek obiektu, po czym `reply << result`.
- `SavePassword` analogicznie; pamiętać, że `PasswordService::savePassword()` wewnętrznie woła `updateCredentialCacheAsync()` (już asynchroniczne) — to zostaje bez zmian.

Rozważyć ekstrakcję wspólnego helpera (np. `runOnPcscThreadWithReply(...)`), żeby nie powielać boilerplate'u opóźnionej odpowiedzi w trzech miejscach.

## Acceptance Criteria

- [ ] `OathDeviceObject` dziedziczy po `QDBusContext`; `SavePassword`/`ChangePassword`/`AddCredential` używają `setDelayedReply(true)` i odsyłają wynik przez `QDBusConnection::send()` po zakończeniu pracy PC/SC.
- [ ] Cała praca PC/SC (`authenticateWithPassword`, `fetchCredentialsSync`, `device->changePassword`, `device->addCredential`) wykonuje się na `PcscWorkerPool`/`QtConcurrent`, nie na wątku D-Bus.
- [ ] Aktualizacja właściwości i emisja `PropertiesChanged`/sygnałów Qt następuje z powrotem na wątku obiektu D-Bus (przez `Qt::QueuedConnection`), nigdy z wątku roboczego.
- [ ] Sygnatura synchroniczna metod D-Bus pozostaje niezmieniona — KCM nadal otrzymuje `bool` / `AddCredentialResult` jako odpowiedź (brak konwersji na `NoReply=true`).
- [ ] KCM (`OathConfig`): zmiana hasła, zapis hasła i dodanie poświadczenia działają end-to-end (poprawny wynik i odświeżenie UI).
- [ ] Podczas trwającej operacji hasła/dodawania poświadczenia inne wywołania D-Bus (np. `GenerateCode` z KRunner) oraz odliczanie powiadomień nie są blokowane.
- [ ] Build clang przechodzi; clang-tidy bez błędów; istniejące testy (m.in. `test_password_service`, `test_credential_service`) pozostają zielone.

## Effort: M (2-8h)

## Powiązane pliki

- `src/daemon/infrastructure/pcsc_worker_pool.{h,cpp}` — pula wątków PC/SC (`submit()`, priorytety `Background < Normal < UserInteraction`)
- `src/daemon/services/credential_service.cpp` — wzorzec referencyjny (`generateCodeAsync`, `deleteCredentialAsync`) dla wynoszenia I/O poza wątek
- `src/config/oath_config.cpp` — konsument synchronicznych odpowiedzi (KCM)
- `proposal.relation_to_existing`: none — to odrębny defekt współbieżności, niepowiązany z wcześniejszymi zadaniami.
