# TASK-013: Deduplikacja async wzorca w OathCredentialObject

## Priorytet: ŚREDNI

## Status: DONE

## Problem

Plik `src/daemon/dbus/oath_credential_object.cpp` zawiera 4 metody z niemal identycznym wzorcem async:

1. `GenerateCode()` (linia 171)
2. `CopyToClipboard()` (linia 198)
3. `TypeCode()` (linia 255)
4. `Delete()` (linia 318)

Każda metoda:
1. Opcjonalnie pokazuje touch notification
2. Tworzy one-shot connection do sygnału CredentialService
3. Filtruje po deviceId + credentialName
4. Disconnectuje connection
5. Zamyka touch notification
6. Wykonuje specyficzną akcję

~170 linii kodu, z czego ~120 to boilerplate.

**Uwaga:** Ten task jest powiązany z TASK-011 (connection leak). Rozwiązanie obu tasków jednocześnie jest optymalne.

## Lokalizacja

- `src/daemon/dbus/oath_credential_object.cpp`
- `src/daemon/dbus/oath_credential_object.h`

## Proponowane rozwiązanie

Wydzielić wspólną metodę prywatną:

```cpp
// W nagłówku:
private:
    void executeWithCodeGeneration(
        const QString &actionDescription,
        std::function<void(const QString &code, const QString &error)> onResult);

    void executeWithDeletion(
        std::function<void(bool success, const QString &error)> onResult);

// Implementacja:
void OathCredentialObject::executeWithCodeGeneration(
    const QString &actionDescription,
    std::function<void(const QString &code, const QString &error)> onResult)
{
    const bool requiresTouch = m_credential.requiresTouch;
    if (requiresTouch) {
        auto *device = m_service->getDevice(m_deviceId);
        const auto deviceModel = device ? device->deviceModel() : Shared::DeviceModel{};
        const int timeout = m_service->getActionCoordinator()->touchTimeout();
        m_service->getActionCoordinator()->showTouchNotification(
            m_credential.originalName, timeout, deviceModel);
    }

    // Store connection as member (fixes TASK-011 leak)
    m_pendingConnection = connect(m_service->getCredentialService(),
        &CredentialService::codeGenerated,
        this, [this, onResult, requiresTouch](...) {
            if (deviceId == m_deviceId && credentialName == m_credential.originalName) {
                disconnect(m_pendingConnection);
                if (requiresTouch) {
                    m_service->getActionCoordinator()->closeTouchNotification();
                }
                onResult(code, error);
            }
        });

    m_service->getCredentialService()->generateCodeAsync(m_deviceId, m_credential.originalName);
}

// Uproszczone metody:
void OathCredentialObject::CopyToClipboard()
{
    executeWithCodeGeneration("CopyToClipboard", [this](const QString &code, const QString &error) {
        if (!error.isEmpty()) { Q_EMIT ClipboardCopied(false, error); return; }
        auto *device = m_service->getDevice(m_deviceId);
        const auto deviceModel = device ? device->deviceModel() : Shared::DeviceModel{};
        auto result = m_service->getActionCoordinator()->executeActionWithNotification(
            code, m_credential.originalName, QStringLiteral("copy"), deviceModel);
        Q_EMIT ClipboardCopied(result == ActionExecutor::ActionResult::Success,
                               result == ActionExecutor::ActionResult::Success
                                   ? QString() : QStringLiteral("Failed to copy to clipboard"));
    });
}
```

## Acceptance Criteria

- [ ] Wspólna metoda `executeWithCodeGeneration()` dla GenerateCode, CopyToClipboard, TypeCode
- [ ] Osobna metoda `executeWithDeletion()` dla Delete (inny sygnał)
- [ ] Każda metoda publiczna to max ~15 linii (callback)
- [ ] Brak duplikacji wzorca touch notification
- [ ] Powiązane z TASK-011 (connection lifetime management)
- [ ] Istniejące testy przechodzą

## Effort: M (4-6h, łącznie z TASK-011)
