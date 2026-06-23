# TASK-038: YubiKey 5/4 FIPS błędnie klasyfikowany jako "Nitrokey 3C" w deviceModelToString

## Priorytet: NISKI

## Status: ✅ UKOŃCZONE (2026-06-23) — heurystyka (decyzja usera)

> Zaimplementowane: gałąź Nitrokey w `deviceModelToString()` wymaga teraz `versionByte == 0x00`
> **ORAZ** `capByte == 0x0F` (sygnatura capabilities Nitrokey z `NitrokeyModelDetector`); YubiKey
> 5 FIPS (caps 0xFF, np. `0x02000AFF`) wpada w `modelToString()` → poprawny string "YubiKey ... FIPS".
> Poprawiono fałszywy komentarz „version byte 0x04-0x07". Dodano test regresyjny
> `testDeviceModelToString_YubiKey5FIPS_NotNitrokey` (+ `device_model.cpp`/`yubikey_model.cpp` do
> źródeł `test_nitrokey_model_detector` w CMake); 25/25 zielone, clang-tidy czysty.
>
> **Świadomy kompromis:** to heurystyka (bajt capabilities), nie pełna naprawa — `DeviceRecord`
> przechowuje tylko kod (uint32), nie markę. Robustny fix = kolumna `brand` w DB (Opcja B w taskach)
> — odrzucony przez usera jako nadmiarowy dla NISKI defektu offline/kosmetycznego.

## Problem

Funkcja `deviceModelToString()` (`src/shared/types/device_model.cpp`) próbuje wywnioskować markę urządzenia z najwyższego bajtu zakodowanego `modelCode` (0xSSVVPPFF). Gdy najwyższy bajt (`generationByte`) == `0x02` oraz drugi bajt (`versionByte`) == `0x00`, zwraca bezwarunkowo `"Nitrokey 3C"` (z sufiksem `" NFC"` przy `patchByte >= 0x0A`):

```cpp
const quint8 generationByte = (modelCode >> 24) & 0xFF;
if (generationByte == 0x02) {
    const quint8 versionByte = (modelCode >> 16) & 0xFF;
    // Nitrokey 3 has version byte 0x00 in most cases
    // YubiKey 5 FIPS has version byte in range 0x04-0x07   <-- KOMENTARZ NIEPRAWDZIWY
    if (versionByte == 0x00) {
        QString base = QStringLiteral("Nitrokey 3C");
        const quint8 patchByte = (modelCode >> 8) & 0xFF;
        if (patchByte >= 0x0A) {
            base += QStringLiteral(" NFC");
        }
        return base;
    }
}
return modelToString(modelCode);
```

Problem polega na tym, że w jednolitym kodowaniu YubiKey najwyższy bajt to **seria** (`YubiKeySeries`), a `YubiKeySeries::YubiKey5FIPS = 0x02` (`src/shared/types/yubikey_model.h`). Drugi bajt to **wariant** (`YubiKeyVariant`), gdzie `Standard = 0x00`. Dla standardowego YubiKey 5 FIPS `versionByte` wynosi więc `0x00`.

Udokumentowany w `yubikey_model.h` przykład `YubiKey 5C NFC FIPS = 0x02000AFF` rozkłada się na: `generationByte = 0x02`, `versionByte = 0x00`, `patchByte = 0x0A`. Taki kod wpada prosto w gałąź Nitrokey i zwraca `"Nitrokey 3C NFC"` — zamiast poprawnego stringu FIPS, który dałoby `modelToString()` (obsługuje `YubiKey5FIPS`/`YubiKey4FIPS`, dokleja sufiks `" FIPS"` — `src/shared/types/yubikey_model.cpp`).

Komentarz w kodzie ("YubiKey 5 FIPS has version byte in range 0x04-0x07") jest fałszywy — ten bajt to wariant, normalnie `0x00`.

### Dlaczego to jest problem

Kolizja jest rzeczywista: detektor Nitrokey (`NitrokeyModelDetector`, `src/daemon/oath/nitrokey_model_detector.cpp`) faktycznie koduje generację NK3C jako `0x02` w najwyższym bajcie (`enum ... NK3C = 0x02`, `model.modelCode = (generation << 24) | ...`). Więc YubiKey5FIPS (seria 0x02) i Nitrokey 3C (generacja 0x02) mają identyczny najwyższy bajt — z samego `modelCode` marki nie da się odróżnić.

Skutek dla użytkownika: offline/cache'owany YubiKey 5 FIPS (i każdy kod FIPS z najwyższym bajtem 0x02) jest pokazywany jako `"Nitrokey 3C"` w KCM / liście urządzeń cache'owanych, z błędną nazwą marki i błędną ikoną. Konsument to `DeviceLifecycleService::buildDeviceInfo()` w gałęzi `!isConnected` (`src/daemon/services/device_lifecycle_service.cpp`), gdzie `info.deviceModel = deviceModelToString(dbRecord->deviceModel)` zasila `DeviceInfo.deviceModel`. Dla urządzeń podłączonych (`isConnected`) string brany jest wprost z `device->deviceModel().modelString`, więc defekt dotyczy wyłącznie ścieżki offline/cache.

YubiKey 4 FIPS (`YubiKey4FIPS = 0x12`) nie jest dotknięty, bo jego najwyższy bajt to `0x12`, nie `0x02`.

## Lokalizacja

