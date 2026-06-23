# TASK-019: Copy-paste errors w komentarzach logging categories

## Priorytet: NISKI

## Status: ZAMKNIĘTE (RESOLVED — zweryfikowane w audycie 2026-06-22)

> **Brak defektu w zakresie tego zadania.** Audyt przejrzał wszystkie `Q_LOGGING_CATEGORY`
> (`src/{daemon,krunner,config}/logging_categories.cpp`, `src/shared/ui/logging_categories.cpp`,
> `src/shared/dbus/*_proxy.cpp`) i `Q_DECLARE_LOGGING_CATEGORY` w nagłówkach wraz z komentarzami.
> Każdy komentarz to etykieta sekcji (np. `// PC/SC components`, `// Storage components`) i trafnie
> opisuje kategorie poniżej — żaden nie nazywa innej kategorii niż symbol/string. Zadanie zamknięte.
>
> **Dwa odrębne defekty (poza zakresem 019) wykryte przy okazji — wydzielone jako nowe zadania:**
> - duplikaty/mylące **stringi** kategorii: `NotificationOrchestratorLog`/`ActionExecutorLog`/
>   `TouchWorkflowCoordinatorLog`/`TextInputLog`/`DBusNotificationLog` zarejestrowane identycznie w
>   `src/daemon/logging_categories.cpp` **i** `src/krunner/logging_categories.cpp`; kategorie po
>   stronie runnera używają infiksu `.daemon.` mimo że są runner-side → **TASK-045**.
> - nieaktualne komentarze o rozbieżności defaultów w `krunner_configuration.cpp` → **TASK-046**.

## Problem

Plik `src/daemon/logging_categories.h` (lub `.cpp`) zawiera definicje kategorii logowania. Część komentarzy pochodzi z copy-paste i nie odpowiada rzeczywistej kategorii.

Przykłady (do weryfikacji):
```cpp
Q_LOGGING_CATEGORY(OathDaemonLog, "pl.jkolo.yubikey.oath.daemon")            // OK
Q_LOGGING_CATEGORY(OathActionCoordinatorLog, "pl.jkolo.yubikey.oath.daemon.action")  // Komentarz mówi "daemon" zamiast "action coordinator"?
```

### Wpływ:

Minimalny - komentarze nie wpływają na runtime. Ale wprowadzają w błąd programistów czytających kod.

## Lokalizacja

- `src/daemon/logging_categories.h`
- `src/daemon/logging_categories.cpp`

## Proponowane rozwiązanie

1. Przejrzeć wszystkie `Q_LOGGING_CATEGORY` definicje
2. Upewnić się, że komentarze opisują faktyczną kategorię
3. Opcjonalnie: dodać brief opis zakresu każdej kategorii

## Acceptance Criteria

- [ ] Komentarze przy kategoriach logowania są poprawne
- [ ] Brak copy-paste artefaktów
- [ ] Opcjonalnie: brief opis przy każdej kategorii

## Effort: S (<1h)
