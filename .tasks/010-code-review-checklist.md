# TASK-010: Ustanowienie Code Review Checklist

## Priorytet: NISKI (proces)

## Status: DONE (checklist exists in CLAUDE.md Code Style section + this task file serves as reference)

## Cel

Stworzyć formalny checklist do code review, który zapewni:
- Spójność kodu
- Bezpieczeństwo
- Testowalność
- Zgodność z wzorcami projektu

## Proponowany Checklist

### 1. Bezpieczeństwo

- [ ] Wrażliwe dane nie są logowane (kody, hasła, secrets)
- [ ] Używa SecureMemory::SecureString dla haseł
- [ ] Input validation dla danych z zewnątrz (D-Bus, user input)
- [ ] Brak SQL injection (parametrized queries)
- [ ] Proper error handling (nie ujawnia internal state)

### 2. Kod C++

- [ ] [[nodiscard]] na metodach zwracających Result<T>
- [ ] const correctness
- [ ] Smart pointers (brak raw new/delete)
- [ ] QStringLiteral dla literałów
- [ ] Brak magic numbers (lub uzasadnione)
- [ ] clang-tidy bez błędów

### 3. Qt/KDE

- [ ] i18n() dla user-facing strings (nie tr())
- [ ] Proper signal/slot connections (Qt::QueuedConnection gdzie potrzebne)
- [ ] Memory ownership clear (parent/child relationships)
- [ ] Logging z odpowiednią kategorią

### 4. Architektura

- [ ] Single Responsibility Principle
- [ ] Dependency Injection (nie hardcoded dependencies)
- [ ] Testable design (można mockować dependencies)
- [ ] Zgodność z istniejącymi wzorcami (Result<T>, AsyncResult<T>)

### 5. Testy

- [ ] Nowy kod ma testy
- [ ] Edge cases pokryte
- [ ] Testy nie są flaky
- [ ] Mocking gdzie appropriate

### 6. Dokumentacja

- [ ] Publiczne API udokumentowane
- [ ] CLAUDE.md zaktualizowany jeśli zmiana architektury
- [ ] Komentarze dla skomplikowanej logiki

### 7. D-Bus

- [ ] Interface XML aktualne
- [ ] Backward compatibility (lub documented breaking change)
- [ ] Async gdzie appropriate (NoReply + signals)
- [ ] Error propagation przez D-Bus

## Implementacja

### Opcja A: GitHub PR Template

Stworzyć `.github/PULL_REQUEST_TEMPLATE.md`:

```markdown
## Description
[Describe changes]

## Type of Change
- [ ] Bug fix
- [ ] New feature
- [ ] Refactoring
- [ ] Documentation

## Checklist
- [ ] Security: No sensitive data logged
- [ ] Code: clang-tidy passes
- [ ] Tests: New tests added
- [ ] Docs: CLAUDE.md updated if needed
```

### Opcja B: Pre-commit hooks

```yaml
# .pre-commit-config.yaml
repos:
  - repo: local
    hooks:
      - id: clang-tidy
        name: clang-tidy
        entry: clang-tidy
        language: system
        files: \.(cpp|h)$
```

### Opcja C: CI/CD checks

Rozszerzyć `.gitlab-ci.yml` lub GitHub Actions o automatyczne sprawdzenia.

## Acceptance Criteria

- [ ] Checklist udokumentowany
- [ ] Zespół przeszkolony
- [ ] Opcjonalnie: automatyzacja (pre-commit, CI)

## Notatki

To jest zadanie procesowe, nie kodowe. Może być zaimplementowane stopniowo podczas normalnej pracy.
