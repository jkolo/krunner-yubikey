# TASK-036: Naprawa zduplikowanej gałęzi status-word w Nitrokey calculateCode() (wymagane hasło raportowane jako "Touch required")

## Priorytet: ŚREDNI

## Status: ✅ UKOŃCZONE (2026-06-23) — Opcja A

> Zaimplementowane (Opcja A): w `calculateCode()` usunięto martwą zduplikowaną gałąź
> `SW_SECURITY_STATUS_NOT_SATISFIED` i redundantne `Q_EMIT touchRequired()`; 0x6982
> zwraca teraz `OathErrorCodes::PASSWORD_REQUIRED` (locale-independent, spójnie z
> `YkOathSession`). W `calculateAll()` `tr("Password required")` → `PASSWORD_REQUIRED`.
> Dodano `#include "oath_error_codes.h"`. Build + clang-tidy bez błędów; `test_e2e_device_lifecycle`
> 100% passed (brak regresji). Dedykowany unit-test sesji (harness wirtualnego PC/SC dla
> `NitrokeyOathSession`) odłożony do TASK-008 — brak istniejącej infrastruktury testu sesji.

## Problem

W `NitrokeyOathSession::calculateCode()` (`src/daemon/oath/nitrokey_oath_session.cpp`) istnieją DWIE gałęzie sprawdzające **dokładnie ten sam** status word `OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED` (0x6982):

```cpp
// Nitrokey-specific: Check for touch required ...
if (sw == OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED) {
    qCDebug(...) << "Touch required (SW=6982, Nitrokey-specific)";
    Q_EMIT touchRequired();
    return Result<QString>::error(tr("Touch required"));
}

// Check for authentication required (also 0x6982, but happens when not authenticated)
// ... komentarz: "We handle touch first (more specific), then auth (general case)"
if (sw == OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED) {     // <-- ten sam warunek
    qCDebug(...) << "Password or touch required for CALCULATE (SW=6982)";
    return Result<QString>::error(tr("Password or touch required"));
}
```

Druga gałąź jest **martwym kodem** — pierwsza zawsze przejmuje sterowanie dla 0x6982.

### Dlaczego to jest problem

Na Nitrokey 3, w odróżnieniu od YubiKey, brak dotyku (touch) ORAZ brak uwierzytelnienia (password/PIN) zwracają **ten sam** status word 0x6982. Dla porównania, baza YubiKey (`YkOathSession::calculateCode()`) ma to czyste, bo używa dwóch różnych SW: touch = 0x6985 (`SW_CONDITIONS_NOT_SATISFIED`), password = 0x6982 (`SW_SECURITY_STATUS_NOT_SATISFIED`) i poprawnie zwraca `OathErrorCodes::PASSWORD_REQUIRED` dla tego drugiego.

Konsekwencje na Nitrokey:

1. **Mylący błąd:** gdy urządzenie z hasłem nie jest jeszcze uwierzytelnione, pojedynczy `generateCode` zwraca przetłumaczony string `tr("Touch required")` zamiast sygnalizować "wymagane hasło".
2. **Złamanie porównań niezależnych od locale:** obie gałęzie zwracają przetłumaczone stringi (`tr(...)`), a nie stałe `OathErrorCodes`. Warstwa wyżej nie jest w stanie rozpoznać tego błędu jako "password required" (porównanie ze stałą zawiedzie w nieanglojęzycznych locale). To samo dotyczy `calculateAll()`, gdzie gałąź 0x6982 zwraca `tr("Password required")` zamiast `OathErrorCodes::PASSWORD_REQUIRED`.

### Zasięg (mitygacja w głównej ścieżce)

W typowym przepływie problem jest zamaskowany: `OathDevice::generateCode()` najpierw uwierzytelnia się, jeśli hasło jest znane (`m_password` niepuste → `m_session->authenticate(...)` w obrębie transakcji), więc CALCULATE nie trafia w 0x6982 z powodu braku auth. Defekt ujawnia się w przypadku brzegowym: urządzenie wymaga hasła, ale hasło nie jest jeszcze zapisane/wprowadzone (niezautentykowane).

Dodatkowo `OathDevice::generateCode()` emituje `touchRequired()` **preemptywnie** (na podstawie znanej z LIST v1 flagi `cred.requiresTouch`) JESZCZE PRZED wywołaniem `m_session->calculateCode(...)`. Oznacza to, że notyfikacja dotyku i tak pojawia się poprawnie niezależnie od tego, co zwróci sesja — sesja nie musi (i nie powinna) ponownie zgadywać "touch vs password" z samego 0x6982.

## Lokalizacja

- `src/daemon/oath/nitrokey_oath_session.cpp` — `NitrokeyOathSession::calculateCode()` (dwie identyczne gałęzie `sw == SW_SECURITY_STATUS_NOT_SATISFIED`; druga jest dead code)
- `src/daemon/oath/nitrokey_oath_session.cpp` — `NitrokeyOathSession::calculateAll()` (gałąź `listSw == SW_SECURITY_STATUS_NOT_SATISFIED` zwracająca `tr("Password required")`)
- Kontekst (do zrozumienia, bez zmian): `src/daemon/oath/oath_device.cpp` — `OathDevice::generateCode()` (preemptywna emisja `touchRequired()`, wcześniejsze `authenticate()`)
- Wzorzec referencyjny: `src/daemon/oath/yk_oath_session.cpp` — `YkOathSession::calculateCode()` (poprawne użycie `OathErrorCodes::PASSWORD_REQUIRED`)

