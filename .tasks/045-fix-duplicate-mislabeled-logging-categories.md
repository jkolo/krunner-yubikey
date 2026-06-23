# TASK-045: Usunięcie zduplikowanych i błędnie oznaczonych kategorii logowania (daemon vs runner)

## Priorytet: NISKI

## Status: ✅ UKOŃCZONE (2026-06-23)

> Zaimplementowane: z `src/krunner/logging_categories.{h,cpp}` usunięto 4 martwe duplikaty
> (NotificationOrchestrator, TouchWorkflowCoordinator, TextInput, DBusNotification — 0 użyć
> w krunner, potwierdzone grepem). Pozostałe realnie używane kategorie krunner przeniesione na
> prefiks `pl.jkolo.yubikey.oath.runner.*`: OathRunnerLog→`runner.main`, MatchBuilderLog→`runner.match`,
> ActionExecutorLog→`runner.action` (koniec kolizji stringów z daemonem). Weryfikacja: `grep ... | uniq -d`
> pusty; build krunner + clang-tidy bez błędów; `test_action_manager` 13/13. **CLAUDE.md** (sekcje
> „i18n & Logging" i „Debug") zaktualizowane w working tree, ale POZOSTAWIONE niezacommitowane —
> CLAUDE.md ma pre-istniejący, niezwiązany trim usera (~518 linii) sprzed tej sesji; do rozstrzygnięcia
> przez usera, by nie przypisać jego trimu do commitu tasku.

## Problem

Kategorie logowania Qt są zdefiniowane w dwóch translation unitach — `src/daemon/logging_categories.cpp` (namespace `YubiKeyOath::Daemon`) oraz `src/krunner/logging_categories.cpp` (namespace `YubiKeyOath::Runner`). Pięć kategorii rejestruje ten **sam string** `Q_LOGGING_CATEGORY` w obu plikach:

`src/krunner/logging_categories.cpp`:
```cpp
Q_LOGGING_CATEGORY(NotificationOrchestratorLog, "pl.jkolo.yubikey.oath.daemon.notification", QtWarningMsg)
Q_LOGGING_CATEGORY(TouchWorkflowCoordinatorLog, "pl.jkolo.yubikey.oath.daemon.touch", QtWarningMsg)
Q_LOGGING_CATEGORY(ActionExecutorLog,           "pl.jkolo.yubikey.oath.daemon.action", QtWarningMsg)
Q_LOGGING_CATEGORY(TextInputLog,                "pl.jkolo.yubikey.oath.daemon.input", QtWarningMsg)
Q_LOGGING_CATEGORY(DBusNotificationLog,         "pl.jkolo.yubikey.oath.daemon.dbus", QtWarningMsg)
```

`src/daemon/logging_categories.cpp` rejestruje dokładnie te same stringi (linie 28-32). Symbole C++ nie kolidują przy linkowaniu, bo są w osobnych namespace'ach, ale **string** kategorii jest identyczny — co czyni filtrowanie `QT_LOGGING_RULES` niejednoznacznym (ta sama reguła steruje dwiema niezależnymi kategoriami w dwóch procesach).

Dwa odrębne defekty zidentyfikowane podczas weryfikacji kodu:

