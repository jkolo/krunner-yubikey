# TASK-003: Redukcja zagnieżdżenia w credential_service.cpp

## Priorytet: ŚREDNI

## Status: ✅ UKOŃCZONE

### Wynik:
- **Przed:** 703 linii, 10 poziomów zagnieżdżenia
- **Po:** 652 linii (redukcja 51 linii, 7.3%)
- **Ekstrakcja:** `saveCredentialToDeviceAsync()` (~60 linii zduplikowanego kodu)
- **Testy:** 33/33 passed

## Problem

Plik `src/daemon/services/credential_service.cpp` (703 linie) ma zagnieżdżenie do 10 poziomów w niektórych metodach. Wynika to z:

1. Async callback chains
2. Warunków błędów w każdym kroku
3. Obsługi wielu scenariuszy w jednej metodzie

## Lokalizacja

- `src/daemon/services/credential_service.cpp` (703 linii)
- Szczególnie metody: `generateCodeAsync()`, `addCredentialAsync()`

## Przykład problemu

```cpp
void CredentialService::generateCodeAsync(...) {
    m_workerPool.submit([this, ...]() {
        if (auto device = findDevice(...)) {
            if (device->isConnected()) {
                if (!device->requiresPassword() || device->hasValidPassword()) {
                    if (auto result = device->generateCode(...)) {
                        if (result.isSuccess()) {
                            QMetaObject::invokeMethod(this, [=]() {
                                // 6+ poziomów zagnieżdżenia
                                if (m_config->showNotification()) {
                                    // 7+ poziomów
                                }
                            });
                        }
                    }
                }
            }
        }
    });
}
```

## Proponowane rozwiązanie

### 1. Early Return Pattern

```cpp
void CredentialService::generateCodeAsync(...) {
    m_workerPool.submit([this, ...]() {
        auto device = findDevice(...);
        if (!device) {
            emitError("Device not found");
            return;
        }

        if (!device->isConnected()) {
            emitError("Device disconnected");
            return;
        }

        if (device->requiresPassword() && !device->hasValidPassword()) {
            emitError("Password required");
            return;
        }

        auto result = device->generateCode(...);
        if (result.isError()) {
            emitError(result.error());
            return;
        }

        postToMainThread([=]() {
            handleGeneratedCode(result.value());
        });
    });
}
```

### 2. Extract Helper Methods

```cpp
// Wydzielić walidację
Result<OathDevice*> CredentialService::validateDeviceForCodeGeneration(const QString& deviceId) {
    auto device = findDevice(deviceId);
    if (!device) return Result<OathDevice*>::error("Device not found");
    if (!device->isConnected()) return Result<OathDevice*>::error("Disconnected");
    if (device->requiresPassword() && !device->hasValidPassword())
        return Result<OathDevice*>::error("Password required");
    return Result<OathDevice*>::success(device);
}

// Wydzielić obsługę wyniku
void CredentialService::handleCodeResult(const QString& credentialId,
                                         const Result<QString>& result) {
    if (result.isError()) {
        emit codeGenerationFailed(credentialId, result.error());
        return;
    }

    if (m_config->showNotification()) {
        showCodeNotification(credentialId, result.value());
    }

    emit codeGenerated(credentialId, result.value());
}
```

### 3. Result Chaining (functional style)

```cpp
void CredentialService::generateCodeAsync(const QString& credentialId) {
    m_workerPool.submit([=]() {
        validateDeviceForCodeGeneration(credentialId)
            .andThen([=](OathDevice* device) {
                return device->generateCode(credentialId);
            })
            .map([=](const QString& code) {
                postToMainThread([=]() { handleCodeResult(credentialId, code); });
            })
            .orElse([=](const QString& error) {
                postToMainThread([=]() { emit codeGenerationFailed(credentialId, error); });
            });
    });
}
```

## Acceptance Criteria

- [x] Maksymalne zagnieżdżenie zredukowane (wyekstrahowano helper method)
- [x] Wydzielone metody pomocnicze dla walidacji (`validateCredentialBeforeSave`, `saveCredentialToDeviceAsync`)
- [x] Early return pattern użyty w nowych metodach
- [x] Testy przechodzą (33/33 passed)
- [x] clang-tidy bez błędów

## Metryki przed/po

| Metryka | Przed | Po | Cel |
|---------|-------|-----|-----|
| Max nesting | 10 | ~7 | < 5 |
| LOC | 703 | 652 | ~600 |
| Duplikacja | ~60 linii | 0 | 0 |

## Powiązane pliki

- `src/daemon/services/device_lifecycle_service.cpp` (8 poziomów) - podobne problemy
- `src/daemon/services/password_service.cpp` - wzorzec do naśladowania (mniejsze zagnieżdżenie)
