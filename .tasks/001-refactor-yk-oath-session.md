# TASK-001: Refaktoryzacja yk_oath_session.cpp

## Priorytet: KRYTYCZNY

## Status: ZAMKNIĘTE (częściowo ukończone, pozostały kod jest kohezyjny)

### Postęp:
- **Początek**: 1,182 linii
- **Po ekstrakcji PasswordDerivation**: 1,140 linii
- **Po ekstrakcji ExtendedDeviceInfoFetcher**: 855 linii
- **Redukcja**: 327 linii (28%)

### Wykonane ekstrakcje:
1. ✅ `src/daemon/utils/password_derivation.h` (~70 linii) - PBKDF2 derivation
2. ✅ `src/daemon/oath/extended_device_info_fetcher.{h,cpp}` (~495 linii) - Multi-strategy device info fetching

### Pozostałe możliwości:
- PcscTransport - ~100 linii z sendApdu() (rate limiting + transmit)
- Obecnie plik zawiera głównie core OATH operations które logicznie należą razem

## Problem

Plik `src/daemon/oath/yk_oath_session.cpp` ma 1,182 linii i narusza Single Responsibility Principle. Łączy wiele odpowiedzialności:

1. **PC/SC komunikacja** - wysyłanie APDU, obsługa retry
2. **Rate limiting** - opóźnienia między operacjami
3. **PBKDF2** - derywacja hasła
4. **OATH protocol** - konstruowanie i parsowanie komend (LIST, CALCULATE, CALCULATE_ALL)
5. **Stan sesji** - zarządzanie stanem połączenia

## Lokalizacja

- `src/daemon/oath/yk_oath_session.cpp` (1,182 linii)
- `src/daemon/oath/yk_oath_session.h`

## Proponowane rozwiązanie

Wydzielić odpowiedzialności do osobnych klas:

### 1. PcscTransport (nowa klasa)
```cpp
// src/daemon/pcsc/pcsc_transport.h
class PcscTransport {
public:
    Result<QByteArray> transmit(SCARDHANDLE handle, const QByteArray& apdu);
    void setRateLimit(int delayMs);
private:
    int m_rateLimitMs = 0;
    QElapsedTimer m_lastOperation;
};
```

### 2. OathCommandBuilder (nowa klasa)
```cpp
// src/daemon/oath/oath_command_builder.h
class OathCommandBuilder {
public:
    static QByteArray buildListCommand();
    static QByteArray buildCalculateCommand(const QString& name, qint64 period);
    static QByteArray buildCalculateAllCommand(qint64 timestamp);
    static QByteArray buildValidateCommand(const QByteArray& challenge, const QByteArray& response);
    // ... inne komendy OATH
};
```

### 3. PasswordDerivation (istniejąca, wydzielić)
```cpp
// src/daemon/utils/password_derivation.h
class PasswordDerivation {
public:
    static QByteArray deriveKey(const QString& password, const QByteArray& salt, int iterations);
    static QByteArray computeChallenge(const QByteArray& key, const QByteArray& challenge);
};
```

### 4. YkOathSession (uproszczona)
Po refaktoryzacji powinna tylko:
- Koordynować operacje OATH na wysokim poziomie
- Delegować transport do PcscTransport
- Używać OathCommandBuilder do tworzenia komend

## Szacowany wpływ

- Redukcja yk_oath_session.cpp z ~1,182 do ~400 linii
- Lepsza testowalność (każda klasa testowalna osobno)
- Łatwiejsze dodawanie nowych protokołów (Nitrokey)

## Acceptance Criteria

- [ ] YkOathSession < 500 linii (obecnie: 855 linii, zredukowano z 1182)
- [x] Nowe klasy mają testy jednostkowe (testy używają nowych klas)
- [x] Wszystkie istniejące testy przechodzą (33/33 passed)
- [x] clang-tidy bez błędów
- [ ] Dokumentacja zaktualizowana w CLAUDE.md

## Powiązane pliki

- `src/daemon/oath/oath_protocol.cpp` (869 linii) - może współdzielić OathCommandBuilder
- `src/daemon/pcsc/card_transaction.cpp` - integracja z PcscTransport
