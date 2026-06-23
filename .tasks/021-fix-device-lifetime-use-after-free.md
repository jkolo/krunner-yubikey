# TASK-021: Use-after-free — surowy OathDevice* współdzielony przez granice wątków

## Priorytet: KRYTYCZNY

## Status: ⏳ W TOKU (2026-06-23) — fundament + 2 krytyczne migracje gotowe (multi-session)

> **Struktura: additive-then-migrate** (zalecenie advisora) — seria zielonych commitów zamiast
> jednego bloba. Po GO usera.
>
> **KRYTYCZNE ODKRYCIE (thread-affinity):** `OathDevice` jest konstruowany na **wątku workera**
> (`onCardInserted`→`connectToDeviceAsync`→PcscWorkerPool→`connectToDevice`→`createDevice`→
> `new OathDevice(..., this)`), z `this`(manager) jako parent cross-thread. Affinity = worker bez
> pętli zdarzeń → **`deleteLater()` NIE zadziała** dla deferred-erase. Dlatego deferred-erase
> marshaluje się do wątku **managera** (główny, ma pętlę) przez `QMetaObject::invokeMethod`, NIE
> `deleteLater`. (Głębszy, pre-istniejący problem: affinity OathDevice jest złamane — poza zakresem 021.)
>
> **ZROBIONE (commit):**
> - 1/N `feat: DeviceLease/refcount machinery` — RAII `DeviceLease` (move-only), `m_deviceRefs`
>   (inFlight + removing per device), `acquireDevice()`/`releaseDevice()`, deferred erase przez
>   `requestRemoveLocked()`/`eraseDeviceLocked()` w `disconnectDevice`/`removeDeviceFromMemory`.
>   `getDevice()` bez zmian → inFlight zawsze 0 → behavior-preserving. E2E 100%.
> - 2/N `fix: lease w generateCodeAsync/deleteCredentialAsync` — 2 podręcznikowe miejsca UAF
>   (raw device w QtConcurrent). Lease przez `shared_ptr` przechwytywany do workera. E2E (testGenerateCode) 100%.
>
> **DO ZROBIENIA (kolejne commity, kontynuacja):**
> - Migracja pozostałych konsumentów worker-UAF: `saveCredentialToDeviceAsync` (credential_service:705),
>   `device_lifecycle_service` (worker onDeviceConnected), `oath_action_coordinator`/`touch_workflow_coordinator`
>   (ścieżka touch/generate), `oath_service`, `password_service` (po 031 — gdy pójdą off-thread).
> - `getCredentials()` (aggregation, credential_service + manager) — per-device lease (uwaga: erase
>   jest już marshalowany na wątek główny, więc na wątku głównym jest serializowane; lease dla pewności).
> - Usunąć/ograniczyć `getDevice()` gdy wszyscy cross-thread konsumenci na lease.
> - **Test ASAN** (overlap z 008): „Forget/hot-unplug w trakcie generateCodeAsync" — napisać, podpiąć,
>   uruchomić pod `-fsanitize=address` w kontenerze/CI (lokalnie headless niewykonalne) PRZED zaufaniem.
> - Powiązane: 022 (drain: `sendPostedEvents(DeferredDelete)` przed `SCardReleaseContext`), 023, 024, 031, 032.

## Problem

Serwisy daemona pobierają **surowy** `OathDevice*` z managera, a następnie używają go na
wątku roboczym `PcscWorkerPool` / `QtConcurrent`. Czas życia urządzenia jest sterowany przez
`std::map<QString, std::unique_ptr<OathDevice>> m_devices` w `OathDeviceManager`. Gdy w trakcie
trwającej operacji asynchronicznej nastąpi **hot-unplug** (`onCardRemoved()`) lub użytkownik
wybierze **„Forget"** (`disconnectDevice()` / `removeDeviceFromMemory()` → `m_devices.erase()`),
`unique_ptr` natychmiast niszczy obiekt, a wątek roboczy dereferencjonuje zwolnioną pamięć.

```cpp
// OathDeviceManager::getDevice() — zwraca surowy wskaźnik spod locka
return it->second.get();          // wskaźnik „ucieka" poza m_devicesMutex

// CredentialService::generateCodeAsync() — wskaźnik trafia do workera
auto *device = m_deviceManager->getDevice(deviceId);
QtConcurrent::run([this, device, ...] {
    auto result = device->generateCode(credentialName);   // <-- może być już zniszczony
});

// disconnectDevice() / onCardRemoved() — natychmiastowa destrukcja
m_devices.erase(deviceId);        // ~OathDevice() biegnie, gdy worker wciąż go trzyma
```

### Dlaczego to jest realne (potwierdzone w przeglądzie + dyskusji z GPT-5.2 i Gemini 2.5 Pro)

- Wskaźnik jest pobierany **pod** `m_devicesMutex`, ale używany **po** zwolnieniu locka.
- `erase()` jest natychmiastowy i deterministyczny — brak jakiegokolwiek odroczenia.
- Scenariusze użytkownika, które to wyzwalają, są codzienne: wyjęcie klucza w trakcie
  generowania kodu / oczekiwania na touch, „Forget", restart `pcscd`.
- **NIE** jest to problem serializacji sesji — `m_session` (niethreadsafe) jest już chroniona
  przez `m_cardMutex` wewnątrz metod `OathDevice`. To czysto problem **czasu życia obiektu**.

### Dlaczego NIE `shared_ptr<OathDevice>`

