# TASK-027: Reentrancja w waitForModifierRelease + jednorazowy cache klawiatur evdev

## Priorytet: ŚREDNI

## Status: ⏳ CZĘŚCIOWO UKOŃCZONE (2026-06-23) — busy-guard odłożony

> Zaimplementowane:
> - **(a1) Reentrancja — root cause:** usunięto `QCoreApplication::processEvents(AllEvents, ...)`
>   z pętli `waitForModifierRelease()`; stan modyfikatorów czytany on-demand (EVIOCGKEY/XQueryKeymap),
>   bez pompowania pętli → reentrantne NoReply `TypeCode`/`CopyToClipboard` nie są już dostarczane
>   w trakcie oczekiwania.
> - **(b1) Cache evdev:** pusty wynik nie jest cache'owany trwale — re-enumeracja, gdy cache pusty.
> - **(b2) Stale fd:** `EVIOCGKEY < 0` ustawia `g_evdev_needs_refresh`; następny check woła
>   `cleanupEvdevDevices()` (dotąd martwa, teraz używana) i re-enumeruje (brak wycieku fd).
> Build daemona + clang-tidy bez błędów; `test_modifier_key_checker` 8/8.
>
> **ODŁOŻONE — (a2) busy-guard:** graf wywołań akcji jest spleciony (`executeActionWithNotification`
> jest jednocześnie wejściem D-Bus i wywołaniem wewnętrznym z `executeActionInternal`;
> `executeTypeAction`→`executeCopyAction` fallback). Prosty flag-guard odrzucałby legalne wywołania
> wewnętrzne/fallback (zepsułby typowanie). Poprawny guard = liczenie głębokości na prawdziwym
> top-entry (wiele per-credential metod D-Bus) — do zaprojektowania RAZEM z refaktorem async
> (TASK-031/032 + Tier B), który zmienia okna reentrancji (Portal `loop.exec()`). Root cause
> reentrancji jest już naprawiony przez (a1). Hot-plug ADD przy niepustym cache wykrywany tylko
> przez ścieżkę empty/stale (nie proaktywnie) — pełny hot-plug wymagałby watchera `/dev/input`.

## Problem

Plik `src/daemon/input/modifier_key_checker.cpp` zawiera dwie odrębne wady. Obie dotyczą domyślnej ścieżki Wayland (sprawdzanie modyfikatorów przed wpisaniem kodu OTP).

### (a) Reentrancja w `ModifierKeyChecker::waitForModifierRelease()`

Pętla oczekiwania na zwolnienie modyfikatorów pompuje główną pętlę zdarzeń:

```cpp
while (timer.elapsed() < timeoutMs) {
    // Process events to keep UI responsive and update keyboard state
    QCoreApplication::processEvents(QEventLoop::AllEvents, pollIntervalMs);

    QThread::msleep(pollIntervalMs);

    if (!hasModifiersPressed()) {
        return true;
    }
}
```

Ścieżka wywołania jest synchroniczna i kończy się na **głównym wątku (D-Bus)** demona:

- `OathCredentialObject::TypeCode()` / `CopyToClipboard()` → `executeWithCodeGeneration()` rejestruje `connect(... CredentialService::codeGenerated ... this ...)` z `this` jako kontekstem. `OathCredentialObject` żyje na głównym wątku, więc callback po wygenerowaniu kodu jest dostarczany przez **queued connection z powrotem na główny wątek**.
- Callback woła `OathActionCoordinator::executeTypeOnly()` / `executeActionWithNotification()` → `ActionExecutor::executeTypeAction()` (`action_executor.cpp`) → `checkAndWaitForModifiers()` → `ModifierKeyChecker::waitForModifierRelease()`.

Metody D-Bus `TypeCode()` i `CopyToClipboard()` są **NoReply (fire-and-forget)**. Ponieważ `processEvents(QEventLoop::AllEvents, ...)` pompuje pętlę dyspozytora D-Bus na tym samym wątku, **kolejne przychodzące wywołanie `TypeCode()`/`CopyToClipboard()` może zostać dostarczone reentrantnie**, podczas gdy pierwsza akcja typowania nadal czeka na zwolnienie modyfikatorów. Brak jakiegokolwiek strażnika "busy" na poziomie wykonywania akcji — przeplecione operacje mogą jednocześnie używać tego samego `PortalTextInput`/`ClipboardManager`, dawać zdublowane powiadomienia i typować dwa kody na zmianę. Okno wyzwolenia jest aktywne nawet do 15 s (`RELEASE_WAIT_SECONDS` w `action_executor.cpp`).

