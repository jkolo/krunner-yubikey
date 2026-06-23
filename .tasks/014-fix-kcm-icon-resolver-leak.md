# TASK-014: Memory leak - OathConfigIconResolver w KCM

## Priorytet: NISKI

## Status: ZAMKNIĘTE (RESOLVED — zweryfikowane w audycie 2026-06-22)

> **Rozwiązanie potwierdzone w kodzie.** `src/config/oath_config.cpp` konstruuje delegata jako
> `new DeviceDelegate(std::make_unique<OathConfigIconResolver>(), this)`. `DeviceDelegate` przyjmuje
> `std::unique_ptr<IDeviceIconResolver>` i trzyma go jako własny member (`device_delegate.h` —
> `std::unique_ptr<IDeviceIconResolver> m_iconResolver;`). Ownership przeniesiony przez `unique_ptr`
> (RAII), delegat sparentowany do `OathConfig` (`this`); `QListView::setItemDelegate` NIE przejmuje
> ownership → brak double-free i brak wycieku. `OathConfigIconResolver` to zwykła (nie-QObject)
> implementacja bez zasobów własnych. Opcja A z poniższego planu została zastosowana. Zadanie zamknięte.
>
> _(Uwaga: oryginalny opis wskazywał plik `yubikey_config.cpp` sprzed rename → obecnie `oath_config.cpp`.)_

## Problem

Plik `src/config/yubikey_config.cpp` - w konstruktorze `YubiKeyConfig`:

```cpp
auto *iconResolver = new OathConfigIconResolver();  // Brak parent!
m_deviceDelegate = new DeviceDelegate(iconResolver, this);
```

`OathConfigIconResolver` jest tworzony bez parenta Qt i bez `std::unique_ptr`. Jeśli konstruktor `DeviceDelegate` nie przejmuje ownership (a patrząc na kod - nie przejmuje, tylko trzyma raw pointer) to mamy leak.

### Wpływ

Niski - KCM jest tworzony/niszczony rzadko (otwarcie okna konfiguracji). Ale to narusza zasady Qt ownership i może prowadzić do use-after-free jeśli DeviceDelegate przeżyje IconResolver.

## Lokalizacja

- `src/config/yubikey_config.cpp`
- `src/config/device_delegate.h`

## Proponowane rozwiązanie

```cpp
// Opcja A: Przekazać ownership do DeviceDelegate
// W device_delegate.h:
explicit DeviceDelegate(std::unique_ptr<IDeviceIconResolver> iconResolver, QObject *parent);

// Opcja B: Qt parent (prostsze)
auto *iconResolver = new OathConfigIconResolver(this);  // parent = KCM
m_deviceDelegate = new DeviceDelegate(iconResolver, this);
```

Opcja B jest prostsza i zgodna z konwencjami Qt w projekcie.

## Acceptance Criteria

- [ ] OathConfigIconResolver ma explicit ownership (parent lub unique_ptr)
- [ ] Brak wycieku w valgrind przy wielokrotnym otwieraniu/zamykaniu KCM
- [ ] Istniejące testy przechodzą

## Effort: S (1h)
