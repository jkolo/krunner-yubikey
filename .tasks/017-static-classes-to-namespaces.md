# TASK-017: Static-only classes powinny być namespace functions

## Priorytet: NISKI

## Status: DONE

## Problem

Kilka klas w projekcie zawiera wyłącznie statyczne metody, bez stanu ani instancji:

1. `CredentialFormatter` - `formatDisplayName()`, `formatCodeDisplay()` (statyczne)
2. `DeviceNameFormatter` - `getDeviceDisplayName()` (statyczna)
3. `NotificationHelper` - `calculateNotificationDuration()` (statyczna)

W C++ idiomatycznym, klasy bez stanu powinny być namespace z free functions:

```cpp
// Zamiast:
class CredentialFormatter {
public:
    static QString formatDisplayName(...);
};

// Powinno być:
namespace CredentialFormatter {
    QString formatDisplayName(...);
}
```

### Dlaczego:

- Free functions w namespace są idiomatyczne w C++
- Brak potrzeby `class` keyword i `public:`
- Łatwiejsze do testowania (nie trzeba mockować klasy)
- clang-tidy rule `cppcoreguidelines-avoid-non-const-global-variables` nie stosuje się

## Lokalizacja

- `src/daemon/actions/formatting/credential_formatter.h`
- `src/daemon/actions/utils/device_name_formatter.h`
- `src/daemon/workflows/notification_helper.h`

## Proponowane rozwiązanie

Zamienić `class` z `static` na `namespace` z free functions. Nie zmienia API ani wywołań (syntax `ClassName::method()` jest identyczny dla obu).

**Uwaga:** Jeśli jakakolwiek z tych klas jest forward-declared gdzieś w kodzie, trzeba usunąć forward declaration (namespace nie można forward-declare).

## Acceptance Criteria

- [x] Static-only classes zamienione na namespace functions
- [x] Forward declarations usunięte/zastąpione include (brak forward deklaracji tych klas)
- [x] Brak zmian w calling code (syntax identyczny)
- [x] clang-tidy czysto (build bez błędów)
- [x] Istniejące testy przechodzą (31/34, 3 pre-existing E2E)

## Effort: S (1-2h)