Pierwotnie rozważano zamianę `unique_ptr` → `shared_ptr<OathDevice>`. Dyskusja z dwoma modelami
odrzuciła to jako gorsze rozwiązanie: **`OathDevice` jest `QObject`** (`class OathDevice : public
QObject` + `Q_OBJECT`). Jeśli ostatni `shared_ptr` zostanie zwolniony na wątku roboczym, destruktor
`~QObject` wykona się na **niewłaściwym wątku** (Qt: zachowanie niezdefiniowane/odradzane — dotyczy
dzieci, sygnałów, timerów). Wymagałoby to custom deletera marshalującego `deleteLater` na wątek
obiektu, co komplikuje cykl życia i grozi cyklami referencji w lambdach z kolejkowanymi sygnałami.

## Lokalizacja

Źródła wycieku wskaźnika i destrukcji:
- `src/daemon/oath/oath_device_manager.cpp`: `getDevice()`, `getDeviceOrFirst()`, `getCredentials()`, `disconnectDevice()` (erase), `removeDeviceFromMemory()` (erase)
- `src/daemon/oath/oath_device_manager.h`: deklaracja `m_devices`, `m_devicesMutex`

Konsumenci surowego wskaźnika na wątkach roboczych:
- `src/daemon/services/credential_service.cpp`: `generateCodeAsync()`, `deleteCredentialAsync()`, `saveCredentialToDeviceAsync()`
- `src/daemon/services/device_lifecycle_service.cpp`: worker w `onDeviceConnected`
- `src/daemon/services/password_service.cpp`: `savePassword()`, `changePassword()`
- `src/daemon/services/oath_service.cpp`
- `src/daemon/actions/oath_action_coordinator.cpp`
- `src/daemon/workflows/touch_workflow_coordinator.cpp`

## Proponowane rozwiązanie

Model **lease / in-flight refcount + odroczone `erase`** (manager zachowuje `unique_ptr`,
workery „wypożyczają" urządzenie; destrukcja zawsze na wątku managera). Rekomendacja zgodna
GPT-5.2 + Gemini 2.5 Pro.

1. **Refcount + flaga `removing` per urządzenie**, trzymane razem z `unique_ptr` pod `m_devicesMutex`:
   ```cpp
   struct DeviceSlot {
       std::unique_ptr<OathDevice> device;
       int inFlight = 0;        // liczba aktywnych lease
       bool removing = false;   // zaplanowane usunięcie
   };
   std::map<QString, DeviceSlot> m_devices;   // pod m_devicesMutex
   ```

2. **RAII `DeviceLease`** zamiast surowego `OathDevice*` — gwarantuje zwolnienie nawet przy wyjątku/early-return:
   ```cpp
   class DeviceLease {                 // move-only
       OathDeviceManager *m_manager;
       OathDevice *m_device;
   public:
       ~DeviceLease() { if (m_device) m_manager->releaseDevice(m_device->deviceId()); }
       OathDevice *operator->() const { return m_device; }
       explicit operator bool() const { return m_device != nullptr; }
       // move ctor/assign; copy = delete
   };
   // acquireDevice(id): pod m_devicesMutex — jeśli !removing → ++inFlight, zwróć lease; inaczej pusty
   ```
   Workery przechwytują `lease = std::move(...)` zamiast surowego wskaźnika.

3. **Odroczone usuwanie**: `disconnectDevice()` / `removeDeviceFromMemory()` / `onCardRemoved()`
   ustawiają `removing = true` (blokując nowe lease) i usuwają slot **tylko gdy `inFlight == 0`**.
   Gdy `inFlight > 0`, ostatni `releaseDevice()` (po `--inFlight`) wykonuje rzeczywiste
   `m_devices.erase()` — zawsze na wątku, na którym zwalniany jest lease; należy zapewnić, że
   destrukcja trafia na wątek managera (np. `QMetaObject::invokeMethod(manager, deleteLater-equivalent)`).

4. **Porządek blokad** (krytyczne — guard przed deadlockiem): zawsze `m_devicesMutex` → `m_cardMutex`,
   nigdy odwrotnie. `acquireDevice/releaseDevice` biorą `m_devicesMutex`; operacje na urządzeniu
   biorą `m_cardMutex` — żadna ścieżka nie może próbować odwrotnej kolejności.

### Sprzężenie z innymi zadaniami

- **TASK-022** (blokady stanu managera + drain puli) korzysta z tego samego mechanizmu lease do
  drenażu przy teardown / utracie `pcscd` — implementować razem lub bezpośrednio po 021.
- **TASK-024** (przeniesienie blokujących wywołań PC/SC poza wątek) wydłuża życie workerów, więc
  zaostrza skutki tego UAF; korektność czasu życia (021) musi być pierwsza.

## Acceptance Criteria

- [ ] Żaden worker / lambda asynchroniczna nie przechowuje surowego `OathDevice*` przez granicę locka
- [ ] `getDevice()`/`getDeviceOrFirst()` zastąpione przez `acquireDevice()` zwracające RAII lease (lub równoważny mechanizm); surowe gettery usunięte lub ograniczone do dostępu pod lockiem
- [ ] `disconnectDevice`/`removeDeviceFromMemory`/`onCardRemoved` nie niszczą urządzenia, gdy `inFlight > 0`
- [ ] Destrukcja `OathDevice` zawsze na wątku managera/głównym (nigdy na workerze)
- [ ] Udokumentowany i przestrzegany porządek blokad `m_devicesMutex` → `m_cardMutex`
- [ ] Test symulujący „Forget"/hot-unplug w trakcie `generateCodeAsync` (zob. TASK-008) — brak UAF pod ASAN
- [ ] Istniejące testy przechodzą

## Effort: L (> 8h)

## Powiązane pliki

- `src/daemon/oath/oath_device.h` (potwierdzenie: `OathDevice` to `QObject`)
- `src/daemon/infrastructure/pcsc_worker_pool.{h,cpp}` (workery wykonujące operacje)
- `.tasks/022-fix-manager-state-data-races.md`, `.tasks/024-offthread-blocking-pcsc.md`
