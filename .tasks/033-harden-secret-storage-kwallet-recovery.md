# TASK-033: Utwardzenie SecretStorage — odzysk po zamknięciu/blokadzie KWallet oraz brak jawnych kopii restore-tokenu

## Priorytet: ŚREDNI

## Status: ✅ UKOŃCZONE (2026-06-23)

> Zaimplementowane: (a) `ensureWalletOpen()` wykrywa „uchwyt niezerowy, ale zamknięty/zablokowany",
> `delete`-uje stary uchwyt i ponawia `Wallet::openWallet` (odzysk po blokadzie KWallet bez restartu;
> brak wycieku uchwytu). (b) `loadRestoreToken()` zwraca teraz `SecureMemory::SecureString` (.h + .cpp);
> `portal_text_input.cpp` trzyma token w SecureString, tworzy transient `QByteArray` tuż przed
> libportal i wymazuje go `SecureMemory::wipeByteArray()` po `loop.exec()`. Build daemona + clang-tidy
> bez błędów; `test_secret_storage` 100%. Test odzysku po zamknięciu portfela odłożony do TASK-008/manual
> (wymaga żywego KWallet).

## Problem

W `src/daemon/storage/secret_storage.cpp` są dwa odrębne defekty dotyczące higieny KWallet.

### (a) Brak odzysku po zamknięciu/blokadzie KWallet

`SecretStorage::ensureWalletOpen()` ponawia otwarcie portfela **tylko** gdy `m_wallet` jest nullem:

```cpp
bool SecretStorage::ensureWalletOpen()
{
    if (m_wallet && m_wallet->isOpen()) {
        return true;
    }

    if (!m_wallet) {                      // <-- pułapka
        using namespace KWallet;
        m_wallet = Wallet::openWallet(Wallet::LocalWallet(), 0, Wallet::Synchronous);
    }

    if (!m_wallet || !m_wallet->isOpen()) {
        qCWarning(SecretStorageLog) << "Could not open wallet";
        return false;
    }
    ...
}
```

Gdy KWallet zablokuje/zamknie portfel po bezczynności (np. blokada ekranu, idle timeout), obiekt `m_wallet` **nie jest nullem**, ale `isOpen()` zwraca `false`. Pierwszy `if` nie przepuszcza, drugi `if (!m_wallet)` jest pomijany (wskaźnik niezerowy), więc metoda spada do `return false` na zawsze. Stary, zamknięty uchwyt `m_wallet` **nigdy nie jest resetowany** — wycieka aż do zniszczenia obiektu (zamknięcia daemona).

Skutek operacyjny: po rutynowej blokadzie KWallet urządzenia z zapisanym hasłem nie mogą się już uwierzytelnić, `savePassword()` cicho zawodzi, a perzystencja portal restore-tokenu przestaje działać — bez możliwości odzyskania inaczej niż przez restart daemona.

### (b) Restore-token portalu zwracany jako jawny QString

`SecretStorage::loadRestoreToken()` wczytuje wartość do `SecureMemory::SecureString` (która istnieje właśnie po to, by wymazywać sekrety przy destrukcji), a następnie natychmiast kopiuje ją do zwykłego, niewymazywanego QStringa:

```cpp
QString SecretStorage::loadRestoreToken()
{
    const SecureMemory::SecureString token = loadPasswordSync(QString::fromLatin1(PORTAL_TOKEN_KEY));
    return token.data();   // <-- kopia do zwykłego QString, ochrona SecureString przepada
}
```

Konsument w `src/daemon/input/portal_text_input.cpp` przechowuje wynik w zwykłym `QString restoreToken`, a potem `restoreToken.toUtf8()` tworzy kolejną niewymazywaną kopię:

```cpp
QString restoreToken;
if (m_secretStorage) {
    restoreToken = m_secretStorage->loadRestoreToken();
    ...
}
const QByteArray tokenBytes = restoreToken.toUtf8();
const char * const restore_token = restoreToken.isEmpty() ? nullptr : tokenBytes.constData();
```

Restore-token RemoteDesktop to wielokrotnego użytku poświadczenie, które auto-akceptuje globalne wstrzykiwanie klawiszy — czyli sekret, który `SecureString` powinien chronić najbardziej. Obecnie opakowanie `SecureString` nie daje żadnej ochrony, bo sekret ląduje w jawnym QString/QByteArray żyjącym do zwykłej dealokacji (ekspozycja przez swap / core dump).

## Lokalizacja

- `src/daemon/storage/secret_storage.cpp` — `SecretStorage::ensureWalletOpen()` (defekt a)
- `src/daemon/storage/secret_storage.cpp` — `SecretStorage::loadRestoreToken()` (defekt b)
- `src/daemon/storage/secret_storage.h` — deklaracja `loadRestoreToken()` (zmiana typu zwrotnego, defekt b)
- `src/daemon/input/portal_text_input.cpp` — konsument restore-tokenu w funkcji tworzenia sesji RemoteDesktop (okolice wczytania `restoreToken` i wywołania `xdp_portal_create_remote_desktop_session_full`)
- `src/daemon/utils/secure_memory.h` — `SecureMemory::SecureString`, `SecureMemory::wipeByteArray()` (wykorzystywane przez fix b)

