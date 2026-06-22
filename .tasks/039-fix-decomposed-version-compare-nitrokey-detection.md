# TASK-039: Naprawa rozłożonego porównania wersji w detekcji modelu Nitrokey

## Priorytet: NISKI

## Status: ✅ UKOŃCZONE (2026-06-23)

> Zaimplementowane: `detectUSBVariant()` używa `firmware >= Version(1, 6, 0)`, `hasNFC()`
> używa `firmware >= Version(1, 5, 0)` (zachowane bramkowanie Mini). Dodany test
> regresyjny `testFutureFirmware_2_0_0` (2.0.0 → NK3C + NFC); zaktualizowano mylący
> komentarz w `testVeryNewFirmware`. `test_nitrokey_model_detector`: 24/24 zielone,
> clang-tidy bez błędów.

## Problem

Detekcja modelu Nitrokey porównuje wersję firmware przez osobne porównania pól `major()` i `minor()` połączone operatorem `&&` (antywzorzec "broken decomposed compare"). To nie jest poprawne porównanie wersji semantycznej.

W `detectUSBVariant()`:

```cpp
// Nitrokey 3C typically has firmware 1.6.0+
if (firmware.major() >= 1 && firmware.minor() >= 6) {
    return NitrokeyGeneration::NK3C;
}
```

W `hasNFC()`:

```cpp
// NFC introduced in firmware 1.5.0+
return firmware.major() >= 1 && firmware.minor() >= 5;
```

Problem: warunek `major() >= 1 && minor() >= N` nie odzwierciedla relacji "wersja >= X.N.0". Dla firmware 2.0.0 (`major()==2`, `minor()==0`):
- `detectUSBVariant`: `2 >= 1` jest prawdą, ale `0 >= 6` jest fałszem → cały warunek fałszywy → urządzenie błędnie sklasyfikowane jako **NK3A** zamiast NK3C.
- `hasNFC`: `0 >= 5` jest fałszem → zwraca `false` → urządzenie błędnie oznaczone jako **bez NFC**.

W efekcie nowsze urządzenie z firmware `2.x` (lub dowolny release `X.0.0` / `X.<6`) zostanie błędnie wykryte: zły wariant USB (NK3A vs NK3C), zła flaga NFC, błędny `modelString` i błędna ikona.

Defekt jest dziś latentny — obecne firmware NK3 to gałąź `1.x` (wszystkie `>= 1.5.0`), więc każde realne urządzenie klasyfikuje się poprawnie jako NK3C z NFC. Regresja pojawi się cicho przy pierwszym podbiciu major do `2` lub wydaniu `X.0.x` / `X.<minimum>`.

Klasa `Version` (`src/shared/utils/version.h`) udostępnia kompletny zestaw operatorów porównania (`operator<`, `operator<=`, `operator>`, `operator>=`, linie 64-69), które poprawnie porównują pełną trójkę major.minor.patch — ale nie są tu używane.

## Lokalizacja

- `src/daemon/oath/nitrokey_model_detector.cpp` — `detectUSBVariant()` (warunek `firmware.major() >= 1 && firmware.minor() >= 6`)
- `src/daemon/oath/nitrokey_model_detector.cpp` — `hasNFC()` (warunek `firmware.major() >= 1 && firmware.minor() >= 5`)
- `src/shared/utils/version.h` — `Version::operator>=` (i pozostałe operatory porównania, linie 64-69)

## Proponowane rozwiązanie

Zastąpić rozłożone porównania istniejącymi operatorami klasy `Version`, które porównują całą wersję poprawnie.

W `detectUSBVariant()`:

```cpp
if (firmware >= Version(1, 6, 0)) {
    return NitrokeyGeneration::NK3C;
}
```

W `hasNFC()` (bramkowanie wariantów Mini pozostaje bez zmian, dodane jest tylko poprawne porównanie):

```cpp
static bool hasNFC(const Version &firmware, NitrokeyGeneration generation)
{
    // Mini variants don't have NFC
    if (generation == NitrokeyGeneration::NK3A_Mini || generation == NitrokeyGeneration::NK3C_Mini) {
        return false;
    }

    // NFC introduced in firmware 1.5.0+
    return firmware >= Version(1, 5, 0);
}
```

`Version` jest już zaimportowana (`using Shared::Version;`), więc nie są potrzebne dodatkowe include'y. Komentarze w nagłówkach heurystyk (`>=1.6.0`, `1.5.0+`) pozostają zgodne ze zmienionym kodem.

Dodatkowo warto rozszerzyć `tests/test_nitrokey_model_detector.cpp` o przypadek regresyjny dla firmware `2.0.0`, weryfikujący że urządzenie jest nadal wykrywane jako NK3C z NFC (obecne testy pokrywają tylko firmware z gałęzi `1.x`).

## Acceptance Criteria

- [ ] `detectUSBVariant()` używa `firmware >= Version(1, 6, 0)` zamiast `firmware.major() >= 1 && firmware.minor() >= 6`
- [ ] `hasNFC()` używa `firmware >= Version(1, 5, 0)` zamiast `firmware.major() >= 1 && firmware.minor() >= 5`, zachowując osobne bramkowanie wariantów Mini
- [ ] Firmware `2.0.0` klasyfikuje się jako NK3C (a nie NK3A) i z flagą NFC = true
- [ ] Istniejące testy w `tests/test_nitrokey_model_detector.cpp` nadal przechodzą (1.4.0 → brak NFC, 1.5.0 → NFC, 1.6.0 → NK3C)
- [ ] Dodany test regresyjny dla firmware `2.0.0` (NK3C + NFC) przechodzi
- [ ] Build przechodzi z clang-tidy bez błędów

## Effort: S (< 2h)

## Powiązane pliki

- `src/daemon/oath/nitrokey_model_detector.cpp` — pliki do zmiany
- `src/daemon/oath/nitrokey_model_detector.h` — nagłówek
- `src/shared/utils/version.h` — używane operatory `Version`
- `tests/test_nitrokey_model_detector.cpp` — testy do rozszerzenia
- `relation_to_existing`: brak powiązań z istniejącymi zadaniami
