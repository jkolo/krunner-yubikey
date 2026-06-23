# TASK-041: Naprawa wycieku QElapsedTimer w CopyToClipboard/TypeCode przy zerwaniu operacji przed callbackiem

## Priorytet: NISKI

## Status: ✅ UKOŃCZONE (2026-06-23) — Opcja A

> Zaimplementowane (Opcja A): w `CopyToClipboard()` i `TypeCode()` `QElapsedTimer`
> alokowany na stosie i przechwytywany do lambdy przez wartość (czas życia = czas życia
> lambdy); usunięto wszystkie `delete copyTimer`/`delete typeCodeTimer`. `disconnectPending()`
> bez zmian (nie wie o timerach). Build + clang-tidy bez błędów. Weryfikacja braku wycieku
> przez przegląd (lokalnie brak ASan); ścieżki osierocenia: ponowna akcja na tym samym
> credentialu oraz zniszczenie obiektu — w obu lambda (z timerem) niszczona automatycznie.

## Problem

`OathCredentialObject::CopyToClipboard()` oraz `OathCredentialObject::TypeCode()` alokują na stercie `QElapsedTimer` (instrumentacja `[TIMING]`) i przechwytują surowy wskaźnik do lambdy wyniku. `delete` na tym timerze wykonuje się **wyłącznie wewnątrz ciała tej lambdy** — w gałęzi sukcesu oraz w gałęzi błędu. Jeśli lambda nigdy nie zostanie wywołana, timer wycieka.

`CopyToClipboard()` (kotwica: `new QElapsedTimer()`):

```cpp
auto *copyTimer = new QElapsedTimer();
copyTimer->start();

executeWithCodeGeneration(true, [this, copyTimer](const QString &code, qint64, const QString &error) {
    // ...
    delete copyTimer;          // jedyne miejsce zwolnienia (sukces)
    // ...
    delete copyTimer;          // i w gałęzi błędu
});
```

Lambda wyniku jest podpięta przez `m_pendingConnection` do sygnału `CredentialService::codeGenerated`. Zerwanie tej operacji następuje przez `OathCredentialObject::disconnectPending()`, które **tylko rozłącza** połączenie, nie wywołując callbacku:

```cpp
void OathCredentialObject::disconnectPending()
{
    if (m_pendingConnection) {
        disconnect(m_pendingConnection);   // lambda nigdy się nie wykona
        m_pendingConnection = {};
    }
    // ...
}
```

`disconnectPending()` jest wołane w dwóch ścieżkach prowadzących do wycieku:

1. **Nowa operacja na tym samym credentialu** — `executeWithCodeGeneration()` na samym początku robi `disconnectPending()`, więc szybkie, powtarzane akcje copy/type rozłączają poprzednią, jeszcze nierozliczoną lambdę zanim dotrze `codeGenerated`.
2. **Zniszczenie obiektu w trakcie operacji** — wyciągnięcie klucza prowadzi przez `CredentialObjectManager::removeCredential()` → `delete credObj` → `~OathCredentialObject()` → `disconnectPending()`. Lambda zostaje rozłączona, timer nie jest zwolniony.

W obu przypadkach `QElapsedTimer` przydzielony przez `new` nigdy nie jest zwolniony. To ograniczony, lecz realny wyciek sterty na każdą „osieroconą" operację copy/type, wywoływany zwykłymi przepływami użytkownika.

## Lokalizacja

- `src/daemon/dbus/oath_credential_object.cpp` — `OathCredentialObject::CopyToClipboard()` (alokacja `new QElapsedTimer()`, `delete copyTimer` w gałęziach sukcesu i błędu).
- `src/daemon/dbus/oath_credential_object.cpp` — `OathCredentialObject::TypeCode()` (alokacja `new QElapsedTimer()`, `delete typeCodeTimer` w gałęziach sukcesu i błędu).
- `src/daemon/dbus/oath_credential_object.cpp` — `OathCredentialObject::disconnectPending()` (rozłącza bez wywołania callbacku).
- `src/daemon/dbus/oath_credential_object.cpp` — `OathCredentialObject::~OathCredentialObject()` (wywołuje `disconnectPending()`).

