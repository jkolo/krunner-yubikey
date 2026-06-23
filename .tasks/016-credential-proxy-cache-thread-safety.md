# TASK-016: Thread safety - mutable cache w OathCredentialProxy

## Priorytet: ŚREDNI

## Status: DONE

## Problem

Plik `src/shared/dbus/oath_credential_proxy.h` (prawdopodobnie):

```cpp
mutable QString m_cachedCode;      // Modyfikowany w const metodach
mutable qint64 m_cachedValidUntil; // Modyfikowany w const metodach
```

Jeśli `OathCredentialProxy` jest używany z wielu wątków (np. KRunner match thread + D-Bus signal thread), mutable cache bez synchronizacji jest data race (UB w C++).

### Scenariusz:

1. D-Bus signal thread: `codeGenerated` → zapisuje `m_cachedCode`
2. KRunner match thread: `code()` → czyta `m_cachedCode`
3. Jednoczesny read+write na `QString` = undefined behavior

## Lokalizacja

- `src/shared/dbus/oath_credential_proxy.h`
- `src/shared/dbus/oath_credential_proxy.cpp` (jeśli istnieje)

## Proponowane rozwiązanie

### Opcja A: QMutex

```cpp
mutable QMutex m_cacheMutex;
mutable QString m_cachedCode;

QString code() const {
    QMutexLocker lock(&m_cacheMutex);
    return m_cachedCode;
}
```

### Opcja B: Atomic-like z QReadWriteLock

```cpp
mutable QReadWriteLock m_cacheLock;
// Write: m_cacheLock.lockForWrite()
// Read: m_cacheLock.lockForRead()
```

### Opcja C: Usunąć mutable cache

Jeśli cache nie jest konieczny (D-Bus call jest wystarczająco szybki), usunąć mutable fields i zawsze pobierać z D-Bus.

## Acceptance Criteria

- [ ] Brak data race na cached fields (potwierdzone TSAN)
- [ ] Performance bez regresji (jeśli cache zachowany)
- [ ] Istniejące testy przechodzą

## Effort: S (2h)