- `src/shared/types/device_model.cpp` — `deviceModelToString()` (gałąź `generationByte == 0x02 && versionByte == 0x00`)
- `src/shared/types/yubikey_model.h` — `YubiKeySeries::YubiKey5FIPS = 0x02`; komentarz przykładu `0x02000AFF`
- `src/shared/types/yubikey_model.cpp` — `modelToString()` (poprawna obsługa serii FIPS, docelowa ścieżka)
- `src/daemon/services/device_lifecycle_service.cpp` — `DeviceLifecycleService::buildDeviceInfo()` (konsument, ścieżka `!isConnected`)
- `src/daemon/oath/nitrokey_model_detector.cpp` — `detectNitrokeyModel()` (źródło kolizji: NK3C generacja 0x02 w najwyższym bajcie)
- `src/daemon/storage/oath_database.h` — `OathDatabase::DeviceRecord` (przechowuje tylko `deviceModel` jako kod, brak osobnego pola marki)

## Proponowane rozwiązanie

Nie wnioskować marki z niejednoznacznego najwyższego bajtu. Marka jest znana autorytatywnie w innych miejscach (`DeviceModel`/`detectBrandFromModelString` z `device_brand.h`, już dołączonego w `device_model.cpp`). Trzeba ją podać jawnie do dekodowania zamiast zgadywać z kodu.

Uwaga implementacyjna: rekord bazy (`OathDatabase::DeviceRecord`) **nie** przechowuje obecnie osobnego pola marki ani `modelString` — tylko numeryczny `deviceModel`. Dlatego dwie spójne ścieżki:

### Opcja A (mniejsza zmiana, bez zmiany schematu DB)

Dodać parametr `DeviceBrand` do `deviceModelToString()` i przekazać go z miejsca wywołania:

```cpp
QString deviceModelToString(quint32 modelCode, DeviceBrand brand)
{
    if (modelCode == 0x00000000) {
        return QStringLiteral("Unknown Device");
    }
    if (brand == DeviceBrand::Nitrokey) {
        // dotychczasowe dekodowanie Nitrokey (0x02/0x00 -> "Nitrokey 3C" [+ " NFC"])
        ...
    }
    // YubiKey (w tym seria 0x02 == YubiKey5FIPS) i wszystko inne
    return modelToString(modelCode);
}
```

Ponieważ `DeviceRecord` nie ma marki, wymaga to dostarczenia jej do `buildDeviceInfo()` — np. utrwalenia marki w bazie (rozszerzenie schematu i `updateDeviceInfo()`), albo wyprowadzenia jej raz przy zapisie i przechowania osobno. Bez źródła marki w cache nie da się rozróżnić YubiKey5FIPS od Nitrokey3C dla urządzenia offline.

### Opcja B (utrwalenie marki w DB)

Dodać kolumnę `brand` do tabeli `devices` i pola `DeviceBrand brand` do `DeviceRecord`, ustawiać przy zapisie urządzenia (marka jest znana w momencie wykrycia: `detectBrand()` w warstwie daemona). Wtedy w `buildDeviceInfo()`:

```cpp
info.deviceModel = (dbRecord->brand == DeviceBrand::Nitrokey)
    ? deviceModelToString(dbRecord->deviceModel, DeviceBrand::Nitrokey)
    : modelToString(dbRecord->deviceModel);
```

To rozwiązuje kolizję trwale dla wszystkich cache'owanych urządzeń. Wymaga migracji schematu SQLite (kolumna z DEFAULT, np. YubiKey jako wartość domyślna dla istniejących rekordów).

Należy też poprawić/usunąć fałszywy komentarz "YubiKey 5 FIPS has version byte in range 0x04-0x07" — ten bajt to wariant (`Standard = 0x00`), nie wersja.

Decyzję A vs B (zakres zmian / migracja DB) zostawić do akceptacji — obie są poprawne, różnią się trwałością rozwiązania dla rekordów offline.

## Acceptance Criteria

- [ ] `deviceModelToString()` nie wnioskuje marki wyłącznie z najwyższego bajtu `modelCode`
- [ ] Kod FIPS YubiKey z najwyższym bajtem 0x02 (np. `0x02000AFF`) zwraca string YubiKey FIPS (zawiera "YubiKey" i "FIPS"), a NIE "Nitrokey 3C NFC"
- [ ] Prawdziwe kody Nitrokey 3C (generacja 0x02) nadal zwracają poprawny "Nitrokey 3C"/"Nitrokey 3C NFC"
- [ ] Fałszywy komentarz o "version byte in range 0x04-0x07" poprawiony lub usunięty
- [ ] Ikona dla cache'owanego YubiKey FIPS rozwiązuje się jako YubiKey, nie Nitrokey
- [ ] Test regresyjny: `deviceModelToString(0x02000AFF, ...)` daje string YubiKey FIPS; osobny przypadek potwierdza, że kod Nitrokey 3C nadal daje "Nitrokey 3C"
- [ ] (Jeśli Opcja B) migracja schematu SQLite z bezpieczną wartością domyślną dla istniejących rekordów; istniejące testy `test_oath_database` przechodzą
- [ ] Wszystkie istniejące testy przechodzą

## Effort: S (< 2h)

## Powiązane pliki

- `src/shared/types/device_model.{h,cpp}` (deklaracja i implementacja `deviceModelToString`)
- `src/shared/types/yubikey_model.{h,cpp}` (`YubiKeySeries`, `modelToString`, `isFIPS`)
- `src/shared/types/device_brand.{h,cpp}` (`DeviceBrand`, `detectBrandFromModelString`)
- `src/daemon/services/device_lifecycle_service.cpp` (`buildDeviceInfo`, konsument)
- `src/daemon/oath/nitrokey_model_detector.cpp` (kodowanie NK3C — kolizja)
- `src/daemon/storage/oath_database.{h,cpp}` (`DeviceRecord`, ew. migracja przy Opcji B)
- `tests/` (nowy test regresyjny dla `deviceModelToString`)
- `relation_to_existing`: brak powiązania z istniejącymi zadaniami (001-037) — nowy, samodzielny defekt.
