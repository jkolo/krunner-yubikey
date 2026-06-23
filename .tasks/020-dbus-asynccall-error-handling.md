# TASK-020: Brak error handling w D-Bus asyncCall (KRunner)

## Priorytet: ŚREDNI

## Status: ZAMKNIĘTE (false positive - nie wymaga zmian)

## Problem

Pliki proxy w `src/shared/dbus/` używają `asyncCall()` bez sprawdzania błędów:

```cpp
// Przykład z oath_manager_proxy.cpp lub oath_credential_proxy:
QDBusPendingCall call = m_interface->asyncCall(QStringLiteral("GenerateCode"));
// Brak: QDBusPendingCallWatcher, sprawdzenia isError(), obsługi timeout
```

### Konsekwencje:

1. Jeśli daemon crashuje lub jest niedostępny, asyncCall cicho failuje
2. Użytkownik nie dostaje żadnej informacji o błędzie
3. KRunner wyświetla stale "generating..." bez timeout

### Dodatkowy problem w OathManagerProxy:

`getAllCredentials()` i `getDeviceStates()` mogą blokować KRunner thread jeśli daemon nie odpowiada (synchronous D-Bus call w match thread).

## Lokalizacja

- `src/shared/dbus/oath_manager_proxy.cpp`
- `src/shared/dbus/oath_credential_proxy.cpp` (jeśli istnieje)
- `src/shared/dbus/oath_device_proxy.h`

## Proponowane rozwiązanie

### Dla asyncCall:

```cpp
QDBusPendingCall call = m_interface->asyncCall(QStringLiteral("GenerateCode"));
auto *watcher = new QDBusPendingCallWatcher(call, this);
connect(watcher, &QDBusPendingCallWatcher::finished,
        this, [this](QDBusPendingCallWatcher *w) {
    QDBusPendingReply<> reply = *w;
    if (reply.isError()) {
        qCWarning(Log) << "D-Bus call failed:" << reply.error().message();
        // Emit error signal
    }
    w->deleteLater();
});
```

### Dla synchronous calls w KRunner:

Rozważyć timeout lub async pattern:
```cpp
// Zamiast synchronous:
auto credentials = manager->getAllCredentials();  // Blokuje!

// Async z cache:
// Fetch async, cache result, return cached in match()
```

## Acceptance Criteria

- [ ] Wszystkie asyncCall mają error handling (QDBusPendingCallWatcher)
- [ ] Timeout handling dla D-Bus calls (np. 5s)
- [ ] KRunner match thread nie blokuje na D-Bus (async lub cache)
- [ ] Error feedback dla użytkownika (notification lub log)
- [ ] Istniejące testy przechodzą

## Effort: M (4-6h)

## Analiza (wynik: false positive)

Po przeanalizowaniu wszystkich plików proxy i KRunner:

### 1. asyncCall() w OathCredentialProxy — poprawne
- `GenerateCode`, `CopyToClipboard`, `TypeCode`, `Delete` to metody **NoReply** (fire-and-forget)
- Nie ma reply do sprawdzenia — wyniki przychodzą przez sygnały D-Bus (CodeGenerated, ClipboardCopied, etc.)
- Dodanie QDBusPendingCallWatcher do NoReply byłoby **niepoprawne**
- Każda metoda waliduje `m_interface->isValid()` przed wywołaniem

### 2. getAllCredentials() / devices() — operacje lokalne
- `getAllCredentials()` iteruje po cached proxy objects (linia 288-297 w manager proxy)
- `devices()` zwraca cached list (linia 273-276)
- `getDeviceSession()` zwraca cached object (linia 283-286)
- **Brak jakichkolwiek D-Bus calls w match() thread**

### 3. Daemon availability — już obsłużone
- `QDBusServiceWatcher` monitoruje daemon registration/unregistration
- `daemonUnavailable()` / `daemonAvailable()` sygnały propagowane do KRunner
- `onDBusServiceRegistered()` odtwarza interfejsy D-Bus po restarcie daemona

### 4. Synchronous D-Bus calls w DeviceProxy — poprawne
- `changePassword()`, `forget()`, `addCredential()`, `setName()` — wszystkie mają `QDBusReply` error handling
- Wywoływane tylko z KCM lub `run()` (user action context), nie z `match()` thread

### 5. refreshManagedObjects() — poprawne
- Używa `QDBusPendingCallWatcher` z proper error handling (linia 141-157)

**Wniosek:** Wszystkie zidentyfikowane problemy nie istnieją. Architektura proxy jest poprawna.

## Powiązane pliki

- `src/krunner/oathrunner.cpp` (match method)
- `src/krunner/oathrunner.h`
