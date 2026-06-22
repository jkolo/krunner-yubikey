# TASK-037: Zamiana Qt tr() na KDE i18n() w komunikatach reconnect/auth w OathService

## Priorytet: ŚREDNI

## Status: ✅ UKOŃCZONE (2026-06-23)

> Zaimplementowane: 6 wywołań `tr()` → `i18n()` w `oath_service.cpp` (interpolacja
> `i18n("...%1...", deviceName)` zamiast `.arg()`). W `pl.po` reaktywowano 2 osierocone
> wpisy i dodano 4 nowe tłumaczenia (Reconnecting to YubiKey, Reconnect Failed, Wrong
> password, Password required but not available); `msgfmt -c` OK, katalog 150/150 (100%).
> Build + clang-tidy bez błędów. (Brak targetu ekstrakcji w repo — `pl.po` zaktualizowane
> ręcznie; `.pot` regeneruje maintainer xgettextem.)

## Problem

Sześć ciągów widocznych dla użytkownika w `OathService` używa `tr()` (Qt) zamiast `i18n()` (KDE). `tr()` zapisuje teksty do mechanizmu tłumaczeń Qt (`.ts`/`.qm`), który w tym projekcie **nie jest podpięty** — katalogi tłumaczeń żyją w `src/shared/po/` i są zasilane wyłącznie przez `i18n()`. W efekcie te komunikaty nie trafiają do ekstrakcji i pozostają nieprzetłumaczone, mimo że katalog polski jest raportowany jako kompletny (144/144).

Fragmenty z `src/daemon/services/oath_service.cpp`:

```cpp
// OathService::onReconnectStarted()
const QString title = tr("Reconnecting to YubiKey");
const QString message = tr("Restoring connection to %1...").arg(deviceName);

// OathService::onReconnectCompleted() (gałąź !success)
const QString title = tr("Reconnect Failed");
const QString message = tr("Could not restore connection to %1. Please remove and reinsert the YubiKey.").arg(deviceName);

// OathService::checkAuthenticationState()
authError = tr("Wrong password");
authError = tr("Password required but not available");
```

To nie jest teoretyczna luka, lecz aktywna regresja tłumaczeń. W `src/shared/po/pl.po` istnieją osierocone wpisy `#~` z gotowymi polskimi tłumaczeniami:

```
#~ msgid "Restoring connection to %1..."
#~ msgstr "Przywracanie połączenia z %1..."

#~ msgid ""
#~ "Could not restore connection to %1. Please remove and reinsert the "
#~ "YubiKey."
#~ msgstr ""
#~ "Nie udało się przywrócić połączenia z %1. Proszę wyjąć i włożyć ponownie "
#~ "YubiKey."
```

Wpisy `#~` oznaczają komunikaty, których `xgettext` nie znajduje już w kodzie — dowód, że ciągi te były kiedyś `i18n()`, a tłumaczenie zostało osierocone, gdy kod przeszedł na `tr()`. Dodatkowo `authError` ("Wrong password" / "Password required but not available") jest przekazywane przez referencję i wraca aż do `deviceConnectedAuthenticationFailed`, więc dociera do użytkownika jako komunikat błędu — to poszerza zakres ekspozycji poza same powiadomienia.

Reszta kodu i `CLAUDE.md` nakazują KDE `i18n()` (np. `credential_service.cpp` używa go konsekwentnie). `#include <KLocalizedString>` jest już obecny w tym pliku (linia 29), więc zamiana nie wymaga nowego include.

## Lokalizacja

- `src/daemon/services/oath_service.cpp` — `OathService::onReconnectStarted()`: `tr("Reconnecting to YubiKey")`, `tr("Restoring connection to %1...")`
- `src/daemon/services/oath_service.cpp` — `OathService::onReconnectCompleted()`: `tr("Reconnect Failed")`, `tr("Could not restore connection to %1. Please remove and reinsert the YubiKey.")`
- `src/daemon/services/oath_service.cpp` — `OathService::checkAuthenticationState()`: `tr("Wrong password")`, `tr("Password required but not available")`
- `src/shared/po/pl.po` — osierocone wpisy `#~` "Restoring connection to %1..." oraz "Could not restore connection to %1..."

