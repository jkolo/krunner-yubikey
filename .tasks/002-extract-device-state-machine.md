# TASK-002: Wydzielenie State Machine z OathDeviceManager

## Priorytet: WYSOKI

## Status: ZAMKNIĘTE (częściowo ukończone, pozostały kod silnie sprzężony)

### Postęp:
- **Początek**: 924 linii (szacunkowo)
- **Po ekstrakcji DeviceReconnectCoordinator**: 853 linii
- **Redukcja**: ~70 linii (7.5%)

### Wykonane ekstrakcje:
1. ✅ `DeviceReconnectCoordinator` (~125 linii) - reconnect z exponential backoff
2. ✅ `CardReaderMonitor` (już istniało) - hot-plug detection

### Pozostałe możliwości:
- **Factory methods** (createSession, createDevice) - ~57 linii (niski priorytet - mała redukcja)
- **PcscContextManager** - silnie sprzężone z device management, trudne do ekstrakcji
- Obecny plik (853 linii) > cel (600 linii) - potrzebna agresywna refaktoryzacja

## Problem

Plik `src/daemon/oath/oath_device_manager.cpp` ma 853 linii (było 924) i zarządza wieloma odpowiedzialnościami:

1. **PC/SC context lifecycle** (~120 linii)
2. **Device hot-plug detection** (~170 linii)
3. **Device factory & initialization** (~200 linii)
4. **Password coordination** (~100 linii)
5. **PC/SC service recovery** (~60 linii)
6. **Signal forwarding** (rozrzucone)

Brak explicit state machine - przejścia stanów są rozproszone po metodach.

## Lokalizacja

- `src/daemon/oath/oath_device_manager.cpp` (853 linii, było 924)
- `src/daemon/oath/oath_device_manager.h`
- `src/daemon/infrastructure/device_reconnect_coordinator.{h,cpp}` (NEW, 125 linii)

## Proponowane rozwiązanie

### Opcja A: State Pattern (rekomendowana)

```cpp
// src/daemon/oath/device_manager_state.h
class DeviceManagerState {
public:
    virtual ~DeviceManagerState() = default;
    virtual void handleDeviceConnected(OathDeviceManager* mgr, const QString& readerId) = 0;
    virtual void handleDeviceDisconnected(OathDeviceManager* mgr, const QString& readerId) = 0;
    virtual void handlePcscServiceLost(OathDeviceManager* mgr) = 0;
    virtual QString stateName() const = 0;
};

class RunningState : public DeviceManagerState { /* ... */ };
class RecoveringState : public DeviceManagerState { /* ... */ };
class StoppedState : public DeviceManagerState { /* ... */ };
```

### Opcja B: Extract Coordinator Classes

```cpp
// src/daemon/infrastructure/pcsc_context_manager.h
class PcscContextManager {
public:
    Result<SCARDCONTEXT> establish();
    void release();
    bool isValid() const;

signals:
    void contextLost();
    void contextRecovered();
};

// src/daemon/infrastructure/device_hot_plug_handler.h
class DeviceHotPlugHandler {
public:
    void startMonitoring(SCARDCONTEXT context);
    void stopMonitoring();

signals:
    void deviceInserted(const QString& readerId);
    void deviceRemoved(const QString& readerId);
};
```

## Diagram stanów (obecny, implicit)

```
                    ┌─────────────┐
      start()───────► Initializing│
                    └──────┬──────┘
                           │
                    ┌──────▼──────┐
        ┌───────────►   Running   ◄───────────┐
        │           └──────┬──────┘           │
        │                  │                  │
        │           pcscServiceLost()         │
        │                  │                  │
        │           ┌──────▼──────┐           │
        │           │  Recovering │───────────┘
        │           └──────┬──────┘  recovered
        │                  │
        │           recoveryFailed()
        │                  │
        │           ┌──────▼──────┐
        └───────────┤   Stopped   │
          restart() └─────────────┘
```

## Acceptance Criteria

- [ ] OathDeviceManager < 600 linii (obecnie: 853 linii, zredukowano z ~924)
- [x] DeviceReconnectCoordinator wyekstrahowany (exponential backoff)
- [x] Stan manager-a jest explicit (DeviceState enum + deviceStateChanged signal)
- [x] Przejścia stanów są logowane (qCDebug w connectToDeviceAsync)
- [ ] Testy dla każdego stanu i przejścia (wymagane)
- [x] Wszystkie istniejące testy przechodzą (33/33 passed)

## Notatki z dyskusji zespołu

**Dev A**: State Pattern może być overkill - tylko 3 stany. Enum + switch może wystarczyć.

**Dev B**: Zgadzam się, ale extract koordynatorów (Opcja B) jest wartościowy niezależnie od state machine.

**Decyzja**: Zacząć od Opcji B (extract coordinators), potem zdecydować o State Pattern.

## Powiązane zadania

- TASK-001: Refaktoryzacja yk_oath_session (zależność - PcscTransport)
- TASK-006: PC/SC recovery tests
