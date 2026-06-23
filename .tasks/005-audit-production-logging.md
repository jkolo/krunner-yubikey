# TASK-005: Audyt logowania produkcyjnego

## Priorytet: WYSOKI (bezpieczeństwo)

## Status: DONE

## Wynik audytu

SecureLogging utility (`src/daemon/utils/secure_logging.h`) istniał już i był stosowany
w większości miejsc. Znaleziono i naprawiono:
- `oath_protocol.cpp:823` - serial number logowany jawnie na INFO → maskSerial()
- `oath_protocol.cpp:763` - serial number logowany jawnie na DEBUG → maskSerial() (defense-in-depth)

Pełny audyt potwierdził:
- Żadne TOTP kody NIE są logowane (code values nigdzie w logach)
- Hasła NIE są logowane (tylko status operacji: "saved", "failed", "required")
- APDU data nie jest logowana jawnie (SecureLogging::safeByteInfo() używany)
- extended_device_info_fetcher.cpp używa SecureLogging::maskSerial() prawidłowo
- yk_oath_session.cpp używa SecureLogging::safeByteInfo() i safeApduInfo()

## Problem

Projekt ma 1,304 wywołań logowania. Należy upewnić się, że:
1. Wrażliwe dane nie są logowane (kody TOTP, hasła, numery seryjne)
2. Poziomy logowania są odpowiednie (DEBUG vs INFO vs WARNING)
3. Logi produkcyjne nie zaśmiecają journald

## Lokalizacja

- Wszystkie pliki z `qCDebug`, `qCInfo`, `qCWarning`, `qCCritical`
- Szczególnie: `src/daemon/oath/` (wysoka ilość operacji na wrażliwych danych)

## Znane problemy (naprawione)

1. `oath_protocol.cpp:823` - serial number logowany na INFO bez maskowania → naprawione: SecureLogging::maskSerial()
2. `oath_protocol.cpp:763` - serial number na DEBUG bez maskowania → naprawione: defense-in-depth

## Checklist audytu

### Kategorie wrażliwych danych

| Dane | Czy może być logowane? | Uwagi |
|------|------------------------|-------|
| TOTP kod | NIE | Nigdy |
| Hasło | NIE | Nigdy (nawet hash) |
| Serial number | OSTROŻNIE | Tylko w DEBUG |
| Device ID | TAK | Wewnętrzny identyfikator |
| Credential name | TAK | Nie zawiera sekretu |
| Issuer | TAK | Publiczna informacja |
| Account/username | OSTROŻNIE | Może być PII |
| APDU data | NIE (w produkcji) | Tylko DEBUG |

### Pliki do przeglądu

1. [ ] `src/daemon/oath/yk_oath_session.cpp` - APDU logging
2. [ ] `src/daemon/oath/oath_device.cpp` - operacje na hasłach
3. [ ] `src/daemon/services/credential_service.cpp` - generowanie kodów
4. [ ] `src/daemon/services/password_service.cpp` - zarządzanie hasłami
5. [ ] `src/daemon/storage/secret_storage.cpp` - KWallet operations
6. [ ] `src/daemon/dbus/*.cpp` - D-Bus marshaling (exposed data)

## Proponowane działania

### 1. Stworzyć helper do bezpiecznego logowania

```cpp
// src/daemon/utils/secure_logging.h
namespace SecureLogging {
    // Maskuje wszystko poza pierwszymi/ostatnimi 2 znakami
    QString maskSensitive(const QString& value);

    // Dla numerów seryjnych - pokazuje tylko ostatnie 4 cyfry
    QString maskSerial(const QString& serial);

    // Dla credential names - pokazuje tylko issuer
    QString maskCredentialName(const QString& name);
}
```

### 2. Zdefiniować politykę logowania

```cpp
// DEBUG - pełne dane (tylko development)
qCDebug(YubiKeyOathDeviceLog) << "APDU:" << apdu.toHex();

// INFO - zamaskowane dane
qCInfo(YubiKeyOathDeviceLog) << "Code generated for:" << maskCredentialName(name);

// WARNING/CRITICAL - nigdy wrażliwe dane
qCWarning(YubiKeyOathDeviceLog) << "Authentication failed for device";
```

### 3. Conditional compilation dla development logs

```cpp
#ifdef QT_DEBUG
    qCDebug(YubiKeyOathDeviceLog) << "Full APDU:" << apdu.toHex();
#endif
```

## Acceptance Criteria

- [ ] Żadne TOTP kody nie są logowane w INFO/WARNING
- [ ] Hasła nigdy nie są logowane
- [ ] Numery seryjne zamaskowane w produkcji
- [ ] DEBUG logi wymagają explicit włączenia
- [ ] Dokumentacja polityki logowania
- [ ] Code review dla wszystkich plików z logowaniem

## Narzędzia do audytu

```bash
# Znajdź wszystkie logi z potencjalnie wrażliwymi danymi
grep -rn "qCInfo\|qCWarning\|qCCritical" src/ | grep -i "code\|password\|serial\|secret"

# Policz logi per kategoria
grep -rn "qCDebug" src/ | wc -l
grep -rn "qCInfo" src/ | wc -l
```

## Powiązane

- GDPR compliance (jeśli dotyczy)
- Security best practices dla logging
