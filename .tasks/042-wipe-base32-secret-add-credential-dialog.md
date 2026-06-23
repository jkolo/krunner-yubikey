# TASK-042: Wymazywanie sekretu base32 OATH w oknie dodawania poświadczenia po użyciu

## Priorytet: NISKI

## Status: ✅ UKOŃCZONE (2026-06-23)

> Zaimplementowane: helper `wipeSecretField()` (nadpisanie bufora + `clear()`),
> wywoływany w `showSaveResult()` (gałąź sukcesu, przed `accept()`/`deleteLater()`)
> oraz w nietrywialnym destruktorze (`= default` usunięty z `.h`, definicja w `.cpp`)
> jako siatka bezpieczeństwa dla Cancel/zamknięcia. Build + clang-tidy bez błędów.
> Świadomy kompromis (nie pełny SecureString — COW QString/QVariant) udokumentowany.

## Problem

W oknie dodawania poświadczenia OATH (`AddCredentialDialog`) sekret współdzielony (base32 seed) jest trzymany w zwykłym `QString` przez cały czas życia dialogu i nigdy nie jest wymazywany. W przeciwieństwie do obsługi haseł w daemonie (która używa `SecureMemory::SecureString`, np. `OathDevice::m_password`), seed OATH żyje tu w normalnej pamięci sterty `QString` — z mechanizmem copy-on-write, który zostawia dodatkowe kopie na zwolnionych stronach sterty aż do ich ponownego użycia.

Konkretnie:

- Pole `m_secretField` (`QLineEdit`) jest inicjalizowane wartością `initialData.secret` i pozostaje wypełnione przez całe życie okna — także po pomyślnym zapisie (`showSaveResult()` → `accept()` + `deleteLater()`), bez żadnego `clear()`.
- `AddCredentialDialog::getCredentialData()` czyta sekret do zwykłego `QString` i zapisuje go w `OathCredentialData::secret` (też `QString`):

```cpp
OathCredentialData AddCredentialDialog::getCredentialData() const
{
    OathCredentialData data;
    // ...
    data.secret = m_secretField->text().trimmed();   // surowy QString, nie SecureString
    // ...
    return data;
}
```

- Struktura jest następnie emitowana przez sygnał `credentialReadyToSave(const OathCredentialData &, const QString &)`. Ponieważ `OathCredentialData` ma `Q_DECLARE_METATYPE`, marshaling sygnału (`QVariant`) tworzy kolejne niezarządzane kopie sekretu.
- Destruktor to `~AddCredentialDialog() override = default;` — nie wymazuje niczego.

Dlaczego to problem: materiał seed OATH może utrzymywać się w pamięci procesu daemona po użyciu i pojawić się w core dump. Severity jest niski, bo jest to przejściowe okno UI, okno ekspozycji jest ograniczone do czasu życia dialogu, a ścieżka trwałego przechowywania (KWallet, `SecretStorage`) jest już zabezpieczona. Mimo to wymazanie pola i nadpisanie kopii po emisji ogranicza okno ekspozycji minimalnym kosztem.

## Lokalizacja

- `src/daemon/ui/add_credential_dialog.cpp` — `AddCredentialDialog::setupUi()` (utworzenie `m_secretField` z `initialData.secret`), `AddCredentialDialog::getCredentialData()` (odczyt sekretu, przypisanie `data.secret`), `AddCredentialDialog::onOkClicked()` (emisja `credentialReadyToSave`), `AddCredentialDialog::showSaveResult()` (zamknięcie po zapisie), `AddCredentialDialog::fillFieldsFromQrData()` (ustawienie sekretu z QR).
- `src/daemon/ui/add_credential_dialog.h` — `m_secretField`, destruktor `~AddCredentialDialog() = default`.
- `src/shared/types/oath_credential_data.h` — pole `OathCredentialData::secret` (`QString`).

## Proponowane rozwiązanie

