# Code Review Tasks — KRunner YubiKey OATH Plugin

Backlog zadań z przeglądów kodu. **Trzy rundy:**

- **Runda 1 (001–020)** — przegląd skupiony na złożoności/refaktoryzacji. **W zasadzie ukończona** (audyt 2026-06-22 potwierdził realizację w kodzie po pracach v2.5.0).
- **Runda 2 (021–046)** — świeży przegląd kodu v2.5.0 (8-agentowy fan-out po podsystemach + adwersarialna weryfikacja każdego znaleziska + dyskusja z modelami GPT-5.2 i Gemini 2.5 Pro). **Skupienie przesunięte ze złożoności na KOREKTNOŚĆ** — dominują bezpieczeństwo wątkowe i pamięciowe w daemonie.
- **Runda 3 (047)** — przegląd całej aplikacji z 2026-12-22 pod kątem błędów i nowszych Qt 6.12, KF 6.33 i Plasmy 6.8. 133 ustalenia w jednym rejestrze, bo realizuje je jeden refaktor podzielony na etapy: [047](047-refactor-plasma-6.8.md).

---

## Runda 2 — nowe zadania (021–046)

32 zweryfikowane znaleziska scalono w 26 zadań. Nagłówkiem jest **jeden krytyczny, systemowy
problem własności**: surowy `OathDevice*` przekazywany przez granice wątków powoduje use-after-free
przy hot-unplug / „Forget" w trakcie trwających operacji async. Kilka zadań WYSOKI buduje na jego
naprawie (blokowanie stanu managera, race'y pól `OathDevice`, drain puli, przeniesienie blokujących
wywołań PC/SC poza wątek D-Bus/GUI).

### KRYTYCZNE (1)

| ID | Nazwa | Effort |
|----|-------|--------|
| 021 | [Use-after-free — surowy OathDevice* przez granice wątków](021-fix-device-lifetime-use-after-free.md) | L |

### WYSOKIE (5)

