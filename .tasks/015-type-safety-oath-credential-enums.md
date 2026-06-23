# TASK-015: Type safety - OathCredential używa int zamiast enum

## Priorytet: NISKI

## Status: DONE

## Problem

Plik `src/shared/types/oath_credential.h`:

```cpp
int type = 2;        // 1=HOTP, 2=TOTP - powinno być enum
int algorithm = 1;   // 1=SHA1, 2=SHA256, 3=SHA512 - powinno być enum
```

Te magic numbers są rozrzucone po kodzie:
- `oath_credential_object.cpp:135` - `m_credential.type == 2 ? "TOTP" : "HOTP"`
- `oath_credential_object.cpp:143` - switch na algorithm (1,2,3)
- `oath_credential.cpp` - isTotp() sprawdza `type == 2`

Ryzyka:
- Brak compile-time validation (każda wartość int jest akceptowalna)
- Łatwo pomylić wartości (czy 1 to HOTP czy TOTP?)
- Magic numbers zamiast semantycznych nazw

## Lokalizacja

- `src/shared/types/oath_credential.h`
- `src/shared/types/oath_credential.cpp`
- `src/daemon/dbus/oath_credential_object.cpp`
- `src/daemon/oath/yk_oath_session.cpp` (parsing z APDU)

## Proponowane rozwiązanie

```cpp
// W oath_credential.h lub osobnym pliku:
enum class OathType : uint8_t {
    Hotp = 1,
    Totp = 2
};

enum class OathAlgorithm : uint8_t {
    SHA1 = 1,
    SHA256 = 2,
    SHA512 = 3
};

struct OathCredential {
    OathType type = OathType::Totp;
    OathAlgorithm algorithm = OathAlgorithm::SHA1;
    // ...
};
```

### Konwersja z APDU:

```cpp
// W yk_oath_session.cpp:
credential.type = static_cast<OathType>(rawByte & 0xF0);  // lub explicit mapping
```

## Acceptance Criteria

- [x] `type` i `algorithm` są enum class (nie int)
- [x] Brak magic numbers 1, 2, 3 dla type/algorithm w kodzie
- [x] D-Bus interface nadal zwraca strings ("TOTP", "SHA256") - bez zmiany API
- [x] Konwersja z/do APDU byte values przetestowana
- [x] Istniejące testy przechodzą (31/34, same 3 pre-existing E2E failures)

## Effort: M (3-4h)

## Powiązane pliki

- `src/daemon/oath/oath_protocol.h` (stałe OATH protokołu)
