# TASK-024: Blokujące wielosekundowe wywołania PC/SC na wątku D-Bus/głównym (ścieżka reconnect)

## Priorytet: WYSOKI

## Status: ⏳ CORE UKOŃCZONE (2026-06-23) — runtime-verification + sub-parts pending

> **ZROBIONE (commit):** główna ścieżka reconnectu zdjęta z wątku timera/D-Bus.
> `DeviceReconnectCoordinator::onTimeout()` nie woła już `m_reconnectFunc` blokująco — zatrzymuje
> timer i submituje func do `PcscWorkerPool` (priorytet `UserInteraction`), a wynik dostarcza z
> powrotem na wątek koordynatora przez `QMetaObject::invokeMethod(..., QueuedConnection)` (cleanup +
> `reconnectCompleted`). Reconnect func w `OathDeviceManager::reconnectDeviceAsync` trzyma teraz
> **DeviceLease** (`acquireDevice`) zamiast raw `getDevice` (TASK-021), bo biegnie na workerze.
> Build daemona + clang-tidy bez błędów; E2E 100% (brak regresji ogólnej).
>
> **DO ZROBIENIA (sub-parts + weryfikacja):**
> - Ścieżka akcji bez touch: `OathActionCoordinator::executeActionInternal()` nadal woła synchroniczny
>   `generateCode()` — przenieść off-thread (overlap z architekturą akcji).
> - `ReconnectWorkflowCoordinator::onDeviceAuthenticationSuccess()` — ścieżka async.
> - Komentarz w `reconnectCardHandle()` — uaktualnić.
> - **Weryfikacja runtime: brak happy-path testu reconnectu headless** — wymaga sprzętu (wyjęcie/
>   włożenie klucza) lub symulacji w teście; potwierdzić, że reconnect po timeoucie odzyskuje urządzenie
>   i nie blokuje D-Bus (`dbus-monitor`/log). Build-green NIE weryfikuje tej ścieżki.

## Problem

Większość operacji PC/SC biegnie poza wątkiem D-Bus przez `PcscWorkerPool`, ale **ścieżka
reconnectu i akcji bez touch** wykonuje wielosekundowe wywołania PC/SC synchronicznie na wątku
D-Bus / głównym, blokując pętlę zdarzeń (zawieszony D-Bus, brak responsywności).

```cpp
// DeviceReconnectCoordinator::onTimeout() — na wątku, na którym tyka QTimer (główny/D-Bus)
//   → OathDeviceManager dispatch → OathDevice::reconnectCardHandle() (blokujące SCardConnect itd.)
// (stary komentarz w reconnectCardHandle() sugeruje wykonanie poza wątkiem — nieaktualny)

// OathActionCoordinator::executeActionInternal() — gałąź bez touch:
//   synchroniczne generateCode() (blokujące PC/SC) na wątku akcji

// ReconnectWorkflowCoordinator::onDeviceAuthenticationSuccess() — podobna synchroniczna ścieżka
```

### Charakter problemu

- To problem **responsywności**, nie korektności pamięci — ale wydłuża życie operacji, więc
  **zaostrza skutki UAF z TASK-021**. Dlatego: korektność czasu życia (021–023) **najpierw**,
  potem to zadanie.
- Ścieżka reconnectu jest właśnie tą, na której operacja może długo blokować (oczekiwanie na
  ponowne pojawienie się czytnika) — najgorsze miejsce na blokadę wątku D-Bus.

## Lokalizacja

- `src/daemon/infrastructure/device_reconnect_coordinator.cpp`: `onTimeout()`
- `src/daemon/oath/oath_device_manager.cpp`: dispatch reconnectu
- `src/daemon/oath/oath_device.cpp`: `reconnectCardHandle()` (+ nieaktualny komentarz o wątku)
- `src/daemon/actions/oath_action_coordinator.cpp`: `executeActionInternal()` — gałąź bez touch
- `src/daemon/workflows/reconnect_workflow_coordinator.cpp`: `onDeviceAuthenticationSuccess()`

## Proponowane rozwiązanie

1. Przenieść blokujące wywołania PC/SC (reconnect + `generateCode` bez touch na ścieżce reconnectu)
   na `PcscWorkerPool` (priorytet `UserInteraction`), spójnie z resztą operacji asynchronicznych.
2. Wynik dostarczać przez sygnały Qt (jak istniejące `*Async()` / fire-and-forget), nie blokując
   wątku wywołującego.
3. Operacja na workerze musi trzymać **lease** urządzenia (TASK-021), aby reconnect nie dotknął
   zniszczonego `OathDevice`.
4. Zaktualizować/zlikwidować nieaktualny komentarz w `reconnectCardHandle()` o wykonaniu poza wątkiem.

## Acceptance Criteria

- [ ] `DeviceReconnectCoordinator::onTimeout()` nie wykonuje blokującego PC/SC na wątku timera
- [ ] Ścieżka akcji bez touch nie woła synchronicznego `generateCode()` na wątku D-Bus/głównym
- [ ] `ReconnectWorkflowCoordinator` używa ścieżki asynchronicznej
- [ ] Operacje reconnectu trzymają lease urządzenia (zależność od TASK-021)
- [ ] Komentarze w `reconnectCardHandle()` zgodne z faktycznym wątkiem wykonania
- [ ] Brak zauważalnego zablokowania D-Bus podczas reconnectu (weryfikacja `dbus-monitor`/log)

## Effort: M (4-8h)

## Powiązane pliki

- `.tasks/021-fix-device-lifetime-use-after-free.md` (lease — warunek bezpiecznego reconnectu)
- `.tasks/004-complete-async-clipboard-workflow.md` (DONE — wzorzec async dla akcji)
- `src/daemon/infrastructure/pcsc_worker_pool.{h,cpp}`
