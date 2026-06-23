# TASK-004: Dokończenie async workflow dla clipboard/type

## Priorytet: ŚREDNI

## Status: ✅ UKOŃCZONE

### Wynik:
- **TODO komentarze:** Usunięte z oath_credential_object.cpp
- **Async workflow:** Zaimplementowany używając generateCodeAsync() + executeCopyOnly()/executeTypeOnly()
- **Nowe metody:** OathActionCoordinator::executeCopyOnly(), executeTypeOnly()
- **Testy:** 33/33 passed

## Problem

W kodzie znajdują się TODO komentarze wskazujące na niekompletną implementację async workflow:

1. `oath_credential_object.cpp:201` - "TODO: Implement full async workflow with clipboard signals"
2. `oath_credential_object.cpp:215` - "TODO: Implement full async workflow with type signals"

## Rozwiązanie

### Architektura
```
OathCredentialObject::CopyToClipboard()
  → generateCodeAsync()                    [CredentialService - async w worker thread]
  → codeGenerated signal                   [one-shot connection]
  → executeCopyOnly()                      [OathActionCoordinator → ActionExecutor]
  → ClipboardCopied signal                 [D-Bus]
```

### Zmiany w plikach

1. **oath_action_coordinator.h/cpp**
   - Dodano: `executeCopyOnly(code, credentialName)` - kopiuje gotowy kod do clipboard
   - Dodano: `executeTypeOnly(code, credentialName)` - typuje gotowy kod

2. **oath_service.h**
   - Dodano: `getActionCoordinator()` getter

3. **oath_credential_object.cpp**
   - Przepisano `CopyToClipboard()` na async workflow
   - Przepisano `TypeCode()` na async workflow z fallback do clipboard
   - Usunięto TODO komentarze

### Workflow

**CopyToClipboard():**
1. Wywołuje `generateCodeAsync()` - generuje kod w background thread
2. Nasłuchuje na `codeGenerated` signal (one-shot connection)
3. Po otrzymaniu kodu wywołuje `executeCopyOnly()`
4. Emituje `ClipboardCopied` D-Bus signal

**TypeCode(fallbackToCopy):**
1. Wywołuje `generateCodeAsync()` - generuje kod w background thread
2. Nasłuchuje na `codeGenerated` signal (one-shot connection)
3. Po otrzymaniu kodu wywołuje `executeTypeOnly()`
4. Jeśli typing failed i fallback=true, wywołuje `executeCopyOnly()`
5. Emituje `CodeTyped` D-Bus signal

## Tasks

- [x] Przeanalizować obecną implementację w `oath_credential_object.cpp`
- [x] Dodać helper metody do OathActionCoordinator (executeCopyOnly, executeTypeOnly)
- [x] Dodać getter getActionCoordinator() do OathService
- [x] Zaimplementować pełny async workflow w CopyToClipboard()
- [x] Zaimplementować pełny async workflow w TypeCode()
- [x] Testy przechodzą (33/33)

## Acceptance Criteria

- [x] TODO komentarze usunięte
- [x] Async workflow zaimplementowany (nie blokuje D-Bus)
- [x] Sygnały D-Bus emitowane po operacji (ClipboardCopied, CodeTyped)
- [x] Obsługa błędów przez sygnały
- [x] Fallback w TypeCode działa
- [x] Testy przechodzą

## Uwagi

- Sygnały D-Bus (ClipboardCopied, CodeTyped) już istniały w interfejsie XML
- NotificationOrchestrator integracja odbywa się przez ActionExecutor (już zaimplementowane)
- Touch workflow jest obsługiwany w generateCodeAsync() (blocking w worker thread)
