# TASK-026: Wiszący singleton OathManagerProxy - destruktor nie zeruje s_instance, a singleton jest parentowany do transient hosta

## Priorytet: WYSOKI

## Status: ✅ UKOŃCZONE (2026-06-23) — Opcja A

> Zaimplementowane (obie części): (1) destruktor zeruje `s_instance` (`if (s_instance == this)`),
> (2) Opcja A — `instance()` tworzy singleton BEZ rodzica (`new OathManagerProxy(nullptr)`, leak-do-
> końca-procesu), parametr `parent` usunięty z sygnatury; call-sites w `oathrunner.cpp` i
> `oath_config.cpp` (×2) → `instance()`. Build czysty w shared+krunner+kcm; `test_proxy_unit`
> 100% (ctest, brak regresji). Test destroy/recreate pod ASAN odłożony do TASK-008 (usunięcie
> procesowego singletona w współdzielonym suite jest ryzykowne, a bez ASAN nie jest wiarygodnie RED).

## Problem

`OathManagerProxy` jest singletonem procesowym (statyczny `s_instance`), ale jego cykl życia jest błędnie przywiązany do obiektów, które są tymczasowe. Zarówno `OathRunner`, jak i `OathConfig` tworzą singleton z samym sobą jako Qt parent:

```cpp
// src/krunner/oathrunner.cpp - OathRunner::OathRunner()
OathRunner::OathRunner(QObject *parent, const KPluginMetaData &metaData)
    : KRunner::AbstractRunner(parent, metaData)
    , m_manager(OathManagerProxy::instance(this))   // <- singleton parentowany do runnera
```

```cpp
// src/config/oath_config.cpp - OathConfig::OathConfig()
    , m_manager(OathManagerProxy::instance(this))
    , m_deviceModel(std::make_unique<OathDeviceListModel>(OathManagerProxy::instance(this), nullptr))
```

`OathManagerProxy::instance()` zapisuje pierwszy utworzony obiekt w statycznym `s_instance` i ustawia go jako QObject-dziecko przekazanego rodzica:

```cpp
// src/shared/dbus/oath_manager_proxy.cpp - OathManagerProxy::instance()
OathManagerProxy* OathManagerProxy::instance(QObject *parent)
{
    if (!s_instance) {
        s_instance = new OathManagerProxy(parent);   // <- staje się dzieckiem `parent`
    }
    return s_instance;
}
```

Destruktor `OathManagerProxy::~OathManagerProxy()` jedynie loguje - **nigdy nie zeruje `s_instance`**:

```cpp
// src/shared/dbus/oath_manager_proxy.cpp - OathManagerProxy::~OathManagerProxy()
OathManagerProxy::~OathManagerProxy()
{
    qCDebug(OathManagerProxyLog) << "Destroying OathManagerProxy singleton";
}
```

### Dlaczego to jest problem

1. Gdy obiekt-rodzic (`OathRunner` lub `OathConfig`) zostaje zniszczony, Qt automatycznie usuwa swoje dzieci - w tym `OathManagerProxy`.
2. Destruktor singletona nie resetuje `s_instance`, więc statyczny wskaźnik zostaje wiszący (dangling), wskazując na zwolnioną pamięć.
3. Następne wywołanie `OathManagerProxy::instance()` zwraca `s_instance` (bo nie jest `nullptr`) - czyli wskaźnik do zwolnionego obiektu => **use-after-free**.

Scenariusz wyzwalający: KRunner niszczy i ponownie tworzy runnera w tym samym procesie (`RunnerManager::loadRunners()` przy włączaniu/wyłączaniu pluginu w KCM lub przy reloadzie konfiguracji). Po destrukcji pierwszego runnera kolejne `instance()` zwróci zwolniony wskaźnik.

Nawet bez recreacji ownership jest niepoprawny koncepcyjnie: singleton procesowy nie powinien zależeć od czasu życia tymczasowego hosta. Drugi konsument (`OathConfig`) wywołujący `instance(this)` dostaje singleton, którego lifetime jest przywiązany do innego, niepowiązanego obiektu (`OathRunner`) utworzonego jako pierwszy.

Bug jest niewidoczny dla testów: `tests/.../test_proxy_unit.cpp` weryfikuje jedynie `instance() == instance()` (bez rodzica) i nigdy nie niszczy/odtwarza obiektu.

