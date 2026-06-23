# TASK-028: Wzmocnienie detekcji utraty usługi PC/SC i usunięcie martwego kodu monitoringu pojedynczego czytnika

## Priorytet: ŚREDNI

## Status: ✅ UKOŃCZONE (2026-06-23)

> Zaimplementowane: (a) `checkAndHandlePcscServiceLoss()` wykrywa teraz `SCARD_E_NO_SERVICE`,
> `SCARD_E_SERVICE_STOPPED` (0x8010001E) i `SCARD_E_INVALID_HANDLE` (0x80100003) pod tą samą bramką
> single-shot `m_pcscServiceAvailable` (świadomie NIE catch-all); dodano `#ifndef`-y dla nowych makr;
> komentarze doc zaktualizowane. (b) Usunięto martwą `monitorCardChanges()` (~88 linii) oraz martwe
> pola `m_readerName`/`m_hasReader`/`m_lastReaderState` i sygnały `readerConnected`/`readerDisconnected`
> (0 referencji zewnętrznych, potwierdzone grepem); `m_mutex` zachowany (używany przez `startMonitoring`).
> Build daemona + clang-tidy bez błędów. Test symulowanego INVALID_HANDLE/SERVICE_STOPPED odłożony
> do TASK-008 (brak harnessu `test_card_reader_monitor`; realny restart `pcscd` do weryfikacji manualnej).

## Problem

W `src/daemon/pcsc/card_reader_monitor.cpp` występują dwa powiązane defekty.

### (a) Detekcja utraty usługi PC/SC pokrywa tylko jeden kod błędu

`CardReaderMonitor::checkAndHandlePcscServiceLoss()` reaguje wyłącznie na `SCARD_E_NO_SERVICE` (0x8010001D):

```cpp
bool CardReaderMonitor::checkAndHandlePcscServiceLoss(LONG result)
{
    if (result == SCARD_E_NO_SERVICE && m_pcscServiceAvailable) {
        qCCritical(CardReaderMonitorLog) << "PC/SC service lost (SCARD_E_NO_SERVICE) - "
                                         << "emitting pcscServiceLost() for context recreation";
        m_pcscServiceAvailable = false;
        Q_EMIT pcscServiceLost();
        return true;
    }
    return false;
}
```

Restart `pcscd` często ujawnia się jednak inaczej: PC/SC Lite zwraca `SCARD_E_SERVICE_STOPPED`
(0x8010001E), a istniejące, już otwarte konteksty po restarcie daemona zwykle zawodzą z
`SCARD_E_INVALID_HANDLE` (0x80100003) na `SCardGetStatusChange`/`SCardListReaders` — nie z
`NO_SERVICE`. Żaden z tych kodów nie jest obsługiwany.

W efekcie wszystkie trzy miejsca wywołania (`monitorAllReadersForCardChanges()`:
`SCardListReaders` get-length, `SCardListReaders` get-data, oraz `SCardGetStatusChange` dla
wszystkich czytników) wpadają w generyczną gałąź:

```cpp
if (result != SCARD_S_SUCCESS) {
    // Check for PC/SC service unavailable (e.g., pcscd restart)
    if (!checkAndHandlePcscServiceLoss(result)) {
        qCWarning(CardReaderMonitorLog) << "SCardGetStatusChange failed (all readers):"
                   << QStringLiteral("0x%1").arg(result, 0, 16);
    }
    msleep(300);
    return true;        // pętla kręci się dalej na martwym kontekście
}
```

`checkAndHandlePcscServiceLoss()` zwraca `false`, sygnał `pcscServiceLost()` nigdy nie jest
emitowany, a wątek monitoringu kręci się co ~300 ms, logując ostrzeżenia na trwale zepsutym
`SCARDCONTEXT`. `OathDeviceManager::handlePcscServiceLost()` (procedura odzyskiwania z v2.4.0)
nigdy się nie uruchamia, więc kontekst nie jest odtwarzany, a urządzenia, które pozostały
podłączone podczas restartu `pcscd`, nie są ponownie wykrywane. To dokładnie ten scenariusz,
który mechanizm odzyskiwania z v2.4.0 miał naprawić — pokryty jest jednak tylko jeden z kodów
błędu.

### (b) Martwy/mylący kod monitoringu pojedynczego czytnika

