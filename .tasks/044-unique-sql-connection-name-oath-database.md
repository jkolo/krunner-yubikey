# TASK-044: Unikalna nazwa połączenia SQL per-instancja w OathDatabase

## Priorytet: NISKI

## Status: ✅ UKOŃCZONE (2026-06-23)

> Zaimplementowane: składowa `m_connectionName` (`"yubikey_devices_" + QUuid`),
> `initialize()` używa jej w `addDatabase()`, destruktor w `removeDatabase()`.
> Dodano `#include <QUuid>`. Test `testConcurrentInstances_NoConnectionCollision`
> (dwie instancje, różne pliki — destrukcja jednej nie psuje drugiej):
> `test_oath_database` 20/20 zielone, clang-tidy bez błędów.

## Problem

`OathDatabase::initialize()` rejestruje połączenie SQLite ze **stałą** nazwą `"yubikey_devices"`:

```cpp
// src/daemon/storage/oath_database.cpp — OathDatabase::initialize()
m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("yubikey_devices"));
m_db.setDatabaseName(dbPath);
```

Destruktor zdejmuje połączenie odczytując nazwę z `m_db`:

```cpp
// src/daemon/storage/oath_database.cpp — OathDatabase::~OathDatabase()
const QString connectionName = m_db.connectionName();
...
m_db = QSqlDatabase();  // zwolnienie referencji
if (!connectionName.isEmpty()) {
    QSqlDatabase::removeDatabase(connectionName);
}
```

Metoda `getDatabasePath()` jest `virtual` **właśnie po to**, by testy mogły wskazać tymczasową bazę. Ale sama nazwa połączenia nie jest sparametryzowana. W efekcie dwie współistniejące instancje `OathDatabase` kolidują ze sobą:

- drugie `addDatabase("QSQLITE", "yubikey_devices")` z tą samą nazwą wywołuje ostrzeżenie Qt „connection already exists" i **zastępuje** połączenie pierwszej instancji,
- destruktor jednej instancji wywołuje `removeDatabase("yubikey_devices")` — czyli usuwa połączenie, którego druga instancja nadal używa (jej `m_db` zostaje unieważnione).

Defekt jest **latentny**: dziś w produkcji istnieje jedna współdzielona instancja (wszyscy konsumenci w `src/` biorą `OathDatabase*` przez wskaźnik), a fixtury testowe serializują instancje (delete-before-create), więc kolizja nie jest dziś wyzwalana. Pozostaje jednak pułapką dla dowolnego przyszłego drugiego konsumenta lub nakładających się fixtur testowych — wtedy współbieżne instancje psują sobie nawzajem stan połączenia.

## Lokalizacja

- `src/daemon/storage/oath_database.cpp` — `OathDatabase::initialize()` (hardcoded `"yubikey_devices"` w `addDatabase()`)
- `src/daemon/storage/oath_database.cpp` — `OathDatabase::~OathDatabase()` (`removeDatabase(connectionName)`)
- `src/daemon/storage/oath_database.h` — klasa `OathDatabase` (brak składowej z nazwą połączenia; `m_db` deklarowane w sekcji `private`)

## Proponowane rozwiązanie

Wyprowadzić unikalną nazwę połączenia per-instancja, zapisać ją w składowej i używać tej samej nazwy w `addDatabase()` oraz `removeDatabase()`.

1. Dodać prywatną składową w `oath_database.h`:

```cpp
private:
    QSqlDatabase m_db;
    QString m_connectionName;  ///< Unikalna nazwa połączenia SQL per-instancja
```

2. W `initialize()` wygenerować unikalną nazwę (np. z `QUuid`) raz, zapisać ją i użyć w `addDatabase()`:

```cpp
m_connectionName = QStringLiteral("yubikey_devices_")
                   + QUuid::createUuid().toString(QUuid::WithoutBraces);
m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
m_db.setDatabaseName(dbPath);
```

3. W destruktorze użyć zapisanej składowej zamiast `m_db.connectionName()`:

```cpp
if (m_db.isOpen()) {
    m_db.close();
}
m_db = QSqlDatabase();  // zwolnienie referencji PRZED removeDatabase
if (!m_connectionName.isEmpty()) {
    QSqlDatabase::removeDatabase(m_connectionName);
}
```

Uwaga: `QUuid::createUuid()` wymaga `#include <QUuid>`. Wszystkie zapytania (`QSqlQuery(m_db)`) referują `m_db` bezpośrednio, więc poza `initialize()` i destruktorem żadne inne miejsce nie wymaga zmiany. Alternatywą dla `QUuid` jest atomowy licznik statyczny lub nazwa wyprowadzona ze ścieżki bazy — UUID jest najprostszy i gwarantuje unikalność.

## Acceptance Criteria

- [ ] `OathDatabase` posiada prywatną składową `m_connectionName` przechowującą nazwę połączenia.
- [ ] `initialize()` generuje unikalną nazwę połączenia per-instancja (np. `"yubikey_devices_" + QUuid`) i przekazuje ją do `QSqlDatabase::addDatabase()`.
- [ ] Destruktor wywołuje `QSqlDatabase::removeDatabase()` z zapisaną `m_connectionName`, a nie ze stałą literą ani odczytem z już-wyzerowanego `m_db`.
- [ ] Dwie współistniejące instancje `OathDatabase` (każda z własną ścieżką przez `getDatabasePath()`) działają jednocześnie bez ostrzeżenia Qt „connection already exists" i bez wzajemnego unieważniania `m_db`.
- [ ] Dodany test (lub rozszerzony `test_oath_database`) tworzy dwie instancje równolegle, wykonuje operacje na obu i potwierdza brak kolizji; zniszczenie jednej nie psuje drugiej.
- [ ] `ctest -R test_oath_database` przechodzi; clang-tidy bez błędów.

## Effort: S (< 2h)

## Powiązane pliki

- `src/daemon/storage/oath_database.cpp`, `src/daemon/storage/oath_database.h`
- `tests/` — `test_oath_database.cpp` (rozszerzenie o scenariusz współbieżnych instancji)
- `proposal.relation_to_existing`: brak (none) — odrębny, samodzielny defekt architektoniczny.