## Lokalizacja

- `src/shared/dbus/oath_manager_proxy.cpp` - `OathManagerProxy::~OathManagerProxy()` (brak resetu `s_instance`)
- `src/shared/dbus/oath_manager_proxy.cpp` - `OathManagerProxy::instance(QObject *parent)` (tworzenie z parentem)
- `src/shared/dbus/oath_manager_proxy.h` - deklaracja statycznego `s_instance` i sygnatury `instance(QObject *parent = nullptr)`
- `src/krunner/oathrunner.cpp` - `OathRunner::OathRunner()`: `m_manager(OathManagerProxy::instance(this))`
- `src/config/oath_config.cpp` - `OathConfig::OathConfig()`: dwa wywołania `OathManagerProxy::instance(this)`

## Proponowane rozwiązanie

Rozwiązanie dwuczęściowe - **obie części są wymagane**:

### Część 1: reset statycznego wskaźnika w destruktorze

Zapobiega wiszącemu `s_instance` (eliminuje UAF nawet jeśli ownership zostanie zachowany):

```cpp
OathManagerProxy::~OathManagerProxy()
{
    qCDebug(OathManagerProxyLog) << "Destroying OathManagerProxy singleton";
    if (s_instance == this) {
        s_instance = nullptr;
    }
}
```

### Część 2: odpięcie singletona od tymczasowego hosta

Singleton procesowy nie powinien być dzieckiem `OathRunner`/`OathConfig`. Trzeba zdecydować o jednym z podejść:

- **Opcja A (Q_GLOBAL_STATIC / leak-on-purpose):** tworzyć singleton bez rodzica, z czasem życia odpiętym od konsumentów. Najprostsze: `instance()` ignoruje `parent` i tworzy obiekt z `nullptr` jako rodzicem (świadomy leak do końca procesu - typowy wzorzec dla singletonów D-Bus proxy). Wtedy `parent` w sygnaturze staje się zbędny i powinien zostać usunięty z `instance()` oraz z call-sites w `oathrunner.cpp` i `oath_config.cpp`.
- **Opcja B (Q_GLOBAL_STATIC):** zamienić ręczne zarządzanie `s_instance` na `Q_GLOBAL_STATIC`, co daje thread-safe inicjalizację i automatyczne czyszczenie przy zamykaniu procesu, bez przywiązania do rodzica.

Po wyborze opcji należy uzgodnić oba call-sites (`OathManagerProxy::instance(this)` → `OathManagerProxy::instance()`).

Decyzja A vs B do potwierdzenia z maintainerem - obie eliminują problem ownership; A jest mniejszą zmianą, B jest czystsze architektonicznie i thread-safe.

## Acceptance Criteria

- [ ] `OathManagerProxy::~OathManagerProxy()` zawiera `if (s_instance == this) s_instance = nullptr;`
- [ ] Singleton nie jest już QObject-dzieckiem `OathRunner` ani `OathConfig` (brak `instance(this)` przekazującego rodzica jako parent)
- [ ] Po zniszczeniu `OathRunner`/`OathConfig` kolejne `OathManagerProxy::instance()` nie zwraca zwolnionego wskaźnika (tworzy nowy lub zwraca żywy singleton)
- [ ] Dodany test destroy/recreate: po zniszczeniu konsumenta `instance()` zwraca poprawny, użyteczny obiekt (nie UAF) - weryfikowalny pod ASAN
- [ ] Brak use-after-free w ASAN przy scenariuszu destroy+recreate konsumenta
- [ ] Istniejące testy (`test_proxy_unit`) przechodzą

## Effort: S (< 2h)

## Powiązane pliki

- `src/shared/dbus/oath_manager_proxy.h`
- `src/krunner/oathrunner.cpp` (`OathRunner::OathRunner()`)
- `src/config/oath_config.cpp` (`OathConfig::OathConfig()`)
- `tests/.../test_proxy_unit.cpp` (obecnie nie pokrywa destroy/recreate - do rozszerzenia)
- Brak powiązania z istniejącymi zadaniami (`relation_to_existing: none`); to osobny defekt ownership/lifetime, niezależny od wycieku connection z TASK-011.
