# TASK-040: Symetryzacja InterfacesRemoved z InterfacesAdded (ogłaszanie DeviceSession przy usuwaniu)

## Priorytet: NISKI

## Status: ✅ UKOŃCZONE (2026-06-23) — wariant z getManagedObjectData()

> Zaimplementowane (wariant odporny na rozjazd): `removeDevice()` buduje listę interfejsów
> z `deviceObj->getManagedObjectData().keys()` (źródło prawdy, zawiera Device + DeviceSession)
> + standardowe `Properties`/`Introspectable`, pobrane przed `delete deviceObj`. Build + clang-tidy
> bez błędów; `test_e2e_device_lifecycle` 100% passed (proxy nadal usuwa urządzenia). Dedykowany
> test kontraktu D-Bus (InterfacesRemoved zawiera DeviceSession) odłożony do TASK-008.

## Problem

Obiekt `OathDeviceObject` udostępnia na jednej ścieżce D-Bus dwa interfejsy: `pl.jkolo.yubikey.oath.Device` oraz `pl.jkolo.yubikey.oath.DeviceSession`. Przy dodawaniu urządzenia sygnał `InterfacesAdded` ogłasza OBA te interfejsy, bo budowany jest z `OathDeviceObject::getManagedObjectData()`:

```cpp
// oath_device_object.cpp — getManagedObjectData()
result.insert(QLatin1String(DEVICE_INTERFACE), deviceProps);        // pl.jkolo.yubikey.oath.Device
// ...
result.insert(QLatin1String(DEVICE_SESSION_INTERFACE), sessionProps); // pl.jkolo.yubikey.oath.DeviceSession
```

Natomiast przy usuwaniu urządzenia `OathManagerObject::removeDevice()` buduje listę interfejsów na sztywno i NIGDY nie dodaje `pl.jkolo.yubikey.oath.DeviceSession`:

```cpp
// oath_manager_object.cpp — removeDevice()
QStringList interfaces;
interfaces << QString::fromLatin1("pl.jkolo.yubikey.oath.Device");
interfaces << QString::fromLatin1("org.freedesktop.DBus.Properties");
interfaces << QString::fromLatin1("org.freedesktop.DBus.Introspectable");
// ... brak pl.jkolo.yubikey.oath.DeviceSession ...
Q_EMIT InterfacesRemoved(dbusPath, interfaces);
```

### Dlaczego to jest problem

Specyfikacja freedesktop `org.freedesktop.DBus.ObjectManager` wymaga, by sygnał `InterfacesRemoved` wyliczał WSZYSTKIE interfejsy, które wcześniej zostały ogłoszone przez `InterfacesAdded`. Tu mamy asymetrię: dodanie ogłasza `Device` + `DeviceSession`, a usunięcie tylko `Device` (+ standardowe `Properties`/`Introspectable`). Zgodny ze specyfikacją zewnętrzny klient (narzędzie do introspekcji/monitoringu śledzące przynależność interfejsów) zachowa wówczas „widmowy" interfejs `DeviceSession` dla usuniętego/zapomnianego urządzenia — wyciek nieaktualnego stanu.

Wbudowany `OathManagerProxy` jest na to odporny, bo usunięcie wiąże tylko z interfejsem `Device`:

```cpp
// oath_manager_proxy.cpp — onInterfacesRemoved()
if (interfaces.contains(QLatin1String(DEVICE_INTERFACE))) {
    removeDeviceProxy(path);
}
```

Ta odporność maskuje defekt — żadna dostarczana funkcjonalność się nie psuje, stąd niski priorytet. Problem dotyczy wyłącznie poprawności kontraktu D-Bus wobec klientów trzecich.

## Lokalizacja

- `src/daemon/dbus/oath_manager_object.cpp` — `OathManagerObject::removeDevice()` (na sztywno zbudowana lista `interfaces`, emisja `Q_EMIT InterfacesRemoved(dbusPath, interfaces)`).
- `src/daemon/dbus/oath_device_object.cpp` — `OathDeviceObject::getManagedObjectData()` (źródło prawdy o ogłaszanych interfejsach: `DEVICE_INTERFACE` + `DEVICE_SESSION_INTERFACE`).
- `src/shared/dbus/oath_manager_proxy.cpp` — `OathManagerProxy::onInterfacesRemoved()` (wbudowany konsument; reaguje tylko na `DEVICE_INTERFACE`).

## Proponowane rozwiązanie

Najprostszy wariant — dodać brakujący interfejs do listy w `removeDevice()`, tak by zestaw był symetryczny względem `InterfacesAdded`:

```cpp
QStringList interfaces;
interfaces << QString::fromLatin1("pl.jkolo.yubikey.oath.Device");
interfaces << QString::fromLatin1("pl.jkolo.yubikey.oath.DeviceSession");
interfaces << QString::fromLatin1("org.freedesktop.DBus.Properties");
interfaces << QString::fromLatin1("org.freedesktop.DBus.Introspectable");
```

Wariant odporny na rozjazd w przyszłości — budować listę bezpośrednio z `getManagedObjectData().keys()` (jedyne źródło prawdy o ogłoszonych interfejsach aplikacyjnych) i dołożyć standardowe interfejsy `Properties`/`Introspectable`:

```cpp
QStringList interfaces = deviceObj->getManagedObjectData().keys();
interfaces << QString::fromLatin1("org.freedesktop.DBus.Properties");
interfaces << QString::fromLatin1("org.freedesktop.DBus.Introspectable");
```

Uwaga: `getManagedObjectData()` zwraca tylko interfejsy aplikacyjne (`Device`, `DeviceSession`) — standardowe interfejsy D-Bus trzeba dołożyć ręcznie w obu wariantach. Listę interfejsów trzeba pobrać przed `delete deviceObj` (w obecnym kodzie obiekt jest usuwany przed emisją sygnału). Wariant z `getManagedObjectData().keys()` jest preferowany, bo eliminuje ryzyko ponownego rozjazdu przy dodaniu kolejnego interfejsu do urządzenia.

## Acceptance Criteria

- [ ] `OathManagerObject::removeDevice()` emituje `InterfacesRemoved` z interfejsem `pl.jkolo.yubikey.oath.DeviceSession` na liście.
- [ ] Zestaw interfejsów aplikacyjnych w `InterfacesRemoved` jest identyczny z tym ogłaszanym w `InterfacesAdded` (oba z `getManagedObjectData()`).
- [ ] Lista interfejsów jest pobierana przed `delete deviceObj` (brak użycia po zwolnieniu).
- [ ] Wbudowany `OathManagerProxy` nadal poprawnie usuwa proxy urządzenia (brak regresji w `onInterfacesRemoved()`).
- [ ] `clang-tidy` przechodzi bez błędów; build CMake przechodzi.

## Effort: S (< 2h)

## Powiązane pliki

- `src/daemon/dbus/oath_manager_object.cpp`
- `src/daemon/dbus/oath_device_object.cpp`
- `src/shared/dbus/oath_manager_proxy.cpp`
- `proposal.relation_to_existing`: none — defekt samodzielny, niezwiązany z innymi zadaniami backlogu.