Pełne, end-to-end przeprowadzenie sekretu przez `SecureMemory::SecureString` jest niepraktyczne dla dialogu Qt Widgets — wewnętrzny bufor `QLineEdit`, kopie COW `QString` oraz marshaling `QVariant`/`Q_DECLARE_METATYPE` w sygnałach i tak utrzymują niezarządzane kopie. Najtańszy realistyczny fix ogranicza okno ekspozycji bez dużego refactoru:

1. Po pomyślnej emisji / zamknięciu dialogu nadpisz i wyczyść pole oraz lokalne kopie. Dodaj prywatny helper, np.:

```cpp
void AddCredentialDialog::wipeSecretField()
{
    if (m_secretField) {
        // nadpisz bufor przed wyczyszczeniem (ograniczenie pozostałości w QLineEdit)
        const QString filler(m_secretField->text().length(), QLatin1Char('0'));
        m_secretField->setText(filler);
        m_secretField->clear();
    }
}
```

2. Wywołaj `wipeSecretField()` w `showSaveResult()` w gałęzi sukcesu — przed `accept()`/`deleteLater()`.

3. Zaimplementuj nietrywialny destruktor (zamiast `= default`), który wywołuje `wipeSecretField()` jako siatkę bezpieczeństwa dla przypadków anulowania/zamknięcia okna (Cancel, zamknięcie przyciskiem [x]) — wówczas trzeba usunąć `= default` z `add_credential_dialog.h` i dodać definicję w `.cpp`.

4. W `getCredentialData()` rozważ wymazanie lokalnej zmiennej tymczasowej, jeśli zostanie wprowadzona; obecnie sekret jest przypisywany wprost do `data.secret`, więc dodatkowa lokalna kopia nie istnieje — kluczowe jest wyczyszczenie pola `m_secretField` po użyciu.

Uwaga: nadpisanie `QString` nie jest gwarantowane (COW może utworzyć osobną kopię), ale w połączeniu z `clear()` na polu redukuje liczbę żywych kopii sekretu w czasie życia okna. To świadomy kompromis udokumentowany w ocenie (verifier_notes), nie pełne SecureString.

## Acceptance Criteria

- [ ] Po pomyślnym zapisie poświadczenia (`showSaveResult(true, ...)`) pole `m_secretField` jest nadpisane i wyczyszczone przed `accept()`/`deleteLater()`.
- [ ] Przy anulowaniu lub zamknięciu okna (Cancel / przycisk [x]) sekret również jest wymazywany — przez nietrywialny destruktor wywołujący helper czyszczący.
- [ ] Destruktor `~AddCredentialDialog()` nie jest już `= default` (jeśli wybrano ścieżkę z destruktorem) — definicja przeniesiona do `.cpp`.
- [ ] Helper czyszczący jest jednym źródłem prawdy (DRY), używany zarówno w `showSaveResult()`, jak i w destruktorze.
- [ ] Funkcjonalność dialogu pozostaje bez zmian: poprawny zapis poświadczenia (TOTP i HOTP), wypełnianie z QR (`fillFieldsFromQrData`), walidacja base32 — wszystko działa jak dotychczas.
- [ ] Brak regresji w testach jednostkowych/E2E; `ctest` przechodzi.
- [ ] clang-tidy przechodzi bez błędów (m.in. `misc-const-correctness`).

## Effort: S (< 2h)

## Powiązane pliki

- `src/daemon/ui/add_credential_dialog.cpp`, `src/daemon/ui/add_credential_dialog.h` — implementacja.
- `src/shared/types/oath_credential_data.h` — definicja `OathCredentialData::secret`.
- `src/daemon/utils/secure_memory.h` — referencyjny wzorzec `SecureMemory::SecureString` używany dla haseł daemona (kontekst dla decyzji o niepełnym SecureString).
- `proposal.relation_to_existing`: brak powiązanych zadań.
