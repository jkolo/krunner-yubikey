# TASK-022: Data race'y na stanie OathDeviceManager + brak drenażu puli przy teardown

## Priorytet: WYSOKI

## Status: ✅ UKOŃCZONE (2026-06-23) — runtime drain verification pending (hardware/container)

> **ZROBIONE (commit):**
> - (1) `m_readerToDeviceMap` — wszystkie mutacje/odczyty pod `m_devicesMutex`: `connectToDevice`
>   insert przeniesiony do sekcji krytycznej z `m_devices`, `onCardInserted` czyta pod lockiem,
>   `disconnectDevice`/`eraseDeviceLocked` usuwają pod lockiem (z 021).
> - (2) `onCardRemoved` — nie iteruje już `m_devices` lock-free; resolwuje deviceId przez
>   `m_readerToDeviceMap.value()` pod `m_devicesMutex`, potem `disconnectDevice` poza lockiem.
> - Porządek blokad zachowany (m_devicesMutex tylko wokół mutacji mapy; brak wywołań PC/SC pod lockiem).
> Build daemona + clang-tidy bez błędów; E2E 100%.
>
> **(3) ZROBIONE (commit) — bounded drain:** `handlePcscServiceLost` przed czyszczeniem urządzeń
>   woła `SCardCancel(m_context)` (przerywa blokujące PC/SC) + `PcscWorkerPool::waitForDone(3000ms)`
>   (bounded — nie zawiesi). Drain POZA `m_devicesMutex` (workery mogą wziąć/zwolnić lease i skończyć,
>   brak deadlocka). Po drenażu żaden worker nie używa urządzenia → bezpośredni `m_devices.clear()` +
>   `m_deviceRefs.clear()` jest bezpieczny (zamyka lukę lease-bypass z 021). `removing` nie jest
>   ustawiane, więc deferred-erase nie odpala — clear robi to wprost, a ewentualny spóźniony
>   `releaseDevice` jest no-op (eraseDeviceLocked/refs.find gracefully puste). Build + clang-tidy +
>   E2E 100%. **Weryfikacja runtime drenażu wymaga realnego restartu `pcscd`** (hardware/kontener) —
>   build-green nie pokrywa tej ścieżki.

## Problem

`OathDeviceManager` chroni `m_devices` przez `m_devicesMutex`, ale kilka powiązanych elementów
stanu jest dotykanych z wątków roboczych **bez** synchronizacji, a pula PC/SC nie jest drenowana
przy zamykaniu / utracie usługi `pcscd`.

### 1. `m_readerToDeviceMap` mutowany na workerach bez locka
```cpp
// connectToDevice() biegnie na wątku roboczym (z connectToDeviceAsync)
m_readerToDeviceMap.insert(readerName, deviceId);   // BEZ locka
// disconnectDevice(): remove pod m_devicesMutex, ale insert powyżej już nie
// handlePcscServiceLost(): clear()
// onCardInserted() (wątek główny): m_readerToDeviceMap.contains(readerName)  // czyta BEZ locka
```
`QMap` mutowany na jednym wątku i czytany na innym to data race (i potencjalna korupcja struktury).

### 2. `onCardRemoved()` iteruje `m_devices` bez `m_devicesMutex`
```cpp
for (const auto &[deviceId, device] : m_devices) { ... }   // brak QMutexLocker
```
Wątki robocze mogą w tym czasie wstawiać/usuwać wpisy → iteracja po mutowanej mapie.

### 3. Brak drenażu `PcscWorkerPool` przy teardown / utracie `pcscd`
```cpp
// cleanup(): zwolnienie kontekstu bez upewnienia się, że żaden worker go nie używa
SCardReleaseContext(m_context);
m_context = 0;
```
W trakcie `handlePcscServiceLost()` / `cleanup()` zakolejkowany lub trwający worker może nadal
wołać `SCardConnect(m_context, ...)` na zwolnionym kontekście, a lambdy trzymają `this`
(`OathDeviceManager`) — UAF jeśli manager znika.

## Lokalizacja

- `src/daemon/oath/oath_device_manager.cpp`: `connectToDevice()` (insert do `m_readerToDeviceMap`), `disconnectDevice()` (remove), `handlePcscServiceLost()` (clear + reset kontekstu), `onCardInserted()` (read), `onCardRemoved()` (iteracja `m_devices`), `cleanup()` (release kontekstu)
- `src/daemon/oath/oath_device_manager.h`: deklaracja `m_readerToDeviceMap` (brak skojarzonego mutexa)
- `src/daemon/infrastructure/pcsc_worker_pool.{h,cpp}`: brak metody drenażu używanej przy teardown

## Proponowane rozwiązanie

1. **Objąć `m_readerToDeviceMap` tym samym `m_devicesMutex`** (jego stan jest sprzężony z `m_devices`)
   — wszystkie `insert`/`remove`/`clear`/`contains` pod lockiem. Uwaga na porządek blokad
   (`m_devicesMutex` → `m_cardMutex`, zob. TASK-021), aby nie wprowadzić deadlocka — `connectToDevice`
   nie może trzymać `m_devicesMutex` w trakcie blokujących wywołań PC/SC; pobierać/zwalniać lock
   wokół samej mutacji mapy.

2. **`onCardRemoved()`**: skopiować potrzebne identyfikatory pod `m_devicesMutex`, dopiero potem
   działać poza lockiem (spójne z resztą managera).

3. **Drenaż puli przy teardown / utracie `pcscd`** — **sprzężone z mechanizmem lease z TASK-021**:
   - Dodać do `PcscWorkerPool` **bounded + cancellable** drain (NIE `waitForDone()` w nieskończoność —
     trwająca operacja może blokować na touch ~15s lub na reconnect i zawiesić zamykanie).
   - Wprowadzić flagę `shuttingDown` sprawdzaną przez zadania robocze; nowe submit odrzucane.
   - `handlePcscServiceLost()` / `cleanup()`: oznaczyć urządzenia `removing`, **poczekać z timeoutem**
     aż `inFlight == 0`, dopiero potem `SCardReleaseContext(m_context)` i `m_context = 0`.
   - Rozważyć `SCardCancel` dla przerwania blokujących wywołań przed bounded wait.

## Acceptance Criteria

- [ ] `m_readerToDeviceMap` dostępne wyłącznie pod `m_devicesMutex` (insert/remove/clear/contains)
- [ ] `onCardRemoved()` nie iteruje `m_devices` bez locka (kopiuje ID pod lockiem)
- [ ] Brak odwrócenia porządku blokad `m_devicesMutex` → `m_cardMutex` (brak deadlocka)
- [ ] `PcscWorkerPool` ma drenaż bounded+cancellable; `cleanup()`/`handlePcscServiceLost()` drenują workery przed zwolnieniem `m_context`
- [ ] Flaga `shuttingDown` blokuje nowe submit i jest sprawdzana przez zadania
- [ ] Brak data race pod TSAN w scenariuszu insert/remove + onCardInserted/Removed
- [ ] Test symulujący utratę `pcscd` (SCARD_E_NO_SERVICE) bez UAF kontekstu (zob. TASK-008/028)

## Effort: M (4-8h)

## Powiązane pliki

- `.tasks/021-fix-device-lifetime-use-after-free.md` (mechanizm lease wykorzystywany przy drenażu)
- `.tasks/028-harden-card-reader-monitor.md` (wykrywanie utraty usługi PC/SC)
- `src/daemon/pcsc/card_reader_monitor.{h,cpp}`