## Proponowane rozwiązanie

### Opcja A (rekomendowana, minimalna, spójna z bazą YubiKey)

Zlikwidować zduplikowaną/martwą gałąź. Ponieważ sygnatura `calculateCode(const QString &name, int period)` NIE otrzymuje flagi `requiresTouch`, sesja nie ma jak rozróżnić touch od password z samego 0x6982 — a notyfikacja dotyku jest już emitowana preemptywnie przez `OathDevice::generateCode()`. Najbezpieczniej zatem potraktować 0x6982 w sesji jednoznacznie jako "wymagane hasło" i zwrócić stałą niezależną od locale:

```cpp
// Nitrokey: 0x6982 = brak uwierzytelnienia (touch jest sygnalizowany
// preemptywnie przez OathDevice::generateCode() na podstawie LIST v1).
if (sw == OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED) {
    qCDebug(YubiKeyOathDeviceLog) << "Password required for CALCULATE (SW=6982, Nitrokey)";
    return Result<QString>::error(OathErrorCodes::PASSWORD_REQUIRED);
}
```

Usunąć drugą (martwą) gałąź `tr("Password or touch required")` oraz emisję `touchRequired()` z tej ścieżki (jest redundantna względem preemptywnej emisji w `OathDevice`). W `calculateAll()` zamienić `tr("Password required")` na `OathErrorCodes::PASSWORD_REQUIRED`.

Wymaga to dołączenia nagłówka `#include "oath_error_codes.h"` (jeśli nie jest jeszcze widoczny w tej jednostce kompilacji).

### Opcja B (zgodna dosłownie z proposal: rozróżnienie po `requiresTouch`)

Jeśli ma być zachowane rozróżnienie touch/password NA POZIOMIE SESJI, trzeba przekazać flagę `requiresTouch` do `calculateCode()` (zmiana sygnatury w `yk_oath_session.h`, `nitrokey_oath_session.h` i wywołania w `oath_device.cpp`). Wtedy:

```cpp
if (sw == OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED) {
    if (requiresTouch) {
        Q_EMIT touchRequired();
        return Result<QString>::error(OathErrorCodes::TOUCH_REQUIRED);
    }
    return Result<QString>::error(OathErrorCodes::PASSWORD_REQUIRED);
}
```

Minus: szersza zmiana API i ryzyko, że na Nitrokey LIST v1 nie zawsze poprawnie ustawia `requiresTouch` (standardowy LIST w fallbacku ustawia `requiresTouch = false` na sztywno). Opcja A jest prostsza i nie pogarsza istniejącego UX, bo notyfikacja dotyku i tak jest preemptywna.

W obu opcjach: NIE zwracać przetłumaczonych `tr(...)` jako identyfikatorów błędu — używać stałych `OathErrorCodes`, by porównania działały niezależnie od locale (zgodnie z dokumentacją `oath_error_codes.h`).

## Acceptance Criteria

- [ ] W `NitrokeyOathSession::calculateCode()` istnieje tylko JEDNA gałąź dla `SW_SECURITY_STATUS_NOT_SATISFIED` (brak martwego kodu / duplikatu warunku)
- [ ] Dla 0x6982 `calculateCode()` zwraca stałą `OathErrorCodes::PASSWORD_REQUIRED` (lub `TOUCH_REQUIRED` przy wybranej Opcji B), a NIE przetłumaczony `tr(...)`
- [ ] `NitrokeyOathSession::calculateAll()` zwraca `OathErrorCodes::PASSWORD_REQUIRED` zamiast `tr("Password required")` dla 0x6982
- [ ] Niezautentykowane urządzenie Nitrokey z hasłem nie raportuje już "Touch required" przy `generateCode`, lecz sygnalizuje wymagane hasło
- [ ] Notyfikacja dotyku dla credentiali touch-enabled nadal działa (preemptywna emisja w `OathDevice::generateCode()` zachowana)
- [ ] `clang-tidy` przechodzi bez błędów (m.in. `bugprone-branch-clone` dla identycznych gałęzi)
- [ ] Istniejące testy (w tym emulator `VirtualNitrokey`) przechodzą

## Effort: S (< 2h)

## Powiązane pliki

- `src/daemon/oath/nitrokey_oath_session.cpp`, `src/daemon/oath/nitrokey_oath_session.h`
- `src/daemon/oath/oath_error_codes.h` (stałe `PASSWORD_REQUIRED`, `TOUCH_REQUIRED`)
- `src/daemon/oath/yk_oath_session.cpp` (wzorzec referencyjny — poprawne `OathErrorCodes::PASSWORD_REQUIRED`)
- `src/daemon/oath/oath_device.cpp` (`OathDevice::generateCode()` — preemptywna emisja `touchRequired()`)
- `tests/mocks/` — `VirtualNitrokey` (touch 0x6982, scenariusze SET_CODE/VALIDATE)
- Relacja do istniejących zadań: brak (`relation_to_existing: none`) — defekt niezależny.
