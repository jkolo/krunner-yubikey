# TASK-012: Thread safety - CardReaderMonitor m_pcscServiceAvailable

## Priorytet: WYSOKI

## Status: DONE

## Problem

### 1. `m_pcscServiceAvailable` nie jest atomic (NAPRAWIONE)

Plik `src/daemon/pcsc/card_reader_monitor.h`:
- `m_pcscServiceAvailable` (bool) jest modyfikowany w wątku monitoringu (`checkAndHandlePcscServiceLoss()`)
  i czytany/zapisywany z wątku głównego (`resetPcscServiceState()`)
- Brak `std::atomic<bool>` - data race
- Naprawiono: zmieniono na `std::atomic<bool>`

### 2. QEventLoop w yk_oath_session (NIE DOTYCZY tego taska)

Oryginalna analiza błędnie wskazywała `oath_device_manager.cpp`. QEventLoop jest
w `yk_oath_session.cpp:111` - obsługa SCARD_W_RESET_CARD (rzadki error condition).
Nie stanowi zagrożenia deadlock w normalnej pracy. Osobny task jeśli potrzebny.

## Rozwiązanie

```cpp
// card_reader_monitor.h - zmiana z:
bool m_pcscServiceAvailable = true;
// na:
std::atomic<bool> m_pcscServiceAvailable{true};
```

## Acceptance Criteria

- [x] `m_pcscServiceAvailable` jest `std::atomic<bool>`
- [x] Istniejące testy przechodzą (31/31)

## Effort: S (<1h) - oryginalne M obejmowało błędnie zidentyfikowany problem QEventLoop
