# TASK-011: Wyciek pamięci - raw new QMetaObject::Connection w OathCredentialObject

## Priorytet: KRYTYCZNY

## Status: DONE

## Problem

Plik `src/daemon/dbus/oath_credential_object.cpp` zawiera 4 instancje wzorca:

```cpp
auto *connection = new QMetaObject::Connection();
*connection = connect(m_service->getCredentialService(), &CredentialService::codeGenerated,
        this, [this, connection](...) {
            if (deviceId == m_deviceId && credentialName == m_credential.originalName) {
                disconnect(*connection);
                delete connection;  // Tylko na tej ścieżce!
                // ...
            }
        });
```

### Dlaczego to jest wyciek:

1. `connection` jest tworzony na stercie (`new`)
2. `delete` następuje TYLKO wewnątrz lambdy, TYLKO gdy `deviceId == m_deviceId`
3. Jeśli sygnał nigdy nie zostanie wyemitowany (device odłączony, daemon crash) - wyciek
4. Jeśli `OathCredentialObject` zostanie zniszczony przed emisją sygnału - lambda zawiera dangling `this`
5. Jeśli inny credential na tym samym urządzeniu odpali sygnał - filtr `if` odrzuci, ale connection wisi dalej

### Dotknięte metody (linie):
- `GenerateCode()` - linia 177
- `CopyToClipboard()` - linia 215
- `TypeCode()` - linia 273
- `Delete()` - linia 324

## Lokalizacja

- `src/daemon/dbus/oath_credential_object.cpp`
- `src/daemon/dbus/oath_credential_object.h`

## Proponowane rozwiązanie

### Opcja A: Przechowywać connection jako member i czyścić w destruktorze

```cpp
// W nagłówku:
QMetaObject::Connection m_pendingConnection;

// W metodzie:
m_pendingConnection = connect(m_service->getCredentialService(), &CredentialService::codeGenerated,
        this, [this](const QString &deviceId, const QString &credentialName, ...) {
            if (deviceId == m_deviceId && credentialName == m_credential.originalName) {
                disconnect(m_pendingConnection);
                // ...
            }
        });

// W destruktorze:
~OathCredentialObject() {
    disconnect(m_pendingConnection);
    // ...
}
```

### Opcja B: Użyć QObject::connect z context i automatycznym disconnect

Qt automatycznie rozłącza sygnały gdy `this` (context) jest niszczony:
```cpp
connect(sender, &Signal, this, [this](...) { ... });
// Auto-disconnect when `this` is destroyed
```

Wystarczy usunąć `new/delete` - Qt zarządza lifetime.

### Dodatkowy problem: Duplikacja kodu

Wszystkie 4 metody (GenerateCode, CopyToClipboard, TypeCode, Delete) mają niemal identyczny wzorzec async. Rozważyć wydzielenie wspólnej metody:

```cpp
void executeAsyncWithCodeGeneration(
    const QString &actionType,
    std::function<void(const QString &code)> onSuccess,
    std::function<void(const QString &error)> onError);
```

## Acceptance Criteria

- [ ] Brak `new QMetaObject::Connection()` w kodzie
- [ ] Destruktor `~OathCredentialObject()` czyści pending connections
- [ ] Dangling `this` w lambdach niemożliwy po zniszczeniu obiektu
- [ ] Duplikacja wzorca async zredukowana (4 metody -> 1 wspólna + 4 callbacki)
- [ ] Istniejące testy przechodzą
- [ ] Brak wycieków w valgrind/ASAN

## Effort: M (4-6h)

## Powiązane pliki

- `src/daemon/services/credential_service.h` (sygnał `codeGenerated`)
- `src/daemon/services/credential_service.cpp`
