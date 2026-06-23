# TASK-007: Refaktoryzacja OathDeviceObject

## Priorytet: ŚREDNI

## Status: ✅ UKOŃCZONE

### Wynik:
- **oath_device_object.cpp:** 734 → 540 linii (-194 linii, target <550 ✅)
- **oath_device_object.h:** 326 → 312 linii (-14 linii)
- **Nowe klasy:**
  - CredentialIdEncoder (52+116 = 168 linii) - kodowanie nazw credentials dla D-Bus paths
  - CredentialObjectManager (134+182 = 316 linii) - zarządzanie obiektami D-Bus credentials
- **Testy:** 33/33 passed

## Problem

Klasa `OathDeviceObject` ma 34 metody publiczne i 13 Q_PROPERTY. To sugeruje:
- Zbyt wiele odpowiedzialności
- Możliwe naruszenie Interface Segregation Principle
- Trudność w testowaniu

## Lokalizacja

- `src/daemon/dbus/oath_device_object.cpp` (733 linii)
- `src/daemon/dbus/oath_device_object.h`

## Analiza odpowiedzialności

Obecne odpowiedzialności OathDeviceObject:

1. **Device properties** (13 Q_PROPERTY)
   - Name, SerialNumber, FirmwareVersion, ModelString
   - DeviceModel, Capabilities, Brand
   - State, StateMessage, HasValidPassword, LastSeen
   - RequiresTouch, RequiresPassword

2. **Device operations**
   - ChangePassword, RemovePassword
   - SavePassword
   - Forget (remove from database)

3. **Credential operations**
   - AddCredential
   - GetCredentials (list)

4. **Session management**
   - Connect, Disconnect
   - State transitions

## Proponowane rozwiązanie

### Opcja A: Extract Credential Operations (minimalna)

```cpp
// OathDeviceObject pozostaje, ale deleguje do:
class OathCredentialOperations {
public:
    AsyncResult<void> addCredential(const OathCredentialData& data);
    QList<OathCredentialProxy*> getCredentials() const;

signals:
    void credentialAdded(const QString& credentialId);
    void credentialsChanged();
};
```

### Opcja B: Split D-Bus Interfaces (zgodne z obecnym designem)

Obecny design już rozdziela interfejsy D-Bus:
- `pl.jkolo.yubikey.oath.Device` - hardware + OATH app
- `pl.jkolo.yubikey.oath.DeviceSession` - connection state

Może wystarczy lepiej udokumentować i upewnić się, że implementacja odzwierciedla ten podział.

### Opcja C: Command Pattern dla operacji

```cpp
// Zamiast wielu metod, jedno execute z różnymi komendami
class DeviceCommand {
public:
    virtual AsyncResult<QVariant> execute(OathDevice* device) = 0;
};

class ChangePasswordCommand : public DeviceCommand { ... };
class AddCredentialCommand : public DeviceCommand { ... };

// OathDeviceObject
AsyncResult<QVariant> OathDeviceObject::executeCommand(const DeviceCommand& cmd) {
    return cmd.execute(m_device);
}
```

## Decyzja zespołu

**Rekomendacja**: Opcja A (Extract Credential Operations) jako pierwszy krok.

**Uzasadnienie**:
- Credential operations (Add, List) są logicznie oddzielne od device properties
- Pozwoli zmniejszyć OathDeviceObject o ~150-200 linii
- Nie wymaga zmian w D-Bus interface

## Tasks

1. [x] Przeanalizować obecny podział Device vs DeviceSession
2. [x] Wydzielić credential operations do osobnej klasy (CredentialObjectManager)
3. [x] Upewnić się, że D-Bus interface nie wymaga zmian
4. [x] Testy przechodzą (33/33)
5. [x] Aktualizacja dokumentacji (CLAUDE.md, task file)

## Acceptance Criteria

- [x] OathDeviceObject < 550 linii (540 linii)
- [x] Credential operations w osobnej klasie (CredentialObjectManager)
- [x] D-Bus interface bez zmian (kompatybilność wsteczna)
- [x] Testy przechodzą (33/33)
- [x] Dokumentacja zaktualizowana

## Uwagi

To zadanie może być powiązane z TASK-004 (async clipboard workflow), ponieważ credential operations mogą korzystać z tych samych mechanizmów async.
