# TASK-035: ID dopasowania poświadczenia bez dyskryminatora urządzenia (duplikaty cross-device gubione w KRunner)

## Priorytet: ŚREDNI

## Status: ✅ UKOŃCZONE (2026-06-23)

> Zaimplementowane: `buildCredentialMatch()` ustawia ID jako
> `"yubikey_" + deviceId() + "_" + fullName()` (dyskryminator urządzenia spójny z
> routingiem `data[5]`/`OathRunner::run()`); decyzja `deviceId()` vs `parentDeviceId()`
> udokumentowana w komentarzu. Build + clang-tidy bez błędów; `test_match_builder`
> 13/13 (brak regresji). Wpływ na history-keying KRunner: jednorazowa zmiana kluczy
> historii (akceptowalna). Test multi-device z jednoimiennym fullName odłożony do TASK-008.

## Problem

`MatchBuilder::buildCredentialMatch()` ustawia ID dopasowania wyłącznie na podstawie `fullName()` poświadczenia, bez żadnego komponentu identyfikującego urządzenie:

```cpp
// match_builder.cpp, buildCredentialMatch()
match.setId(QStringLiteral("yubikey_") + credentialProxy->fullName());
```

Metadane runnera ustawiają `X-Plasma-Runner-Unique-Results: true` (`yubikeyrunner.json`) i **nie** ustawiają `X-Plasma-Runner-Weak-Results`. W KRunner6 (`RunnerContextPrivate::addMatch`) gdy `hasUniqueResults` jest `true`, a przychodzące dopasowanie ma ID już obecne w zbiorze `uniqueIds`, jest ono **po cichu odrzucane** (zastępowane tylko gdy istniejący runner ma `hasWeakResults`). Dokumentacja `QueryMatch` wprost mówi: "The id must be unique to all matches from this runner."

Skutek: gdy dwa urządzenia (multi-device jest jawnie wspieranym scenariuszem) trzymają poświadczenie o tym samym `fullName` (np. `GitHub:alice` na dwóch YubiKey), przetrwa tylko pierwsze dopasowanie. Poświadczenie z drugiego urządzenia jest niewidoczne w KRunner i nie da się go wybrać.

Asymetria, która obnaża ten błąd: dopasowanie błędu hasła **jest** poprawnie unikalne per-urządzenie:

```cpp
// match_builder.cpp, buildPasswordErrorMatch()
match.setId(QStringLiteral("yubikey_password_error_") + device._internalDeviceId);
```

Dodatkowo dane dopasowania niosą `deviceId` w `data[5]` (`data << ... << credentialProxy->deviceId()`), a `OathRunner::run()` rozwiązuje poświadczenie po tej wartości (`c->fullName() == credentialName && c->deviceId() == deviceId`). Skoro routing akcji jest per-urządzenie, ale ID dopasowania już nie — to właśnie deduplikacja po ID powoduje, że zwycięskie dopasowanie kieruje Enter na urządzenie, które "wygrało", a drugie staje się nieosiągalne.

Drugorzędna szkoda ("akcja na złym urządzeniu") materializuje się tylko gdy oba jednoimienne poświadczenia mają różne sekrety. Klasyczny backup-key (ten sam seed na dwóch kluczach) generuje identyczne kody TOTP, więc bez obserwowalnej szkody — stąd priorytet ŚREDNI, nie WYSOKI.

## Lokalizacja

- `src/krunner/matching/match_builder.cpp` — `MatchBuilder::buildCredentialMatch()`: `setId()` (ID bez dyskryminatora), `data << ... << credentialProxy->deviceId()` (deviceId w `data[5]`), `credentialProxy->parentDeviceId()` (lookup nazwy urządzenia)
- `src/krunner/matching/match_builder.cpp` — `MatchBuilder::buildPasswordErrorMatch()`: `setId()` (wzorzec poprawnie unikalny per-urządzenie)
- `src/krunner/oathrunner.cpp` — `OathRunner::run()`: rozwiązywanie poświadczenia po `deviceId` z `data.at(5)` (`c->deviceId() == deviceId`)
- `src/shared/dbus/oath_credential_proxy.{h,cpp}` — `OathCredentialProxy::deviceId()` (zwraca property `DeviceId` = `m_deviceId`) vs `OathCredentialProxy::parentDeviceId()` (segment 6 ścieżki D-Bus)
- `yubikeyrunner.json` — `X-Plasma-Runner-Unique-Results: true`, brak `Weak-Results`

