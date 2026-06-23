# TASK-009: Przegląd i aktualizacja dokumentacji

## Priorytet: NISKI

## Status: DONE

## Problem

Dokumentacja wymaga przeglądu pod kątem:
1. Aktualności (v2.0.0+ zmiany)
2. Spójności między CLAUDE.md a rzeczywistym kodem
3. Brakujących sekcji

## Pliki do przeglądu

1. [ ] `CLAUDE.md` - główna dokumentacja projektu
2. [ ] `README.md` - publiczna dokumentacja
3. [ ] `TEST_IMPLEMENTATION.md` - strategia testowania
4. [ ] `CHANGELOG.md` - historia zmian

## Checklist dla CLAUDE.md

### Architektura

- [ ] Diagram D-Bus hierarchy aktualny
- [ ] Rozmiary plików (LOC) aktualne po refaktoryzacji
- [ ] Nowe klasy dodane do opisów

### Przykłady kodu

- [ ] Przykłady kompilują się
- [ ] API w przykładach zgodne z aktualnym kodem
- [ ] Usunięte deprecated API

### Sekcje do rozważenia

1. **Troubleshooting** - częste problemy i rozwiązania
2. **Performance tuning** - beyond PcscRateLimitMs
3. **Development setup** - jak skonfigurować środowisko
4. **Contributing** - guidelines dla kontrybutorów

## Checklist dla README.md

- [ ] Instrukcje instalacji aktualne
- [ ] Screenshots aktualne (jeśli są)
- [ ] Lista features kompletna
- [ ] Wymagania systemowe aktualne

## Sugerowane zmiany

### 1. Dodać sekcję Troubleshooting do README

```markdown
## Troubleshooting

### "Could not register D-Bus service"
Another daemon instance is running:
\```bash
pkill -9 yubikey-oath-daemon
\```

### Device not detected
Check pcscd service:
\```bash
sudo systemctl status pcscd
pcsc_scan
\```

### Slow code generation
Try adjusting rate limit in ~/.config/yubikey-oathrc:
\```ini
PcscRateLimitMs=0
\```
```

### 2. Zaktualizować LOC statistics po refaktoryzacji

Po TASK-001, TASK-002, TASK-003 zaktualizować:
- Rozmiary plików w sekcji "Code Size Analysis"
- Complexity metrics

### 3. Dodać Architecture Decision Records (ADR)

```markdown
## Architecture Decisions

### ADR-001: Template Method for Multi-Brand Support
- **Context**: YubiKey and Nitrokey have different OATH protocols
- **Decision**: Use Template Method + Factory pattern
- **Consequences**: Single OathDevice base with polymorphic sessions
```

## Acceptance Criteria

- [x] CLAUDE.md odzwierciedla aktualny stan kodu (LOC counts, removed classes, namespace conversions, enum types)
- [ ] README.md zawiera Troubleshooting (not done - low priority, README is public-facing)
- [x] Wszystkie przykłady kodu kompilują się
- [x] Deprecated API oznaczone lub usunięte (YubiKeyDBusService, YubiKeyService references removed)

## Notatki

Dokumentacja powinna być aktualizowana równolegle z refaktoryzacjami (TASK-001 do TASK-007). Nie robić jako osobne zadanie na końcu - wtedy się o tym zapomina.
