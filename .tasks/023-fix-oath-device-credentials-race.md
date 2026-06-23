# TASK-023: Data race na OathDevice::m_credentials i m_updateInProgress

## Priorytet: WYSOKI

## Status: ✅ UKOŃCZONE (2026-06-23) — TSAN-pending

> Zaimplementowane (Wariant A): `m_updateInProgress` → `std::atomic<bool>`, guard
> `if (m_updateInProgress.exchange(true)) return;`, reset `.store(false)`. `m_credentials`
> chronione `m_cardMutex`: zapis w workerze `updateCredentialCacheAsync` opakowany lockiem,
> `generateCode()` czyta pod lockiem (już było), gettery `credentials()` w `YubiKeyOathDevice`
> i `NitrokeyOathDevice` lockują `m_cardMutex` (uczyniony `mutable`). `isUpdateInProgress()` →
> atomic `.load()`. `#include <atomic>`. Build daemona + clang-tidy bez błędów; `test_credential_service`
> 15/15, `test_device_lifecycle_service` 13/13. Porządek blokad zachowany (getCredentials zwalnia
> m_devicesMutex przed credentials()→m_cardMutex). Weryfikacja TSAN odłożona (jak 021 ASAN — kontener/CI).

## Problem

`OathDevice::updateCredentialCacheAsync()` zapisuje stan obiektu z wątku `QtConcurrent`
**bez** `m_cardMutex`, podczas gdy ten sam stan jest czytany pod `m_cardMutex` (w `generateCode()`)
oraz **bez locka** przez getter `credentials()`.

```cpp
// updateCredentialCacheAsync() — guard check-then-act na zwykłym bool (TOCTOU)
if (m_updateInProgress) return;
m_updateInProgress = true;
auto future = QtConcurrent::run([this, passwordToUse]() {
    const QList<OathCredential> credentials = fetchCredentialsSync(passwordToUse);
    m_credentials = credentials;     // <-- ZAPIS bez m_cardMutex (fetchCredentialsSync już zwolnił lock)
    m_updateInProgress = false;      // <-- zapis zwykłego bool z workera
    Q_EMIT credentialCacheFetched(credentials);
});

// generateCode(): QMutexLocker locker(&m_cardMutex);  ... iteracja po m_credentials  (ODCZYT pod lockiem)
// yubikey_oath_device.h / nitrokey_oath_device.h:
//   QList<OathCredential> credentials() const override { return m_credentials; }   // ODCZYT BEZ locka
//   bool isUpdateInProgress() const override { return m_updateInProgress; }        // ODCZYT BEZ locka
```

### Dwa odrębne błędy (potwierdzone GPT-5.2 + Gemini 2.5 Pro)

1. **`m_credentials`** — `QList` (copy-on-write) zapisywany na workerze, równolegle czytany przez
   `generateCode()` (pod `m_cardMutex`) i lock-free przez `credentials()` wołany przez
   `OathDeviceManager::getCredentials()` na wątku głównym/D-Bus. Współbieżny zapis vs kopia/iteracja
   copy-on-write QList to **UB / korupcja**, nie „nieszkodliwy" torn read. Implicit sharing Qt
   **nie** czyni współbieżnego read/write bezpiecznym.

2. **`m_updateInProgress`** — zwykły `bool`; `if (m_updateInProgress)` + `m_updateInProgress = true`
   to klasyczny TOCTOU: dwa wątki mogą przejść check równocześnie i uruchomić dwa równoległe fetch.

`setState()` używa **osobnego** `m_stateMutex` — nie chroni tych pól.

## Lokalizacja

- `src/daemon/oath/oath_device.cpp`: `updateCredentialCacheAsync()` (zapis `m_credentials`, flaga), `generateCode()` (odczyt pod `m_cardMutex`), `fetchCredentialsSync()` (zwalnia `m_cardMutex` przed zapisem w lambdzie)
- `src/daemon/oath/oath_device.h`: deklaracje `m_credentials` (plain `QList`), `m_updateInProgress` (plain `bool`)
- `src/daemon/oath/yubikey_oath_device.h` oraz `nitrokey_oath_device.h`: gettery `credentials()` / `isUpdateInProgress()` (bez locka)

## Proponowane rozwiązanie

1. **`m_updateInProgress` → `std::atomic<bool>`** z atomowym test-and-set:
   ```cpp
   if (m_updateInProgress.exchange(true)) return;   // ktoś już aktualizuje
   // ... worker na końcu: m_updateInProgress.store(false);
   ```

2. **`m_credentials`** — wybrać jedną spójną strategię (obie poprawne):
   - **Wariant A (prostszy): `m_cardMutex` na zapisie i WSZYSTKICH odczytach.** Objąć lockiem zapis
     w lambdzie workera oraz odczyty w getterach `credentials()` (w obu klasach pochodnych). Wtedy
     `generateCode()` (już pod `m_cardMutex`) jest spójny.
   - **Wariant B (idiomatyczny Qt): marshaling na wątek obiektu.** Worker tylko liczy, a zapis robi
     na wątku `OathDevice` przez `QMetaObject::invokeMethod(this, ..., Qt::QueuedConnection)`. Uwaga:
     wtedy odczyt w `generateCode()` (na workerze, pod `m_cardMutex`) nadal musi być skoordynowany z
     tym zapisem — czyli i tak należy objąć `m_credentials` `m_cardMutex` lub czytać snapshot pod lockiem.
   - Rekomendacja: **Wariant A** jako minimalny i wystarczający; getter zwraca kopię spod locka.

3. Zachować porządek blokad zgodny z TASK-021/022 (`m_devicesMutex` → `m_cardMutex`).

## Acceptance Criteria

- [ ] `m_updateInProgress` jest `std::atomic<bool>`, guard używa `exchange(true)`
- [ ] `m_credentials` zapisywane i odczytywane spójnie pod `m_cardMutex` (lub równoważnie bezpiecznie)
- [ ] Gettery `credentials()` w `YubiKeyOathDevice` i `NitrokeyOathDevice` nie czytają `m_credentials` bez synchronizacji
- [ ] Brak ścieżki, na której worker pisze `m_credentials` bez ochrony
- [ ] Brak data race pod TSAN przy równoległym `updateCredentialCacheAsync` + `generateCode`/`credentials()`
- [ ] Istniejące testy przechodzą

## Effort: M (2-4h)

## Powiązane pliki

- `.tasks/021-fix-device-lifetime-use-after-free.md`, `.tasks/022-fix-manager-state-data-races.md`
- `src/daemon/oath/oath_device_manager.cpp` (`getCredentials()` — konsument gettera)
