# TASK-043: Async AddCredential przez proxy zamiast inline QDBusInterface w run()

## Priorytet: NISKI

## Status: ✅ UKOŃCZONE (2026-06-23) — Opcja A

> Zaimplementowane (Opcja A): nowa `OathDeviceProxy::addCredentialAsync(...)` — fire-and-forget
> `asyncCall` na zbuforowanym, już zintrospekowanym `m_interface`. `OathRunner::run()` (gałąź
> `add-oath-to-`) zastąpiono inline `QDBusInterface` pojedynczym wywołaniem proxy; `targetDevice`
> zmienione na non-const (bez `const_cast`). Literały D-Bus znikły z `oathrunner.cpp` (grep=0),
> semantyka fire-and-forget zachowana, istniejące synchroniczne `addCredential()` nietknięte.
> Build krunner + shared + clang-tidy bez błędów.

## Problem

Obsługa matcha `add-oath-to-` w `OathRunner::run()` buduje surowy `QDBusInterface`
inline, z zahardkodowanymi literałami nazwy usługi i interfejsu, zamiast korzystać
z warstwy proxy używanej w całym pozostałym kodzie runnera:

```cpp
// src/krunner/oathrunner.cpp — OathRunner::run(), gałąź "add-oath-to-"
QDBusInterface interface(
    QStringLiteral("pl.jkolo.yubikey.oath.daemon"),   // duplikat literału
    targetDevice->objectPath(),
    QStringLiteral("pl.jkolo.yubikey.oath.Device"),    // duplikat literału
    QDBusConnection::sessionBus()
);

// Fire-and-forget async call - don't wait for response
interface.asyncCall(
    QStringLiteral("AddCredential"),
    QString(), QString(), QString(), QString(),
    0, 0, 0, false
);
```

Dwa problemy, oba drobne (stąd priorytet NISKI):

1. **Duplikacja literałów nazw D-Bus.** `targetDevice` to `OathDeviceProxy`, który
   ma już własne stałe `SERVICE_NAME` / `INTERFACE_NAME` (`oath_device_proxy.h`,
   `pl.jkolo.yubikey.oath.daemon` / `pl.jkolo.yubikey.oath.Device`). Inline literały
   muszą być utrzymywane ręcznie w synchronizacji z proxy.

2. **Blokujące introspekcji przy każdej aktywacji.** Konstrukcja świeżego
   `QDBusInterface` wykonuje synchroniczne zdalne `Introspect` na wątku aktywacji
   KRunnera przy pierwszym użyciu metadanych interfejsu. Dzieje się to przy każdym
   wywołaniu `run()` (obiekt jest tworzony lokalnie i niszczony po wyjściu z metody),
   częściowo niwecząc intencję "fire-and-forget, KRunner może się natychmiast zamknąć".
   Proxy `OathDeviceProxy` trzyma natomiast zbuforowany `m_interface`, którego
   introspekcja zaszła raz, przy wykrywaniu urządzenia (poza ścieżką aktywacji).

To narusza architektoniczny invariant projektu: całe I/O do daemona przechodzi przez
obiekty proxy (`OathDeviceProxy` / `OathCredentialProxy` / `OathManagerProxy`), nie
przez doraźnie konstruowane `QDBusInterface`.

## ⚠️ Ważne ograniczenie (NIE regresja)

Istniejąca metoda `OathDeviceProxy::addCredential()` jest **SYNCHRONICZNA** —
wewnętrznie woła `m_interface->call(...)` (`oath_device_proxy.cpp`,
`AddCredentialResult OathDeviceProxy::addCredential(...)`). Routowanie matcha
`add-oath-to-` przez nią **zablokowałoby wątek aktywacji KRunnera na cały czas
trwania interaktywnego dialogu Add-Credential w daemonie** — co byłoby regresją.
Semantyka fire-and-forget (`asyncCall`) MUSI zostać zachowana.

## Lokalizacja

- `src/krunner/oathrunner.cpp` — `OathRunner::run()`, gałąź `match.id().startsWith("add-oath-to-")`
  (inline `QDBusInterface` + `asyncCall("AddCredential", ...)`).