Drugorzędny efekt — wątpliwa „latencja x2”: po `processEvents(...)` następuje `QThread::msleep(pollIntervalMs)`. Wbrew opisowi w propozycji **nie jest to niezawodne podwojenie** czasu odpytywania — `processEvents(AllEvents, maxtime)` wraca natychmiast, gdy kolejka zdarzeń jest pusta, więc dodatkowe oczekiwanie pojawia się tylko wtedy, gdy faktycznie są oczekujące zdarzenia. To efekt marginalny; właściwą wadą jest reentrancja.

### (b) Jednorazowy (one-shot) cache urządzeń evdev — ślepy na hot-plug

`initializeEvdevDevices()` enumeruje `/dev/input/event*` tylko RAZ i cache'uje wynik na zawsze — także wynik **pusty**:

```cpp
bool initializeEvdevDevices()
{
    if (g_evdev_initialized) {
        return !g_keyboards.empty();   // wczesny powrót na zawsze
    }
    // ... enumeracja /dev/input/event0..1023 ...
    g_evdev_initialized = true;
    // ...
}
```

Statyki plikowe `g_keyboards` i `g_evdev_initialized`, oraz `cleanupEvdevDevices()` która **nigdy nie jest wołana**.

Konsekwencje — należy rozdzielić to, co zawsze prawdziwe, od warunkowego:

- **Zawsze:** klawiatura podłączona (hot-plug) po pierwszej inicjalizacji nigdy nie zostanie wykryta. Deskryptory dla odłączonych klawiatur nie są nigdy odświeżane ani zamykane — `isKeyPressedEvdev()` na nieaktualnym fd po prostu robi `continue` przy `EVIOCGKEY < 0` (wyciek fd, brak rekonstrukcji cache).
- **Warunkowo:** „demon typuje OTP przy wciśniętym Ctrl/Alt” zachodzi tylko, gdy evdev przy pierwszym sprawdzeniu znajdzie **zero** klawiatur (np. brak uprawnień do `/dev/input`) **oraz** zmienna `$DISPLAY` jest nieustawiona. W przeciwnym razie `getCurrentModifiers()` przełącza się na fallback X11/XQueryKeymap i nadal poprawnie sprawdza modyfikatory. Gdy jednak oba warunki są spełnione, jednorazowy pusty cache **trwale wyłącza** zabezpieczenie „czekaj na zwolnienie modyfikatorów”.

## Lokalizacja

- `src/daemon/input/modifier_key_checker.cpp`:
  - `ModifierKeyChecker::waitForModifierRelease()` — `processEvents(QEventLoop::AllEvents, ...)` + `msleep` (reentrancja)
  - `initializeEvdevDevices()` — wczesny powrót oparty o `g_evdev_initialized`
  - statyki plikowe `g_keyboards`, `g_evdev_initialized` (przestrzeń anonimowa)
  - `cleanupEvdevDevices()` — `[[maybe_unused]]`, nigdy nie wołana
  - `isKeyPressedEvdev()` — `continue` na `EVIOCGKEY < 0` (nieaktualne fd)
- `src/daemon/actions/action_executor.cpp`:
  - `ActionExecutor::executeTypeAction()` — woła `checkAndWaitForModifiers()` synchronicznie
  - `ActionExecutor::checkAndWaitForModifiers()` — woła `waitForModifierRelease()` (faza 50 ms + faza 15 s)
- Ścieżka reentrancji (kontekst wątku): `src/daemon/dbus/oath_credential_object.cpp` — `executeWithCodeGeneration()` (queued connection na głównym wątku), `TypeCode()`, `CopyToClipboard()`

## Proponowane rozwiązanie

### (a) Reentrancja

