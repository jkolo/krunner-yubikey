# TASK-034: Nie loguj treści kodu OTP przy niezgodności weryfikacji schowka

## Priorytet: ŚREDNI

## Status: ✅ UKOŃCZONE (2026-06-23)

> Zaimplementowane: gałąź mismatch w `copyToClipboard()` loguje tylko długości
> (`text.length()`/`clipboardContent.length()`), nie treść. `clearClipboard()` loguje
> wyłącznie wynik porównania (`bool matches`), bez `currentContent`/`m_lastCopiedText`.
> Build + clang-tidy bez błędów.

## Problem

`ClipboardManager::copyToClipboard()` po zapisaniu danych do schowka czyta jego
zawartość z powrotem i porównuje z oryginałem. Gdy odczyt się nie zgadza, świeżo
wygenerowany kod TOTP/HOTP (`text`) trafia do logu na poziomie ostrzeżenia:

```cpp
// src/daemon/clipboard/clipboard_manager.cpp — copyToClipboard()
if (clipboardContent == text) {
    qCDebug(OathDaemonLog) << "ClipboardManager: Text copied successfully ... VERIFIED in clipboard";
} else {
    qCWarning(OathDaemonLog) << "ClipboardManager: MISMATCH!"
                                 << "Expected:" << text          // <-- pełny kod OTP
                                 << "Got:" << clipboardContent;  // <-- treść schowka
}
```

`OathDaemonLog` jest zadeklarowany z domyślnym poziomem `QtWarningMsg`
(`src/daemon/logging_categories.cpp`, `Q_LOGGING_CATEGORY(OathDaemonLog, ..., QtWarningMsg)`),
więc `qCWarning` jest **włączone domyślnie w produkcji** — nie trzeba żadnej reguły
debugowania. Gałąź mismatch jest realnie osiągalna na Wayland, gdy odczyt
`KSystemClipboard` ściga się z zapisem (read-back race).

Skutek: aktualny kod OTP zapisywany jest do journald/logów systemowych na poziomie
warning podczas normalnej pracy. Każdy, kto ma dostęp do odczytu journala, może
odzyskać niedawno skopiowany kod. To narusza dyscyplinę obsługi sekretów ustaloną
w TASK-005 ("żadne kody TOTP nie są logowane").

Dodatkowo `clearClipboard()` loguje treść schowka i ostatnio kopiowany tekst przez
`qCDebug` (linie z `currentContent` oraz `m_lastCopiedText`). Te wpisy są domyślnie
wygłuszone przez `QtWarningMsg`, więc są bezpieczne domyślnie, ale wyciekają sekret,
gdy ktoś włączy debug — warto je obniżyć/usunąć dla defense-in-depth.

Uwaga: `qCDebug` w samym `copyToClipboard()` loguje już tylko `text.length()`, nie
treść — jest poprawne i nie wymaga zmian.

## Lokalizacja

- `src/daemon/clipboard/clipboard_manager.cpp` — `ClipboardManager::copyToClipboard()`,
  gałąź `else` (`qCWarning` z `"Expected:" << text << "Got:" << clipboardContent`).
- `src/daemon/clipboard/clipboard_manager.cpp` — `ClipboardManager::clearClipboard()`,
  trzy linie `qCDebug` logujące `currentContent` oraz `m_lastCopiedText`.
- `src/daemon/logging_categories.cpp` — `Q_LOGGING_CATEGORY(OathDaemonLog, ..., QtWarningMsg)`
  (kontekst: dlaczego warning jest aktywny w produkcji).

## Proponowane rozwiązanie

Loguj wyłącznie długości, nigdy treści. W gałęzi mismatch:

```cpp
} else {
    qCWarning(OathDaemonLog) << "ClipboardManager: clipboard verification mismatch"
                                 << "(length expected" << text.length()
                                 << "got" << clipboardContent.length() << ")";
}
```

W `clearClipboard()` zastąp logowanie treści logowaniem samego rezultatu
porównania (bool), bez wartości `currentContent`/`m_lastCopiedText`:

```cpp
const bool matches = (currentContent == m_lastCopiedText);
qCDebug(OathDaemonLog) << "ClipboardManager: clearClipboard() - content matches our last copy:" << matches;
```

Pozostałe `qCDebug` logujące tylko `text.length()` zostają bez zmian.

## Acceptance Criteria

- [ ] Gałąź mismatch w `copyToClipboard()` nie loguje już `text` ani `clipboardContent` — tylko ich długości.
- [ ] `clearClipboard()` nie loguje treści `currentContent` ani `m_lastCopiedText` (co najwyżej bool wyniku porównania).
- [ ] `grep -rn "<< text" src/daemon/clipboard/` oraz `grep -rn "currentContent\|m_lastCopiedText" src/daemon/clipboard/clipboard_manager.cpp` nie pokazują logowania treści sekretu.
- [ ] Żaden kod OTP nie pojawia się w journald przy wymuszonym mismatchu schowka (weryfikacja: `journalctl --user-unit=app-pl.jkolo.yubikey.oath.daemon.service` po skopiowaniu kodu).
- [ ] Projekt kompiluje się (`cmake --build build-clang-debug`) i clang-tidy przechodzi bez błędów.

## Effort: S (< 2h)

## Powiązane pliki

- `src/daemon/clipboard/clipboard_manager.cpp`, `clipboard_manager.h`
- `src/daemon/logging_categories.cpp`
- `src/daemon/utils/secure_logging.h` (istniejące narzędzie maskowania — wzorzec dyscypliny logowania sekretów)
- TASK-005 (`005-audit-production-logging.md`, status DONE): audyt logowania produkcyjnego.
  Jego zakres plików obejmował `oath/`, `services/`, `storage/`, `dbus/`, ale **nie**
  `src/daemon/clipboard/`. To zadanie to **nowy, wciąż obecny defekt** w katalogu
  pominiętym przez TASK-005 — nie regresja naprawionej już pracy.