`CardReaderMonitor::run()` wywołuje wyłącznie `monitorReaderChanges()` oraz
`monitorAllReadersForCardChanges()`. Metoda `monitorCardChanges()` (~90 linii) nie jest nigdy
wywoływana — grep po `src/` i `tests/` nie znajduje żadnego callera poza jej własną deklaracją
i definicją.

Co więcej, `monitorCardChanges()` czyta `m_readerName`, ale nic na monitorze tego pola nie
ustawia (nie istnieje żaden `setReaderName`), więc nawet gdyby ją wywołać, zakończyłaby się
wczesnym `return true` na sprawdzeniu `readerName.isEmpty()`. Sygnały
`readerConnected`/`readerDisconnected` są zadeklarowane, ale nigdzie nie są `Q_EMIT`-owane.
Pole `m_hasReader` nie jest nigdzie odczytywane ani zapisywane. Pole `m_lastReaderState` jest
używane wyłącznie wewnątrz martwej `monitorCardChanges()`.

`monitorCardChanges()` duplikuje logikę detekcji zmian karty już zaimplementowaną w
`monitorAllReadersForCardChanges()`. To zagrożenie utrzymaniowe: sugeruje istnienie
monitoringu pojedynczego czytnika, który może po cichu rozjechać się z żywą ścieżką, a
niewykorzystany lock muteksu w `monitorCardChanges()` implikuje kontrakt synchronizacji, który
w rzeczywistości nigdy nie jest egzekwowany.

## Lokalizacja

- `src/daemon/pcsc/card_reader_monitor.cpp`:
  - `CardReaderMonitor::checkAndHandlePcscServiceLoss()` — warunek pokrywa tylko `SCARD_E_NO_SERVICE`
  - call sites w `CardReaderMonitor::monitorAllReadersForCardChanges()` (3 wywołania `checkAndHandlePcscServiceLoss()`)
  - `CardReaderMonitor::monitorCardChanges()` — martwa metoda do usunięcia
- `src/daemon/pcsc/card_reader_monitor.h`:
  - sygnały `readerConnected(const QString&)`, `readerDisconnected(const QString&)` — zadeklarowane, nigdy nie emitowane
  - pola `m_readerName`, `m_hasReader`, `m_lastReaderState` — martwe
  - makra błędów PC/SC (sekcja `#ifndef ... SCARD_E_NO_SERVICE` w .cpp) — do uzupełnienia o nowe kody
  - komentarze doc przy `pcscServiceLost()` (sekcja Q_SIGNALS) i przy `checkAndHandlePcscServiceLoss()` (sekcja private) — wspominają tylko `SCARD_E_NO_SERVICE`
- `src/daemon/oath/oath_device_manager.cpp`:
  - `OathDeviceManager::handlePcscServiceLost()` — istniejący odbiorca sygnału (bez zmian, tylko punkt odniesienia)

## Proponowane rozwiązanie

### (a) Poszerzenie detekcji utraty usługi

W `checkAndHandlePcscServiceLoss()` traktować jako utratę/unieważnienie kontekstu kody
`SCARD_E_SERVICE_STOPPED` (0x8010001E) i `SCARD_E_INVALID_HANDLE` (0x80100003) obok obecnego
`SCARD_E_NO_SERVICE`, pod tą samą bramką single-shot `m_pcscServiceAvailable`, tak by
`OathDeviceManager::handlePcscServiceLost()` faktycznie się uruchomił:

```cpp
bool CardReaderMonitor::checkAndHandlePcscServiceLoss(LONG result)
{
    const bool serviceLost = (result == SCARD_E_NO_SERVICE)
                          || (result == SCARD_E_SERVICE_STOPPED)
                          || (result == SCARD_E_INVALID_HANDLE);

    if (serviceLost && m_pcscServiceAvailable) {
        qCCritical(CardReaderMonitorLog)
            << "PC/SC service lost (code" << QStringLiteral("0x%1").arg(result, 0, 16)
            << ") - emitting pcscServiceLost() for context recreation";
        m_pcscServiceAvailable = false;
        Q_EMIT pcscServiceLost();
        return true;
    }
    return false;
}
```