1. **Martwe duplikaty.** Cztery z pięciu zduplikowanych kategorii — `NotificationOrchestratorLog`, `TouchWorkflowCoordinatorLog`, `TextInputLog`, `DBusNotificationLog` — mają **zero** rzeczywistych użyć po stronie krunner (zweryfikowane: `grep` po `src/krunner/`, pomijając `logging_categories.*`, daje 0 wystąpień). To pozostałość po przeniesieniu kodu action/workflow do daemona (komentarz „moved from krunner" w `src/daemon/logging_categories.cpp`). Deklaracje w `src/krunner/logging_categories.{h,cpp}` są martwym kodem. Wyjątkiem jest `ActionExecutorLog`, który po stronie krunner jest realnie używany (15 wystąpień w `ActionManager::determineAction()` w `src/krunner/actions/action_manager.cpp`) — jego string koliduje z daemonowym `ActionExecutorLog`.

2. **Błędny infix `.daemon.` w kategoriach runnera.** Wszystkie kategorie po stronie KRunner używają infiksu `.daemon.` mimo że żyją w procesie KRunner, nie w daemonie:
```cpp
Q_LOGGING_CATEGORY(OathRunnerLog,  "pl.jkolo.yubikey.oath.daemon.runner", QtWarningMsg)
Q_LOGGING_CATEGORY(MatchBuilderLog, "pl.jkolo.yubikey.oath.daemon.match", QtWarningMsg)
```
Logi z procesu runnera (`OathRunnerLog` — 59 użyć, `MatchBuilderLog` — 15 użyć) trafiają do przestrzeni nazw `pl.jkolo.yubikey.oath.daemon.*`, co zlewa je z logami daemona i utrudnia debugowanie (nie da się odfiltrować logów runnera od daemona po prefiksie).

## Lokalizacja

- `src/krunner/logging_categories.cpp` — `Q_LOGGING_CATEGORY` dla: `OathRunnerLog`, `MatchBuilderLog` (używane, zły infix `.daemon.`); `NotificationOrchestratorLog`, `TouchWorkflowCoordinatorLog`, `TextInputLog`, `DBusNotificationLog` (martwe duplikaty, 0 użyć); `ActionExecutorLog` (używany, kolizja stringu z daemonem).
- `src/krunner/logging_categories.h` — odpowiadające `Q_DECLARE_LOGGING_CATEGORY` w namespace `YubiKeyOath::Runner`.
- `src/daemon/logging_categories.cpp` / `.h` — daemonowe definicje (namespace `YubiKeyOath::Daemon`), w tym kategorie skopiowane z komentarzem „moved from krunner".
- `CLAUDE.md` — sekcja „i18n & Logging" (opis prefiksu `pl.jkolo.yubikey.oath.daemon.*`).
- Powiązane (audyt): `.tasks/019-fix-logging-category-comments.md` (ZAMKNIĘTE).

## Proponowane rozwiązanie

1. **Usunąć martwe duplikaty po stronie runnera.** Z `src/krunner/logging_categories.{h,cpp}` usunąć `NotificationOrchestratorLog`, `TouchWorkflowCoordinatorLog`, `TextInputLog`, `DBusNotificationLog` — nie są używane w `src/krunner/`, a ich kanonicznym miejscem jest daemon. Przed usunięciem potwierdzić `grep`-em zerowe użycie (włącznie z testami).

2. **Nadać kategoriom runnera własny prefiks.** Dla pozostających, realnie używanych kategorii runnera zmienić infix `.daemon.` na `.runner.` (osobna przestrzeń nazw procesu):
```cpp
// src/krunner/logging_categories.cpp
Q_LOGGING_CATEGORY(OathRunnerLog,    "pl.jkolo.yubikey.oath.runner.runner", QtWarningMsg)
Q_LOGGING_CATEGORY(MatchBuilderLog,  "pl.jkolo.yubikey.oath.runner.match",  QtWarningMsg)
Q_LOGGING_CATEGORY(ActionExecutorLog,"pl.jkolo.yubikey.oath.runner.action", QtWarningMsg)
```
Dzięki temu `ActionExecutorLog` runnera przestaje kolidować stringiem z daemonowym `ActionExecutorLog`, a logi runnera dają się odfiltrować przez `QT_LOGGING_RULES="pl.jkolo.yubikey.oath.runner.*=true"`. (Dokładny dobór ostatniego segmentu — np. `runner.runner` vs `runner.main` — do ustalenia przy implementacji; istotne jest, by każdy string był unikalny i miał prefiks `runner`.)

3. **Zapewnić jednokrotną rejestrację każdego stringu.** Po krokach 1-2 żaden string `Q_LOGGING_CATEGORY` nie powinien występować w więcej niż jednym translation unicie. Weryfikacja: `grep -rho 'pl\.jkolo\.yubikey\.oath\.[a-z.]*' src/*/logging_categories.cpp | sort | uniq -d` powinno zwrócić pusty wynik.

4. **Zaktualizować `CLAUDE.md`.** W sekcji „i18n & Logging" doprecyzować, że kategorie daemona mają prefiks `pl.jkolo.yubikey.oath.daemon.*`, a kategorie runnera `pl.jkolo.yubikey.oath.runner.*`. Zaktualizować przykład `QT_LOGGING_RULES` w sekcji „Debug" / „Build & Install" tak, by pokrywał oba procesy (np. `pl.jkolo.yubikey.oath.*=true`).

## Acceptance Criteria

- [ ] W `src/krunner/logging_categories.{h,cpp}` nie ma już deklaracji/definicji `NotificationOrchestratorLog`, `TouchWorkflowCoordinatorLog`, `TextInputLog`, `DBusNotificationLog` (pozostają wyłącznie po stronie daemona).
- [ ] Kategorie runnera (`OathRunnerLog`, `MatchBuilderLog`, `ActionExecutorLog`) używają prefiksu `pl.jkolo.yubikey.oath.runner.*` zamiast infiksu `.daemon.`.
- [ ] Żaden string `Q_LOGGING_CATEGORY` nie jest zarejestrowany w więcej niż jednym translation unicie (`grep ... | sort | uniq -d` pusty).
- [ ] `QT_LOGGING_RULES="pl.jkolo.yubikey.oath.runner.*=true"` włącza wyłącznie logi procesu KRunner; `...daemon.*=true` wyłącznie logi daemona (weryfikacja manualna na żywym `krunner --replace`).
- [ ] Projekt kompiluje się bez ostrzeżeń o nieużywanych symbolach; clang-tidy przechodzi z zerem błędów.
- [ ] Sekcja „i18n & Logging" w `CLAUDE.md` opisuje oba prefiksy (`daemon.*` i `runner.*`); przykłady `QT_LOGGING_RULES` zaktualizowane.

## Effort: S (< 2h)

## Powiązane pliki

- `src/krunner/logging_categories.{h,cpp}`, `src/daemon/logging_categories.{h,cpp}`
- `src/krunner/oathrunner.cpp`, `src/krunner/matching/match_builder.cpp`, `src/krunner/actions/action_manager.cpp` (konsumenci kategorii runnera — bez zmian w kodzie wywołań, zmienia się tylko string kategorii)
- `CLAUDE.md` (sekcja „i18n & Logging", „Debug", „Build & Install")
- `.tasks/019-fix-logging-category-comments.md` — TASK-019 jest **ZAMKNIĘTE** (poprawiał wyłącznie komentarze przy kategoriach). Niniejsze TASK-045 to **odrębny defekt** wykryty podczas audytu weryfikującego 019 (duplikaty stringów + zły prefiks), poza zakresem 019 — nie jest to regresja 019.