| ID | Nazwa | Effort |
|----|-------|--------|
| 022 | [Data race'y na stanie OathDeviceManager + brak drenażu puli](022-fix-manager-state-data-races.md) | M |
| 023 | [Data race na OathDevice::m_credentials i m_updateInProgress](023-fix-oath-device-credentials-race.md) | M |
| 024 | [Blokujące wywołania PC/SC na wątku D-Bus/głównym (reconnect)](024-offthread-blocking-pcsc.md) | M |
| 025 | [UAF + wyciek przy timeoucie sesji Portal RemoteDesktop](025-fix-portal-session-uaf-timeout.md) | M |
| 026 | [Wiszący singleton OathManagerProxy (s_instance + parent transient)](026-fix-dangling-oathmanagerproxy-singleton.md) | S |

### ŚREDNIE (11)

| ID | Nazwa | Effort |
|----|-------|--------|
| 027 | [Reentrancja w waitForModifierRelease + jednorazowy cache evdev](027-fix-reentrancy-i-evdev-cache-modifier-checker.md) | M |
| 028 | [Szersza detekcja utraty usługi PC/SC + usunięcie martwego kodu](028-harden-pcsc-service-loss-detection.md) | M |
| 029 | [Powiadomienie reconnect odradza się po ręcznym zamknięciu](029-fix-reconnect-notification-resurrect.md) | S |
| 030 | [Wyciek Connection + UAF w dialogu add-credential (deviceConnected)](030-fix-add-credential-dialog-connection-leak-uaf.md) | S |
| 031 | [Nieblokujące metody D-Bus SavePassword/ChangePassword/AddCredential](031-async-password-add-credential-dbus.md) | M |
| 032 | [Blokujące SavePassword/ChangePassword poza wątek GUI w KCM](032-move-blocking-password-ops-off-kcm-gui-thread.md) | M |
| 033 | [Utwardzenie SecretStorage — odzysk po blokadzie KWallet + restore-token](033-harden-secret-storage-kwallet-recovery.md) | M |
| 034 | [Nie loguj treści kodu OTP przy niezgodności schowka](034-stop-logging-otp-on-clipboard-mismatch.md) | S |
| 035 | [Match ID bez dyskryminatora urządzenia (duplikaty cross-device)](035-fix-credential-match-id-missing-device-discriminator.md) | S |
| 036 | [Zduplikowana gałąź status-word w Nitrokey calculateCode()](036-fix-nitrokey-calculatecode-duplicate-status-word.md) | S |
| 037 | [tr() → i18n() w komunikatach reconnect/auth w OathService](037-i18n-oath-service-reconnect-auth-strings.md) | S |

### NISKIE (9)

| ID | Nazwa | Effort |
|----|-------|--------|
| 038 | [YubiKey 5/4 FIPS błędnie jako „Nitrokey 3C" w deviceModelToString](038-fix-yubikey-fips-misclassified-as-nitrokey.md) | S |
| 039 | [Rozłożone porównanie wersji w detekcji Nitrokey (≥2.x zawodzi)](039-fix-decomposed-version-compare-nitrokey-detection.md) | S |
| 040 | [Symetryzacja InterfacesRemoved z InterfacesAdded (DeviceSession)](040-symmetric-interfaces-removed-devicesession.md) | S |
| 041 | [Wyciek QElapsedTimer w CopyToClipboard/TypeCode](041-fix-qelapsedtimer-leak-copy-type.md) | S |
| 042 | [Wymazywanie sekretu base32 w dialogu add-credential](042-wipe-base32-secret-add-credential-dialog.md) | S |
| 043 | [Async AddCredential przez proxy zamiast inline QDBusInterface](043-async-addcredential-przez-proxy-zamiast-inline-qdbusinterface.md) | S |
| 044 | [Unikalna per-instancja nazwa połączenia SQL w OathDatabase](044-unique-sql-connection-name-oath-database.md) | S |
| 045 | [Duplikaty/mylące stringi kategorii logowania (daemon vs krunner)](045-fix-duplicate-mislabeled-logging-categories.md) | S |
| 046 | [Nieaktualne komentarze o rozbieżności defaultów w KRunnerConfiguration](046-fix-stale-config-divergence-comments.md) | S |

### Sugerowana kolejność (Runda 2)

```
Faza 1 — korektność pamięci/wątków (daemon), KRYTYCZNE + zależne:
  021 (lifetime/lease)  →  022 (locki managera + drain)  →  023 (race m_credentials)
  (drain w 022 jest SPRZĘŻONY z mechanizmem lease z 021 — robić razem)
  025 (portal timeout UAF) i 026 (singleton) — niezależne, równolegle

Faza 2 — bezpieczeństwo + bugi widoczne dla użytkownika:
  034 (OTP w logach)  030 (leak/UAF dialog)  033 (KWallet/secret)
  029 (notyfikacja reconnect)  035 (duplikaty cross-device)  036 (Nitrokey hasło/touch)
  037 (i18n)  027 (reentrancja/evdev)  028 (detekcja utraty PC/SC)

Faza 3 — responsywność (po korektności):
  024 (reconnect off-thread; zależy od lease z 021)  031 (D-Bus async)  032 (KCM async)

Faza 4 — polish/hygiena + testy:
  038 039 040 041 042 043 044 045 046  +  008 (testy: dodać regresje ASAN/TSAN dla 021–024)
```

### Notatki z dyskusji (GPT-5.2 + Gemini 2.5 Pro, na realnych plikach)

- **UAF i data race'y potwierdzone** jako realne i wyzwalane codziennymi scenariuszami (wyjęcie klucza, „Forget", restart `pcscd`).
- **Odrzucono `shared_ptr<OathDevice>`**: `OathDevice` to `QObject` → zwolnienie ostatniego ref na workerze uruchomi `~QObject` na złym wątku. Wybrany model: **lease/refcount + odroczone `erase`** (destrukcja na wątku managera), z RAII `DeviceLease`.
- **`PcscWorkerPool` NIE serializuje per-urządzenie** (mimo dokumentacji — `deviceId` służy tylko do logów). Serializację sesji zapewnia `m_cardMutex` w `OathDevice`. Stąd problem jest czysto **lifetime**, nie serializacja.
- **Drain przy teardown** musi być **bounded + cancellable** (nie `waitForDone()` w nieskończoność — touch/reconnect zawiesi); sprzężony z naprawą 021.
- **Porządek blokad**: `m_devicesMutex` → `m_cardMutex` (nigdy odwrotnie).

---

## Runda 1 — status (001–020)

Audyt 2026-06-22 zweryfikował realizację względem bieżącego kodu. **Wszystkie zamknięte poza 008.**

| ID | Nazwa | Status |
|----|-------|--------|
| 001 | Refactor yk_oath_session | ZAMKNIĘTE (częściowo; 855 linii, kohezyjne) |
| 002 | Extract Device State Machine | ZAMKNIĘTE (częściowo) |
| 003 | Reduce Nesting credential_service | ✅ UKOŃCZONE |
| 004 | Complete Async Workflow | ✅ UKOŃCZONE |
| 005 | Audit Production Logging | ✅ DONE |
| 006 | Extract Magic Numbers | DONE (częściowo) |
| 007 | Improve OathDeviceObject | ✅ UKOŃCZONE |
| 008 | **Increase Test Coverage** | **PARTIAL — OTWARTE** (Portal/X11/UI + service-loss) |
| 009 | Documentation Review | DONE |
| 010 | Code Review Checklist | DONE |
| 011 | Fix Connection Leak (OathCredentialObject) | DONE (uwaga: adjacentny leak w `credential_service` → 030) |
| 012 | Fix Thread Safety CardReaderMonitor | DONE (atomic potwierdzone) |
| 013 | Deduplicate Credential Object Async | DONE |
| 014 | Fix KCM Icon Resolver Leak | ZAMKNIĘTE (RESOLVED — `unique_ptr` ownership) |
| 015 | Type Safety OathCredential Enums | DONE |
| 016 | Credential Proxy Cache Thread Safety | DONE (mutex potwierdzony) |
| 017 | Static Classes to Namespaces | DONE |
| 018 | Notification State Machine Cleanup | DONE (uwaga: brak gałęzi reconnect → 029) |
| 019 | Fix Logging Category Comments | ZAMKNIĘTE (RESOLVED; stringi/komentarze config → 045, 046) |
| 020 | D-Bus AsyncCall Error Handling | ZAMKNIĘTE (false positive) |

---

## Legenda i metryki

**Effort:** S (< 2h) · M (2-8h) · L (> 8h). **Priorytet:** KRYTYCZNY · WYSOKI · ŚREDNI · NISKI.

**Stan kodu (audyt 2026-06-22):**

| Metryka | Wartość |
|---------|---------|
| Największy plik | `oath_database.cpp` 881 linii (był 1182 dla yk_oath_session → teraz 855) |
| Markery TODO/FIXME/XXX (realne) | 0 (6 trafień grepa to placeholdery hex/D-Bus path) |
| Pliki testowe | 41 `test_*.cpp` |
| Runda 1 otwarte | 1 (008) |
| Runda 2 nowe | 26 (1 KRYTYCZNE, 5 WYSOKIE, 11 ŚREDNIE, 9 NISKIE) |

> Konwencja kotwiczenia: odwołania do kodu po **nazwie symbolu/funkcji**, nie `plik.cpp:NNN`
> (numery linii dryfują przy refaktorach).