## Proponowane rozwiązanie

Wyeliminować surowy `new` — zarządzanie czasem życia timera nie powinno zależeć od tego, czy lambda się wykona. `QElapsedTimer` jest kopiowalny i tani, więc dwie czyste opcje:

**Opcja A — przechwycenie przez wartość (preferowane, brak sterty):**

```cpp
void OathCredentialObject::CopyToClipboard()
{
    QElapsedTimer copyTimer;
    copyTimer.start();

    executeWithCodeGeneration(true, [this, copyTimer](const QString &code, qint64, const QString &error) mutable {
        qCDebug(OathDaemonLog) << "... [TIMING] CopyToClipboard ..." << copyTimer.elapsed() << "ms";
        // brak delete — timer żyje razem z lambdą i jest niszczony automatycznie
        // ...
    });
}
```

Uwaga: lambda przechwytuje `copyTimer` przez kopię; jeśli wewnątrz wołamy niemutujące `elapsed()`, `mutable` nie jest wymagane (`elapsed()` jest `const`). Po usunięciu wszystkich `delete` lambda nie musi być `mutable`.

**Opcja B — `std::shared_ptr<QElapsedTimer>`** (gdy z jakiegoś powodu trzeba zachować semantykę wskaźnika): timer zwalnia się automatycznie wraz ze zniszczeniem lambdy, niezależnie od tego, czy callback się wykona.

W obu opcjach należy usunąć wszystkie wywołania `delete copyTimer` / `delete typeCodeTimer`. Rozwiązaniem **nie** powinno być dodanie `delete` w `disconnectPending()` — ta metoda jest generyczna (używana też przez `GenerateCode()` i `Delete()`, które nie mają timera) i nie powinna wiedzieć o instrumentacji konkretnej operacji.

Opcja A jest rekomendowana: usuwa alokację sterty całkowicie i jest najprostsza.

## Acceptance Criteria

- [ ] `CopyToClipboard()` nie używa `new QElapsedTimer()` — timer jest przechwytywany przez wartość (lub `std::shared_ptr`).
- [ ] `TypeCode()` nie używa `new QElapsedTimer()` — analogicznie.
- [ ] Usunięto wszystkie wywołania `delete copyTimer` / `delete typeCodeTimer`.
- [ ] Logi `[TIMING]` dla copy/type nadal pokazują poprawny czas (`elapsed()`).
- [ ] `disconnectPending()` pozostaje bez wiedzy o timerach (brak `delete` timera w tej metodzie).
- [ ] Brak wycieku przy: (a) szybkim powtórzeniu akcji copy/type na tym samym credentialu, (b) zniszczeniu obiektu w trakcie operacji (wyciągnięcie klucza) — potwierdzone np. ASan/Valgrind lub przeglądem.
- [ ] `clang-tidy` przechodzi z zerem błędów; projekt się buduje.

## Effort: S (< 2h)

## Powiązane pliki

- `src/daemon/dbus/oath_credential_object.cpp`, `src/daemon/dbus/oath_credential_object.h`
- `src/daemon/dbus/credential_object_manager.cpp` — `removeCredential()` (ścieżka zniszczenia obiektu)
- TASK-011 (`011-fix-connection-leak-credential-object.md`, status **DONE**) — naprawił wyciek `QMetaObject::Connection` i wprowadził wzorzec `m_pendingConnection`/`disconnectPending()`. Bieżący wyciek `QElapsedTimer` to **osobny, później wprowadzony defekt instrumentacji `[TIMING]`**, a nie regresja TASK-011: sam wzorzec connection jest poprawny, problemem jest surowa alokacja timera na sterty.