- `src/shared/dbus/oath_device_proxy.h` / `oath_device_proxy.cpp` — `OathDeviceProxy`;
  istniejące synchroniczne `OathDeviceProxy::addCredential()`, prywatne stałe
  `SERVICE_NAME` / `INTERFACE_NAME`, zbuforowany `m_interface`.

## Proponowane rozwiązanie

**Opcja A (zalecana): nowy ASYNCHRONICZNY wrapper na proxy.**

Dodać do `OathDeviceProxy` nową metodę (np. `addCredentialAsync(...)`) z tą samą
listą parametrów co `addCredential()`, która woła `asyncCall` na zbuforowanym
`m_interface` zamiast `call`:

```cpp
// oath_device_proxy.cpp — NOWA metoda (NIE modyfikuj istniejącej addCredential())
void OathDeviceProxy::addCredentialAsync(const QString &name,
                                         const QString &secret,
                                         const QString &type,
                                         const QString &algorithm,
                                         int digits, int period, int counter,
                                         bool requireTouch)
{
    if (!m_interface || !m_interface->isValid()) {
        qCWarning(OathDeviceProxyLog) << "Cannot add credential async: D-Bus interface invalid";
        return;
    }
    // Fire-and-forget — reużywa zbuforowanego (już zintrospekowanego) m_interface
    m_interface->asyncCall(QStringLiteral("AddCredential"),
                           name, secret, type, algorithm,
                           digits, period, counter, requireTouch);
}
```

W `OathRunner::run()` zastąpić cały inline blok pojedynczym wywołaniem:

```cpp
const_cast<OathDeviceProxy*>(targetDevice)->addCredentialAsync(
    QString(), QString(), QString(), QString(), 0, 0, 0, false);
```

(lub uczynić `targetDevice` non-const podczas wyszukiwania, by uniknąć `const_cast`).

Korzyści: znikają oba zduplikowane literały, reużywany jest zbuforowany interfejs
(brak introspekcji na ścieżce aktywacji), zachowana semantyka fire-and-forget.

**Opcja B (mniejszy zakres, gorsza): zamiana literałów na stałe.**

Podmienić tylko dwa literały na `OathDeviceProxy::SERVICE_NAME` /
`INTERFACE_NAME`. **Uwaga:** te stałe są obecnie `private static constexpr` —
trzeba by je wyeksponować (np. `public`), a inline `QDBusInterface` (i jego
introspekcja przy każdej aktywacji) pozostaje. To usuwa tylko duplikację literałów,
nie problem introspekcji ani naruszenie warstwy proxy. Dlatego Opcja A jest
preferowana.

## Acceptance Criteria

- [ ] `OathRunner::run()` nie konstruuje już doraźnego `QDBusInterface` dla
      `AddCredential` w gałęzi `add-oath-to-`.
- [ ] Wywołanie `AddCredential` pozostaje **asynchroniczne** (fire-and-forget,
      `asyncCall`/NoReply) — wątek aktywacji KRunnera nie blokuje się na czas
      dialogu daemona.
- [ ] Nie wywołano istniejącej synchronicznej metody `OathDeviceProxy::addCredential()`
      z `run()` (zachowanie nie-blokujące).
- [ ] Literały `"pl.jkolo.yubikey.oath.daemon"` i `"pl.jkolo.yubikey.oath.Device"`
      nie występują już inline w `oathrunner.cpp` (przy Opcji A — wyeliminowane,
      bo używany jest zbuforowany `m_interface`).
- [ ] Funkcjonalnie bez zmian: wybranie "Add OATH to {Device}" w KRunner nadal
      uruchamia interaktywny dialog AddCredential w daemonie.
- [ ] Build przechodzi (CMake + clang-tidy bez błędów); istniejące testy zielone.

## Effort: S (< 2h)

## Powiązane pliki

- `src/krunner/oathrunner.cpp` (`OathRunner::run()`)
- `src/shared/dbus/oath_device_proxy.{h,cpp}` (`OathDeviceProxy`)
- `.tasks/020-dbus-asynccall-error-handling.md` — ZAMKNIĘTE (false positive).
  Potwierdza fakt, że `addCredential()` jest synchroniczne i wołane z kontekstu
  akcji użytkownika w `run()` (jego punkt 4), ale **nie rozwiązuje** tego
  architektonicznego znaleziska — to osobny, sąsiadujący problem, nie duplikat.
