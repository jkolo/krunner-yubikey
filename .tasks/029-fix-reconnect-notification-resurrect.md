# TASK-029: Powiadomienie reconnect odradza się co sekundę po ręcznym zamknięciu

## Priorytet: ŚREDNI

## Status: ✅ UKOŃCZONE (2026-06-23)

> Zaimplementowane (wariant iterowany): `onNotificationClosed()` iteruje po wszystkich
> czterech `TimedNotificationState` (m.in. `m_reconnect`), zeruje `id` i zatrzymuje timer;
> guard `id == 0` chroni nieaktywne stany. TDD: dodany `testOnNotificationClosed_Reconnect_DisarmsTimer`
> — RED (timer reconnect aktywny po zamknięciu) → GREEN. `test_notification_orchestrator` 38/38,
> clang-tidy bez błędów. Cancel (`cancel_reconnect`) nietknięty.

## Problem

`NotificationOrchestrator::onNotificationClosed()` obsługuje zamknięcie powiadomienia tylko dla trzech z czterech stanów: `m_code`, `m_touch` i `m_modifier`. Brakuje gałęzi dla `m_reconnect`:

```cpp
void NotificationOrchestrator::onNotificationClosed(uint id, uint reason)
{
    qCDebug(NotificationOrchestratorLog) << "Notification closed - ID:" << id << "reason:" << reason;

    if (id == m_code.id) {
        m_code.id = 0;
        m_code.timer->stop();
    } else if (id == m_touch.id) {
        m_touch.id = 0;
        m_touch.timer->stop();
    } else if (id == m_modifier.id) {
        m_modifier.id = 0;
        m_modifier.timer->stop();
    }
    // BRAK: else if (id == m_reconnect.id) { ... }
}
```

Powiadomienie reconnect jest pokazywane przez `showReconnectNotification()` z `timeout=0` (zamykanie ręczne) i z uruchomionym timerem aktualizacji co 1s (`m_reconnect.timer->start(1000)` na końcu metody). Slot tego timera, `updateReconnectNotification()`, woła `updateNotificationWithProgress(m_reconnect, ...)`, które dopóki `state.id != 0` co tick wywołuje `updateNotification(state.id, ...)` — czyli `Notify` z `replaces_id = m_reconnect.id`.

Gdy użytkownik zamknie powiadomienie "Connect YubiKey" **ręcznie** (przesunięcie/zamknięcie, a nie przyciskiem Cancel), `m_reconnect.id` nigdy nie zostaje wyzerowane, a timer nadal tyka. Zgodnie ze specyfikacją freedesktop.org, gdy `replaces_id` wskazuje na powiadomienie, które już nie istnieje, serwer tworzy **nowe** powiadomienie. Efekt: zamknięte powiadomienie odradza się co sekundę, aż do upływu `DeviceReconnectTimeout` (domyślnie 30s), gdy `ReconnectWorkflowCoordinator` w końcu wywoła `closeReconnectNotification()`.

Z punktu widzenia użytkownika: niemożliwe do zamknięcia, cyklicznie pojawiające się powiadomienie o urgency Critical (omija Do-Not-Disturb) przez ~30s.

Ścieżka przycisku Cancel w samym powiadomieniu **jest** obsłużona — `onNotificationActionInvoked()` reaguje na akcję `cancel_reconnect`. Zepsuta jest wyłącznie ścieżka zewnętrznego zamknięcia.

## Lokalizacja

- `src/daemon/workflows/notification_orchestrator.cpp` — `NotificationOrchestrator::onNotificationClosed()` (brak gałęzi `m_reconnect`).
- `src/daemon/workflows/notification_orchestrator.cpp` — `NotificationOrchestrator::showReconnectNotification()` (start timera `m_reconnect.timer->start(1000)`).
- `src/daemon/workflows/notification_orchestrator.cpp` — `NotificationOrchestrator::updateReconnectNotification()` oraz wspólny `updateNotificationWithProgress()` (re-issue `updateNotification` dopóki `state.id != 0`).
- `src/daemon/workflows/notification_orchestrator.h` — struktura `TimedNotificationState` (cztery jednolite instancje: `m_code`, `m_touch`, `m_modifier`, `m_reconnect`).

## Proponowane rozwiązanie

Minimalna poprawka — dodać brakującą gałąź w `onNotificationClosed()`, lustrzaną do pozostałych trzech:

```cpp
} else if (id == m_reconnect.id) {
    qCDebug(NotificationOrchestratorLog) << "Reconnect notification closed";
    m_reconnect.id = 0;
    m_reconnect.timer->stop();
}
```

Ponieważ po refaktorze z TASK-018 wszystkie cztery instancje `TimedNotificationState` są jednolite, lepszym strukturalnie rozwiązaniem jest iteracja po kolekcji stanów, co zapobiega ponownemu powstaniu takiej asymetrii w przyszłości:

```cpp
void NotificationOrchestrator::onNotificationClosed(uint id, uint reason)
{
    qCDebug(NotificationOrchestratorLog) << "Notification closed - ID:" << id << "reason:" << reason;

    for (TimedNotificationState *state : {&m_code, &m_touch, &m_modifier, &m_reconnect}) {
        if (id == state->id) {
            state->id = 0;
            state->timer->stop();
            return;
        }
    }
}
```

Uwaga: `id == 0` to stan nieaktywny — pętla musi pomijać dopasowanie, gdy `id` wejściowe wynosi 0 (lub gdy `state->id == 0`), aby zamknięcie jednego powiadomienia nie zerowało przypadkiem nieaktywnego stanu o `id == 0`. W praktyce serwer nie zgłasza zamknięcia dla id=0, ale warto dodać warunek obronny `if (state->id != 0 && id == state->id)`.

## Acceptance Criteria

- [ ] `onNotificationClosed()` zeruje `m_reconnect.id` i zatrzymuje `m_reconnect.timer` gdy zamknięte zostanie powiadomienie reconnect.
- [ ] Ręczne zamknięcie powiadomienia "Connect YubiKey" (zewnętrzne, nie przyciskiem Cancel) NIE powoduje jego ponownego pojawienia się w kolejnych sekundach.
- [ ] Logika obsługi zamknięcia nie tworzy regresji dla `m_code`, `m_touch`, `m_modifier` (każdy z nich nadal poprawnie zeruje id i zatrzymuje timer).
- [ ] Dopasowanie po `id` jest odporne na `id == 0` (nieaktywny stan nie zostaje błędnie wyzerowany).
- [ ] Przycisk Cancel w powiadomieniu (`cancel_reconnect`) nadal działa bez zmian.
- [ ] Test jednostkowy weryfikujący, że po wyemitowaniu `onNotificationClosed(m_reconnect.id, ...)` kolejny tick timera nie wywołuje `updateNotification` (stan rozbrojony).

## Effort: S (< 2h)

## Powiązane pliki

- `src/daemon/workflows/notification_orchestrator.cpp`
- `src/daemon/workflows/notification_orchestrator.h`
- `src/daemon/workflows/reconnect_workflow_coordinator.*` (`ReconnectWorkflowCoordinator` — single-shot timeout `DeviceReconnectTimeout`, który dziś maskuje błąd po ~30s).
- TASK-018 (`018-notification-state-machine-cleanup.md`, status DONE) — refaktor SRP, który utworzył jednolite instancje `TimedNotificationState`. TASK-018 nie dotykał pokrycia gałęzi w `onNotificationClosed()`, więc niniejszy defekt jest osobnym, dotąd nierozwiązanym brakiem, a nie regresją tamtego zadania.
