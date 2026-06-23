# TASK-018: NotificationOrchestrator - zbyt wiele równoległych state machines

## Priorytet: ŚREDNI

## Status: DONE

## Problem

Plik `src/daemon/workflows/notification_orchestrator.h` zarządza ~26 polami stanu dla wielu równoległych notyfikacji:

- Touch notification: `m_touchNotificationId`, `m_touchTimer`, `m_touchTimeRemaining`, `m_touchCredentialName`, `m_touchDeviceModel`
- Code notification: `m_codeNotificationId`, `m_codeTimer`, `m_codeTimeRemaining`, `m_codeText`, `m_codeCredentialName`, `m_codeDeviceModel`
- Reconnect notification: `m_reconnectNotificationId`, `m_reconnectTimer`, `m_reconnectTimeRemaining`, `m_reconnectDeviceModel`
- Simple notification: `m_simpleNotificationId`

To 4 mini state machines w jednej klasie, każda z timerami, ID i stanem. Klasa narusza SRP.

### Ryzyka:

- Łatwo pomylić pola (np. `m_touchTimer` vs `m_codeTimer`)
- Trudno dodać nowy typ notyfikacji
- Testy wymagają setup 26 pól

## Lokalizacja

- `src/daemon/workflows/notification_orchestrator.h`
- `src/daemon/workflows/notification_orchestrator.cpp`

## Proponowane rozwiązanie

### Wydzielić NotificationState struct:

```cpp
struct TimedNotificationState {
    uint notificationId = 0;
    QTimer *timer = nullptr;
    int timeRemaining = 0;
    QString credentialName;
    Shared::DeviceModel deviceModel;

    bool isActive() const { return notificationId != 0; }
    void reset() { notificationId = 0; timeRemaining = 0; credentialName.clear(); }
};

class NotificationOrchestrator : public QObject {
    // ...
private:
    TimedNotificationState m_touch;
    TimedNotificationState m_code;
    TimedNotificationState m_reconnect;
    uint m_simpleNotificationId = 0;
};
```

### Lub wydzielić osobne klasy:

```cpp
class TouchNotificationManager;   // Zarządza touch notification lifecycle
class CodeNotificationManager;    // Zarządza code notification lifecycle
class ReconnectNotificationManager; // Zarządza reconnect notification lifecycle
```

## Acceptance Criteria

- [ ] Zredukowana liczba pól w NotificationOrchestrator (26 → ~8 lub delegacja)
- [ ] Łatwość dodania nowego typu notyfikacji
- [ ] Brak regresji w zachowaniu notyfikacji (touch, code, reconnect, simple)
- [ ] Istniejące testy przechodzą

## Effort: M (4-6h)