Dodać brakujące `#ifndef`-y dla `SCARD_E_SERVICE_STOPPED` i `SCARD_E_INVALID_HANDLE` w sekcji
makr na górze `card_reader_monitor.cpp` (analogicznie do istniejących `SCARD_E_NO_SERVICE` /
`SCARD_E_UNKNOWN_READER`). Zaktualizować komentarze doc w nagłówku (przy `pcscServiceLost()` i
`checkAndHandlePcscServiceLoss()`), które obecnie wymieniają tylko `SCARD_E_NO_SERVICE`.

UWAGA (ostrożność z zakresem): NIE poszerzać warunku na wszystkie kody różne od
`SCARD_S_SUCCESS`. Dokładnie `SERVICE_STOPPED` i `INVALID_HANDLE`. Przed wdrożeniem
zweryfikować, jakie konkretnie kody zwraca `pcscd` na docelowej platformie podczas restartu
(np. `journalctl` + log `pl.jkolo.yubikey.oath.daemon.*` przy `systemctl --user restart pcscd`),
żeby nie maskować innych, niezwiązanych błędów. `SCARD_E_NO_READERS_AVAILABLE` jest już
obsłużone osobno wcześniej w `monitorAllReadersForCardChanges()` i NIE należy go włączać do tej
ścieżki.

### (b) Usunięcie martwego kodu

Usunąć (zachowując `monitorAllReadersForCardChanges()` jako jedyne źródło prawdy):

- metodę `CardReaderMonitor::monitorCardChanges()` (definicja w .cpp + deklaracja w .h)
- pola `m_readerName`, `m_hasReader`, `m_lastReaderState`
- sygnały `readerConnected`, `readerDisconnected`

Po usunięciu zweryfikować, czy `m_mutex` ma jeszcze użytkowników (`startMonitoring()` go używa)
— jeśli pozostaje używany, zostaje; jeśli nie, usunąć też muteks. Aktualizować komentarze doc
nagłówka (klasy oraz metod prywatnych), żeby nie sugerowały monitoringu pojedynczego czytnika.

## Acceptance Criteria

- [ ] `checkAndHandlePcscServiceLoss()` emituje `pcscServiceLost()` dla `SCARD_E_NO_SERVICE`, `SCARD_E_SERVICE_STOPPED` oraz `SCARD_E_INVALID_HANDLE`, zachowując bramkę single-shot `m_pcscServiceAvailable`.
- [ ] Warunek NIE jest poszerzony na dowolne kody różne od `SCARD_S_SUCCESS`; `SCARD_E_NO_READERS_AVAILABLE` pozostaje obsłużone osobno i nie wyzwala odzyskiwania.
- [ ] Brakujące makra `SCARD_E_SERVICE_STOPPED` i `SCARD_E_INVALID_HANDLE` dodane jako `#ifndef`-y w `card_reader_monitor.cpp`.
- [ ] Komentarze doc przy `pcscServiceLost()` i `checkAndHandlePcscServiceLoss()` zaktualizowane o nowe kody błędów.
- [ ] Metoda `monitorCardChanges()` usunięta (definicja + deklaracja).
- [ ] Pola `m_readerName`, `m_hasReader`, `m_lastReaderState` usunięte z `card_reader_monitor.h`.
- [ ] Sygnały `readerConnected`/`readerDisconnected` usunięte; grep po `src/` i `tests/` nie znajduje żadnych referencji.
- [ ] Komentarze doc klasy/metod nie sugerują już monitoringu pojedynczego czytnika.
- [ ] Projekt kompiluje się z zerową liczbą błędów clang-tidy; pełny zestaw testów (`ctest`) przechodzi.
- [ ] (Opcjonalnie, jeśli wykonalne) test/scenariusz weryfikujący, że symulowany `INVALID_HANDLE`/`SERVICE_STOPPED` powoduje pojedynczą emisję `pcscServiceLost()`.

## Effort: M (2-8h)

## Powiązane pliki

- `src/daemon/pcsc/card_reader_monitor.cpp`, `src/daemon/pcsc/card_reader_monitor.h` — główne zmiany
- `src/daemon/oath/oath_device_manager.cpp` (`handlePcscServiceLost()`) — odbiorca sygnału, bez zmian
- TASK-012 (`012-fix-thread-safety-card-reader-monitor.md`, status DONE) — uczynił `m_pcscServiceAvailable` atomowym. TASK-028 to ODDZIELNY, nowy defekt: luka w warunku wyzwalania detekcji oraz martwy kod monitoringu — NIE jest to regresja TASK-012.
