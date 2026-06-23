# TASK-006: Wydzielenie magic numbers do stałych

## Priorytet: NISKI

## Status: DONE (częściowo - najważniejsze)

## Problem

W kodzie znajduje się 180 magic numbers (wartości liczbowe bez nazw). Utrudnia to:
- Zrozumienie kodu
- Utrzymanie spójności
- Wyszukiwanie użyć danej wartości

## Przykłady problemów

### PC/SC Error Codes

```cpp
// Obecny kod
if (result == 0x8010001D) {  // Co to znaczy?
    handleServiceLost();
}

// Powinno być
if (result == SCARD_E_NO_SERVICE) {
    handleServiceLost();
}
```

### OATH Protocol Constants

```cpp
// Obecny kod
if (sw == 0x6985) {  // Touch required? Wrong password?
    ...
}

// Powinno być
if (sw == OATH_SW_TOUCH_REQUIRED) {  // Jasne!
    ...
}
```

### Timeouts

```cpp
// Obecny kod
QTimer::singleShot(500, ...);  // Dlaczego 500ms?

// Powinno być
QTimer::singleShot(PCSC_RECOVERY_DELAY_MS, ...);
```

## Lokalizacje do przejrzenia

1. `src/daemon/oath/yk_oath_session.cpp` - APDU status words
2. `src/daemon/oath/oath_protocol.cpp` - OATH constants
3. `src/daemon/pcsc/` - PC/SC error codes
4. `src/daemon/workflows/` - timeouts, delays
5. `src/config/` - UI sizes, margins

## Proponowane stałe

### 1. PC/SC Error Codes (już częściowo w winscard.h)

```cpp
// src/daemon/pcsc/pcsc_error_codes.h
namespace PcscErrorCodes {
    constexpr LONG NO_SERVICE = 0x8010001D;  // SCARD_E_NO_SERVICE
    constexpr LONG REMOVED_CARD = 0x80100069;
    constexpr LONG RESET_CARD = 0x80100068;
    // ... inne
}
```

### 2. OATH Status Words

```cpp
// src/daemon/oath/oath_status_words.h (lub rozszerzyć oath_error_codes.h)
namespace OathStatusWords {
    constexpr uint16_t SUCCESS = 0x9000;
    constexpr uint16_t TOUCH_REQUIRED_YUBIKEY = 0x6985;
    constexpr uint16_t TOUCH_REQUIRED_NITROKEY = 0x6982;
    constexpr uint16_t WRONG_PASSWORD = 0x6982;
    constexpr uint16_t AUTH_REQUIRED = 0x6982;
    constexpr uint16_t INVALID_DATA = 0x6A80;
    constexpr uint16_t CONDITIONS_NOT_SATISFIED = 0x6985;
}
```

### 3. Protocol Tags (OATH TLV)

```cpp
// Rozszerzyć oath_protocol.h
namespace OathProtocol {
    namespace Tags {
        constexpr uint8_t NAME = 0x71;
        constexpr uint8_t RESPONSE = 0x75;
        constexpr uint8_t TOUCH = 0x7C;
        constexpr uint8_t PROPERTY = 0x78;
        constexpr uint8_t SERIAL_NUMBER = 0x8F;
        // ... inne
    }
}
```

### 4. Timeouts & Delays

```cpp
// src/daemon/config/timing_constants.h
namespace TimingConstants {
    constexpr int PCSC_RECOVERY_DELAY_MS = 500;
    constexpr int TOUCH_POLL_INTERVAL_MS = 500;
    constexpr int DEFAULT_TOUCH_TIMEOUT_S = 15;
    constexpr int NOTIFICATION_COUNTDOWN_INTERVAL_MS = 1000;
    constexpr int PORTAL_SESSION_TIMEOUT_MS = 30000;
}
```

## Plan implementacji

1. [ ] Stworzyć plik `timing_constants.h` dla timeouts
2. [ ] Rozszerzyć `oath_protocol.h` o brakujące tagi
3. [ ] Stworzyć `oath_status_words.h` lub rozszerzyć `oath_error_codes.h`
4. [ ] Przejść przez każdy plik z magic numbers i zastąpić
5. [ ] Dodać komentarze wyjaśniające dla mniej oczywistych stałych

## Zrealizowane zmiany

1. Dodano `SW_CONDITIONS_NOT_SATISFIED = 0x6985` do `OathProtocol` (oath_protocol.h:60)
2. Dodano `OATH_PBKDF2_ITERATIONS = 1000` i `OATH_DERIVED_KEY_LENGTH = 16` do `PasswordDerivation` (password_derivation.h:26-29)
3. Zastąpiono hardcoded `0x6985` → `OathProtocol::SW_CONDITIONS_NOT_SATISFIED` w:
   - yk_oath_protocol.cpp:117
   - yk_oath_session.cpp:279
   - nitrokey_oath_session.cpp:116
4. Zastąpiono hardcoded `0x6982` → `OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED` w:
   - nitrokey_oath_session.cpp:52
   - nitrokey_secrets_oath_protocol.cpp:77
5. Zastąpiono PBKDF2 magic numbers → named constants w:
   - yk_oath_session.cpp:399 i 616

**Nierealizowane (low priority):**
- Timing constants (timeouts/delays) - każdy używany w jednym miejscu, z komentarzem
- UI constants (pixel values) - lokalne, z kontekstem
- device_capabilities.cpp 0x6985/0x6982 - shared/ warstwa nie może zależeć od daemon/ OathProtocol
- secure_logging.h switch/case - wartości czytelne w kontekście switch

## Acceptance Criteria

- [x] Wszystkie OATH status words jako stałe (SW_CONDITIONS_NOT_SATISFIED dodane)
- [x] PBKDF2 parametry jako named constants
- [x] clang-tidy bez błędów
- [x] Istniejące testy przechodzą (31/34, 3 pre-existing E2E)
- [ ] ~~Magic numbers < 50~~ (partial - skupiono się na najważniejszych: protokół + krypto)
- [ ] ~~Timeouts z nazwami opisowymi~~ (low impact - single-use z komentarzami)

## Uwagi

clang-tidy ma regułę `readability-magic-numbers`, ale jest wyłączona dla:
- Crypto constants (dopuszczalne)
- Array indices 0, 1 (dopuszczalne)
- Common values (1000 dla ms→s)

Nie wszystkie magic numbers muszą być usunięte - focus na wartości:
- Używanych w więcej niż jednym miejscu
- Których znaczenie nie jest oczywiste
- Które mogą się zmieniać (konfiguracja)