## Proponowane rozwiązanie

### (a) Reset i ponowne otwarcie przy zamkniętym uchwycie

W `ensureWalletOpen()` rozpoznawaj przypadek „uchwyt niezerowy, ale zamknięty" i usuwaj stary uchwyt przed ponowną próbą:

```cpp
bool SecretStorage::ensureWalletOpen()
{
    if (m_wallet && m_wallet->isOpen()) {
        return true;
    }

    // Uchwyt istnieje, ale portfel został zamknięty/zablokowany — usuń go i otwórz na nowo
    if (m_wallet && !m_wallet->isOpen()) {
        delete m_wallet;
        m_wallet = nullptr;
    }

    if (!m_wallet) {
        using namespace KWallet;
        m_wallet = Wallet::openWallet(Wallet::LocalWallet(), 0, Wallet::Synchronous);
    }

    if (!m_wallet || !m_wallet->isOpen()) {
        qCWarning(SecretStorageLog) << "Could not open wallet";
        return false;
    }

    // ... reszta bez zmian (hasFolder/createFolder/setFolder)
}
```

Opcjonalnie (drugorzędne, nie wymagane do akceptacji): podłączyć sygnał `KWallet::Wallet::walletClosed()` do slotu, który proaktywnie zeruje `m_wallet`, by uniknąć trzymania zamkniętego uchwytu między operacjami.

### (b) Zwracanie SecureString i wymazanie kopii po wywołaniu portalu

1. Zmień sygnaturę `loadRestoreToken()` na `SecureMemory::SecureString` (analogicznie do `loadPasswordSync()`) w `.h` i `.cpp`:

```cpp
SecureMemory::SecureString SecretStorage::loadRestoreToken()
{
    return loadPasswordSync(QString::fromLatin1(PORTAL_TOKEN_KEY));
}
```

2. W `portal_text_input.cpp` konsumuj `SecureString` bez kopiowania do zwykłego QString. UTF-8 wyprowadzaj do `QByteArray` tuż przed wywołaniem libportal i wymazuj go zaraz po powrocie z pętli zdarzeń:

```cpp
SecureMemory::SecureString restoreToken;
if (m_secretStorage) {
    restoreToken = m_secretStorage->loadRestoreToken();
}

QByteArray tokenBytes = restoreToken.isEmpty()
    ? QByteArray()
    : restoreToken.data().toUtf8();
const char * const restore_token = tokenBytes.isEmpty() ? nullptr : tokenBytes.constData();

// ... xdp_portal_create_remote_desktop_session_full(..., restore_token, ...)
// ... loop.exec();

SecureMemory::wipeByteArray(tokenBytes);   // wymaż transient kopię po użyciu
```

> Uwaga o granicy FFI: `xdp_portal_create_remote_desktop_session_full` przyjmuje `const char*`, więc krótkotrwała niewymazywana kopia na styku z libportal jest nieunikniona. Fix **skraca okno ekspozycji** (kopia żyje tylko od `toUtf8()` do `wipeByteArray()`), ale go nie eliminuje całkowicie.

## Acceptance Criteria

- [ ] `ensureWalletOpen()` po wykryciu `m_wallet != nullptr && !isOpen()` usuwa stary uchwyt i ponawia `Wallet::openWallet(...)`.
- [ ] Po symulowanym zamknięciu portfela kolejne wywołanie operacji (`loadPasswordSync`/`savePassword`/`loadRestoreToken`) ponownie otwiera portfel i działa bez restartu daemona.
- [ ] Stary zamknięty uchwyt `m_wallet` nie wycieka (jest `delete`-owany przed ponownym otwarciem).
- [ ] `loadRestoreToken()` zwraca `SecureMemory::SecureString` (deklaracja w `.h` i definicja w `.cpp` zaktualizowane).
- [ ] `portal_text_input.cpp` nie przechowuje restore-tokenu w zwykłym `QString`; UTF-8 trafia do `QByteArray` tworzonego tuż przed wywołaniem libportal.
- [ ] `QByteArray` z tokenem jest wymazywany przez `SecureMemory::wipeByteArray()` po powrocie z `loop.exec()`.
- [ ] Zachowanie sesji portalu z istniejącym restore-tokenem pozostaje niezmienione (sesja nadal auto-akceptuje dialog uprawnień).
- [ ] Projekt buduje się bez ostrzeżeń i przechodzi clang-tidy; istniejące testy (`test_secret_storage`) pozostają zielone.

## Effort: M (2-8h)

## Powiązane pliki

- `src/daemon/storage/secret_storage.cpp`
- `src/daemon/storage/secret_storage.h`
- `src/daemon/input/portal_text_input.cpp`
- `src/daemon/utils/secure_memory.h`
- Testy: `tests/` — `test_secret_storage`