## Proponowane rozwiązanie

Włączyć dyskryminator urządzenia do ID dopasowania, analogicznie do dopasowania błędu hasła. Użyć **`credentialProxy->deviceId()`** — tej samej wartości, która trafia do `data[5]` i po której `OathRunner::run()` routuje akcję. Dzięki temu unikalność ID jest spójna z kluczem routingu i z parą `(fullName, deviceId)` używaną do rozwiązania poświadczenia:

```cpp
// match_builder.cpp, buildCredentialMatch()
match.setId(QStringLiteral("yubikey_")
            + credentialProxy->deviceId()
            + QLatin1Char('_')
            + credentialProxy->fullName());
```

Uwaga o `deviceId()` vs `parentDeviceId()`: `buildCredentialMatch()` używa `parentDeviceId()` tylko do mapowania nazwy urządzenia (`deviceIdToName`), natomiast `data[5]` i rozwiązywanie w `run()` opierają się na `deviceId()` (`m_deviceId`, property `DeviceId`). Dyskryminatorem w ID musi być **stabilny, spójny z routingiem** identyfikator — czyli `deviceId()`. (Jeśli weryfikacja wykaże, że `deviceId()` i `parentDeviceId()` zwracają tę samą wartość dla danego poświadczenia, wynik jest tożsamy; wybór `deviceId()` jest jednak bezpieczniejszy, bo to dosłownie ta sama wartość, którą posługuje się `run()`.)

Zweryfikować, czy zmiana formatu ID nie psuje oczekiwań dot. historii KRunner (history-keying opiera się na ID dopasowania — po zmianie wcześniej zapamiętane wpisy mogą przestać się pokrywać; to akceptowalna, jednorazowa migracja, ale należy ją odnotować).

## Acceptance Criteria

- [ ] ID dopasowania poświadczenia zawiera dyskryminator urządzenia (`deviceId()`), nie tylko `fullName()`.
- [ ] Dwa urządzenia z poświadczeniem o identycznym `fullName` produkują dwa **różne** ID dopasowań i oba są widoczne w wynikach KRunner.
- [ ] Wybranie (Enter) każdego z dwóch jednoimiennych dopasowań kieruje akcję na właściwe urządzenie (zgodnie z `data[5]` / rozwiązaniem w `OathRunner::run()`).
- [ ] Scenariusz single-device i pojedyncze poświadczenie działają bez zmian (brak regresji w wyświetlaniu i wyborze).
- [ ] Decyzja `deviceId()` vs `parentDeviceId()` udokumentowana w komentarzu przy `setId()`, z uzasadnieniem spójności z routingiem.
- [ ] Wpływ na history-keying KRunner zweryfikowany i odnotowany (jednorazowa zmiana kluczy historii jest akceptowalna).
- [ ] (Opcjonalnie) Test E2E / jednostkowy pokrywający multi-device z jednoimiennym `fullName` potwierdza, że oba poświadczenia są osiągalne.

## Effort: S (< 2h)

## Powiązane pliki

- `src/krunner/matching/match_builder.cpp` (główna zmiana)
- `src/krunner/oathrunner.cpp` (rozwiązywanie po `deviceId`)
- `src/shared/dbus/oath_credential_proxy.{h,cpp}` (`deviceId()` / `parentDeviceId()`)
- `yubikeyrunner.json` (`Unique-Results`, brak `Weak-Results`)
- `relation_to_existing`: brak powiązania z istniejącymi zadaniami (nowy, niezależny defekt).