1. **Usunąć `processEvents()` z pętli** i polegać wyłącznie na `QThread::msleep(pollIntervalMs)`. Stan klawiatury z `EVIOCGKEY` (kernel) oraz `XQueryKeymap` (X11) jest odczytywany na żądanie i **nie wymaga** przetwarzania zdarzeń Qt do aktualizacji. Jeśli z jakiegoś powodu pompowanie zdarzeń ma pozostać, użyć minimalnie `QEventLoop::ExcludeSocketNotifiers`, aby zamknąć okno dyspozytora D-Bus:

   ```cpp
   while (timer.elapsed() < timeoutMs) {
       QThread::msleep(pollIntervalMs);
       if (!hasModifiersPressed()) {
           return true;
       }
   }
   ```

2. **Strażnik „busy”** na poziomie wykonywania akcji (wyższa wartość niż samo usunięcie `processEvents`). Dodać flagę odrzucającą/kolejkującą nowe akcje type/copy, gdy jedna jest już aktywna — naturalnym miejscem jest `ActionExecutor` lub `OathActionCoordinator` (obejmuje całą operację: generowanie kodu → modifier wait → typowanie). Reentrantne `TypeCode()`/`CopyToClipboard()` powinno zostać zignorowane lub odłożone, zamiast przeplatać się z trwającą operacją.

### (b) Cache evdev

1. **Nie cache'ować pustego wyniku.** Gdy `g_keyboards` jest puste, ponawiać enumerację przy każdym wywołaniu (re-enumeracja `/dev/input` na żądanie jest tania, a wywołania `hasModifiersPressed()` nie są w gorącej pętli). Najprościej: traktować `g_evdev_initialized` jako „mamy działający, niepusty cache”.
2. **Wykrywać nieaktualne fd.** W `isKeyPressedEvdev()` `EVIOCGKEY < 0` na cache'owanym fd traktować jako urządzenie znikłe — odrzucić wpis i wywołać ponowną inicjalizację (zamknięcie fd przez RAII `KeyboardDevice`).
3. **Domknąć fd znikłych urządzeń** podczas re-enumeracji (RAII `KeyboardDevice` już to robi przy `clear()`/zniszczeniu wektora).
4. Rozważyć usunięcie `[[maybe_unused]] cleanupEvdevDevices()` albo faktyczne jej użycie w ścieżce re-inicjalizacji.

## Acceptance Criteria

- [ ] `waitForModifierRelease()` nie wywołuje `QCoreApplication::processEvents(QEventLoop::AllEvents, ...)` (usunięte lub zawężone do `ExcludeSocketNotifiers`)
- [ ] Reentrantne `TypeCode()`/`CopyToClipboard()` w trakcie trwającej akcji type/copy jest odrzucane lub kolejkowane (strażnik „busy”), nie przeplata się z operacją w toku
- [ ] Brak współdzielenia `PortalTextInput`/`ClipboardManager` przez dwie równoległe operacje
- [ ] Pusty wynik enumeracji evdev nie jest cache'owany trwale — kolejne `hasModifiersPressed()` ponawia próbę
- [ ] Klawiatura podłączona po starcie demona jest wykrywana przy następnym sprawdzeniu modyfikatorów
- [ ] `EVIOCGKEY < 0` na cache'owanym fd skutkuje odrzuceniem nieaktualnego wpisu i re-inicjalizacją (brak wycieku fd)
- [ ] Gdy evdev jest niedostępne, fallback X11 (`$DISPLAY`) nadal działa — zachowanie regresyjnie sprawdzone
- [ ] Istniejące testy przechodzą; build clang + clang-tidy bez błędów

## Effort: M (2-8h)

## Powiązane pliki

- `src/daemon/input/modifier_key_checker.h` (dokumentacja „Thread Safety: main/UI thread”, sygnatura `waitForModifierRelease`)
- `src/daemon/actions/action_executor.cpp` / `.h` (konsument: `checkAndWaitForModifiers`, `executeTypeAction`)
- `src/daemon/actions/oath_action_coordinator.cpp` (potencjalne miejsce strażnika „busy”: `executeActionInternal`, `executeTypeOnly`)
- `src/daemon/dbus/oath_credential_object.cpp` (źródło reentrancji: `executeWithCodeGeneration`, NoReply `TypeCode`/`CopyToClipboard`)

`relation_to_existing`: brak — to nowa, samodzielna wada współdzielonego stanu / bezpieczeństwa, niezwiązana z innymi zadaniami backlogu.