## Proponowane rozwiązanie

1. Zamienić wszystkie sześć wywołań `tr(...)` na `i18n(...)`. Dla ciągów z parametrem użyć wbudowanej interpolacji KDE zamiast `.arg()`:

   ```cpp
   // onReconnectStarted()
   const QString title = i18n("Reconnecting to YubiKey");
   const QString message = i18n("Restoring connection to %1...", deviceName);

   // onReconnectCompleted()
   const QString title = i18n("Reconnect Failed");
   const QString message = i18n("Could not restore connection to %1. Please remove and reinsert the YubiKey.", deviceName);

   // checkAuthenticationState()
   authError = i18n("Wrong password");
   authError = i18n("Password required but not available");
   ```

   `#include <KLocalizedString>` jest już obecny — bez zmian w include'ach.

2. Re-ekstrakcja komunikatów do katalogu, aby ciągi ponownie weszły do `.pot`/`pl.po` i reaktywowały osierocone wpisy `#~` (po `msgmerge` znikną z sekcji obsolete i wrócą do aktywnych z istniejącym tłumaczeniem). Brakujące dotąd ciągi ("Reconnecting to YubiKey", "Reconnect Failed", "Wrong password", "Password required but not available") wymagają dodania polskich tłumaczeń.

3. Rozważenie (opcjonalnie, poza minimalnym zakresem): w ścieżkach `authError` lepszą praktyką jest zwracanie stałych z `OathErrorCodes` (porównania niezależne od lokalizacji) i tłumaczenie dopiero na granicy wyświetlania. Jeśli `authError` służy gdziekolwiek do porównań logicznych, należy to rozdzielić; jeśli wyłącznie do wyświetlenia — sama zamiana na `i18n()` wystarcza.

## Acceptance Criteria

- [ ] Wszystkie sześć wywołań `tr(...)` w `oath_service.cpp` zamienione na `i18n(...)`.
- [ ] Ciągi z parametrem używają `i18n("...%1...", deviceName)` zamiast `tr(...).arg(deviceName)`.
- [ ] Brak pozostałych wywołań `tr(` w `src/daemon/services/oath_service.cpp` (weryfikacja: `grep -n 'tr(' src/daemon/services/oath_service.cpp`).
- [ ] Po re-ekstrakcji komunikatów osierocone wpisy `#~` dla "Restoring connection to %1..." i "Could not restore connection to %1..." są reaktywowane (nie są już w sekcji obsolete) z zachowanym polskim tłumaczeniem.
- [ ] Cztery dotąd nieprzetłumaczone ciągi mają dodane polskie tłumaczenia w `pl.po`; katalog pozostaje 100% przetłumaczony.
- [ ] Projekt kompiluje się bez ostrzeżeń (`QT_NO_CAST_FROM_ASCII` aktywny — `i18n()` przyjmuje literał ASCII, więc kompilacja przechodzi).
- [ ] Komunikaty reconnect i błędy auth wyświetlają się po polsku w środowisku z `LANG=pl_PL`.

## Effort: S (< 2h)

## Powiązane pliki

- `src/daemon/services/oath_service.cpp` — plik do edycji
- `src/shared/po/pl.po` — katalog tłumaczeń (reaktywacja `#~`, nowe tłumaczenia)
- `src/daemon/oath/oath_error_codes.h` — `OathErrorCodes` (rozważane przy refaktorze ścieżek auth)
- `src/daemon/services/credential_service.cpp` — wzorzec konsekwentnego użycia `i18n()`
- `relation_to_existing`: brak powiązanego istniejącego zadania.
