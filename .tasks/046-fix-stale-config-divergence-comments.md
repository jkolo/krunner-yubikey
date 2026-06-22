# TASK-046: Nieaktualne komentarze o rozbieżności defaultów w KRunnerConfiguration

## Priorytet: NISKI

## Status: ✅ UKOŃCZONE (2026-06-23) — wariant minimalny

> Zaimplementowane (wariant minimalny): usunięto 4 fałszywe komentarze o rozbieżności
> (`showCode`, `showDeviceName`, `touchTimeout`, `notificationExtraTime` — wszystkie defaulty
> faktycznie zgodne z daemonem: false/false/10/15, zweryfikowane); zastąpiono notami „matches
> DaemonConfiguration". `enableCredentialsCache()` udokumentowany jako JEDYNA prawdziwa
> rozbieżność (krunner true / daemon false). Build krunner + clang-tidy bez błędów.
> CLAUDE.md: wiersz `TouchTimeout` już dokładny (10 + nota „kcfg UI default is 15"), sekcja nie
> twierdzi „all defaults agree" — bez zmian w CLAUDE.md.
>
> **Uwaga (osobny, latentny defekt — poza zakresem 046):** `.kcfg` ma `<default>15</default>`
> dla TouchTimeout, a providery C++ defaultują do 10 — KCM pokazuje 15, runtime używa 10 gdy
> nieustawione. Do ewentualnego osobnego taska.

## Problem

W `src/krunner/config/krunner_configuration.cpp` cztery gettery zawierają komentarze
twierdzące, że default w KRunner celowo różni się od `DaemonConfiguration`. W każdym
z tych czterech przypadków `daemon_configuration.cpp` zwraca **identyczny** default —
komentarze są więc faktograficznie błędne.

`KRunnerConfiguration::showCode()`:
```cpp
bool KRunnerConfiguration::showCode() const
{
    // NOTE: Default is 'false' in krunner (different from DaemonConfiguration which defaults to 'true')
    // This is intentional - krunner shows code in match list, not in notification
    return readConfigEntry(ConfigKeys::SHOW_CODE, false);
}
```
ale `DaemonConfiguration::showCode()` zwraca `false`:
```cpp
bool DaemonConfiguration::showCode() const
{
    return readConfigEntry(ConfigKeys::SHOW_CODE, false);
}
```

Pełna lista niezgodności (komentarz w krunner vs faktyczny default w daemon):

| Getter | Komentarz w KRunner mówi, że daemon = | Faktyczny default w daemon |
|--------|----------------------------------------|----------------------------|
| `showCode()` | `true` | `false` (`DaemonConfiguration::showCode`) |
| `showDeviceName()` | `true` | `false` (`DaemonConfiguration::showDeviceName`) |
| `touchTimeout()` | `15` | `10` (`DaemonConfiguration::touchTimeout`) |
| `notificationExtraTime()` | `0` | `15` (`DaemonConfiguration::notificationExtraTime`) |

### Dlaczego to problem:

Nie ma wpływu na runtime, ale jest aktywnie mylące. Programista czytający te komentarze
uwierzy, że daemon i KRunner celowo rozjeżdżają się na czterech defaultach widocznych dla
użytkownika i może:
- „zachować" nieistniejącą rozbieżność przy refaktorze,
- zmienić default w jednym providerze sądząc, że drugi i tak jest inny — i rozsynchronizować
  obie ścieżki.

**Uwaga — istnieje JEDNA prawdziwa rozbieżność, której nie wolno usunąć ani zlać:**
`enableCredentialsCache()` faktycznie się różni — KRunner zwraca `true`
(`KRunnerConfiguration::enableCredentialsCache`), daemon zwraca `false`
(`DaemonConfiguration::enableCredentialsCache`). Nie wolno zatem zastosować zbiorczego
założenia „wszystkie defaulty się zgadzają".

CLAUDE.md propaguje resztki tych fałszywych rozbieżności — wpis w tabeli Configuration:
`| TouchTimeout | int | 10 | Seconds to wait for touch (kcfg UI default is 15) |` sugeruje
dodatkowy default 15, co miesza się z błędnym komentarzem o daemon=15.

## Lokalizacja

- `src/krunner/config/krunner_configuration.cpp` — `KRunnerConfiguration::showCode()`,
  `::showDeviceName()`, `::touchTimeout()`, `::notificationExtraTime()` (błędne komentarze)
- `src/daemon/config/daemon_configuration.cpp` — `DaemonConfiguration::showCode()`,
  `::showDeviceName()`, `::touchTimeout()`, `::notificationExtraTime()` (faktyczne defaulty)
- `src/shared/config/configuration_keys.h` — `ConfigKeys` (miejsce na wspólne stałe defaultów)
- `CLAUDE.md` — sekcja Configuration, wiersz `TouchTimeout`

## Proponowane rozwiązanie

Preferowane (eliminuje drift na przyszłość): wynieść wspólne defaulty do
`configuration_keys.h` jako stałe `constexpr` i użyć ich w obu providerach. Wtedy komentarze
o rozbieżności znikają, bo źródło prawdy jest jedno:

```cpp
// configuration_keys.h, namespace ConfigKeys
namespace Defaults {
constexpr bool SHOW_CODE = false;
constexpr bool SHOW_DEVICE_NAME = false;
constexpr int  TOUCH_TIMEOUT = 10;
constexpr int  NOTIFICATION_EXTRA_TIME = 15;
}
```
```cpp
// krunner_configuration.cpp i daemon_configuration.cpp
return readConfigEntry(ConfigKeys::SHOW_CODE, ConfigKeys::Defaults::SHOW_CODE);
```

Minimalny wariant (jeśli ekstrakcja stałych jest poza zakresem): usunąć cztery błędne
komentarze `// NOTE: ... different from DaemonConfiguration ...` w
`KRunnerConfiguration`. Defaulty się zgadzają, więc komentarz o rozbieżności jest zbędny.

W obu wariantach: **nie ruszać** `enableCredentialsCache()` jako wspólnego defaultu —
to jest prawdziwa rozbieżność i powinna pozostać udokumentowana (osobna stała per provider
albo wyraźny komentarz przy obu getterach).

Zaktualizować CLAUDE.md: doprecyzować wiersz `TouchTimeout`, by nie sugerował defaultu
15 po stronie daemon/config.

## Acceptance Criteria

- [ ] Cztery błędne komentarze o rozbieżności (`showCode`, `showDeviceName`, `touchTimeout`,
      `notificationExtraTime`) w `KRunnerConfiguration` usunięte lub poprawione do faktycznego
      stanu (defaulty zgodne z daemon)
- [ ] (jeśli wybrano ekstrakcję) wspólne defaulty dla tych czterech kluczy zdefiniowane raz
      w `configuration_keys.h` i użyte w obu providerach
- [ ] `enableCredentialsCache()` nadal zwraca `true` w KRunner i `false` w daemon — prawdziwa
      rozbieżność zachowana i udokumentowana komentarzem
- [ ] CLAUDE.md: wiersz `TouchTimeout` nie sugeruje już fałszywego defaultu 15 po stronie config
- [ ] Brak twierdzeń typu „all defaults agree" — dokumentacja odzwierciedla, że zgadzają się
      wszystkie poza `EnableCredentialsCache`
- [ ] Build przechodzi, testy zielone

## Effort: S (< 2h)

## Powiązane pliki

- `src/krunner/config/krunner_configuration.cpp`
- `src/daemon/config/daemon_configuration.cpp`
- `src/shared/config/configuration_keys.h`
- `CLAUDE.md`
- TASK-019 (ZAMKNIĘTE) — to zadanie zostało z niego wydzielone jako odrębny defekt
  komentarzy; nie jest regresją 019 (które dotyczyło komentarzy przy `Q_LOGGING_CATEGORY`).
