# TASK-025: Naprawa use-after-free i wycieku pamięci przy timeoucie tworzenia/startu sesji Portal RemoteDesktop

## Priorytet: WYSOKI

## Status: ✅ UKOŃCZONE (2026-06-23) — wymaga testu na żywej sesji Wayland

> Zaimplementowane w OBU callbackach (`createSession` + start): współdzielony
> `std::shared_ptr<PortalAsyncState>` (jeden ref na stosie callera, jeden trzymany przez
> user_data callbacku) z flagą `abandoned` i `QPointer<QEventLoop>` — spóźniony callback po
> timeoucie nie dotyka zniszczonego loopa/stosu. `GCancellable` własnością stanu, anulowany na
> ścieżce timeoutu (wymusza wykonanie callbacku → zwolnienie refa, brak leaka), unref w callbacku.
> Usunięto hack `g_object_set_data`; sesja w `state->session`. Założenie same-thread (główny/D-Bus,
> glib-integrated) udokumentowane w komentarzu. Build daemona + clang-tidy bez błędów.
>
> **Weryfikacja:** wyłącznie compile + clang-tidy + przegląd (zgodnie z advisorem). Portal
> wymaga żywej sesji Wayland + interakcji — brak unit-testu (odłożone do TASK-008). To DOMYŚLNA
> ścieżka typowania na Wayland — przed poleganiem na niej należy przetestować na realnej sesji
> (timeout/odmowa zgody/restore-token). Zgłoszone na checkpoincie Tier B.

## Problem

W `PortalTextInput::createSession()` (`src/daemon/input/portal_text_input.cpp`) obie operacje
asynchroniczne libportal — tworzenie sesji i jej start — przekazują do callbacku GLib heap-owy
tuple **wskaźników na zmienne lokalne (stack)**, a operacja nigdy nie jest anulowalna
(`cancellable = nullptr`). Oczekiwanie jest ograniczone twardym 30-sekundowym timeoutem na
lokalnym `QEventLoop`.

Fragment (callback tworzenia sesji + jego pętla):

```cpp
bool sessionCreated = false;
QString errorMessage;
QEventLoop loop;

auto callback = [](GObject *source_object, GAsyncResult *result, gpointer user_data) {
    auto *data = static_cast<std::tuple<bool*, QString*, QEventLoop*>*>(user_data);
    auto &[success, error, eventLoop] = *data;
    // ...
    *success = true;            // zapis do zmiennej, która mogła już zniknąć ze stosu
    eventLoop->quit();          // wywołanie na zniszczonym QEventLoop
    delete data;
};

auto *callbackData = new std::tuple<bool*, QString*, QEventLoop*>(
    &sessionCreated, &errorMessage, &loop);

xdp_portal_create_remote_desktop_session_full(
    m_portal, devices, outputs, flags, cursor_mode, persist_mode, restore_token,
    nullptr,   // cancellable
    callback, callbackData);

QTimer::singleShot(30000, &loop, &QEventLoop::quit);  // 30s timeout
loop.exec();
```

Scenariusz awarii: gdy `xdg-desktop-portal` jest wolny lub zawieszony (pierwsze uruchomienie
i okno zgody, które użytkownik ignoruje; zacięcie kompozytora), najpierw zadziała `QTimer`.
`loop.exec()` zwraca, `createSession()` zwraca `false`, a ramka stosu (`sessionCreated`,
`errorMessage`, `loop`) jest niszczona. Operacja GLib **nie została anulowana**, więc gdy portal
w końcu odpowie, callback C dereferencuje wiszące wskaźniki — zapis przez `*success`/`*error`
oraz `eventLoop->quit()` na **zniszczonym** `QEventLoop` (use-after-free, uszkodzenie
stosu/sterty, możliwy crash daemona). Dodatkowo: na ścieżce timeoutu `callbackData` jest
zwalniany dopiero przez (spóźniony) callback — jeśli callback nigdy się nie wykona, tuple
wycieka.

Identyczny wzorzec występuje w callbacku startu sesji (`startCallback` / `startCallbackData` /
`startLoop`, z `QTimer::singleShot(30000, &startLoop, ...)`). **Oba miejsca muszą zostać
naprawione** — naprawienie tylko jednego pozostawia drugą lukę.

Jest to nowy kod z v2.5.0 (commit „feat: add portal session persistence and extract
DeviceReconnectCoordinator"), a ścieżka Portal jest domyślna na wszystkich sesjach Wayland.

## Lokalizacja

- `src/daemon/input/portal_text_input.cpp` — `PortalTextInput::createSession()`:
  - lambda `callback` (callback tworzenia sesji) + `callbackData`, pętla `loop.exec()` z
    `QTimer::singleShot(30000, &loop, &QEventLoop::quit)`.
  - lambda `startCallback` (callback startu sesji) + `startCallbackData`, pętla
    `startLoop.exec()` z `QTimer::singleShot(30000, &startLoop, &QEventLoop::quit)`.
  - wywołania `xdp_portal_create_remote_desktop_session_full(...)` oraz `xdp_session_start(...)`,
    oba z argumentem `cancellable = nullptr`.
- `src/daemon/input/portal_text_input.h` — deklaracja `bool createSession();`.

## Proponowane rozwiązanie

Dwie wady są **komplementarne, nie alternatywne** — pełna naprawa wymaga obu elementów:

1. **Stan współdzielony (heap) + flaga `abandoned` — eliminuje use-after-free.**
   Zamiast wskaźników na zmienne lokalne, trzymaj wyniki (`bool success`, `QString error`)
   oraz flagę `abandoned` w obiekcie alokowanym na stercie i współdzielonym (np.
   `std::shared_ptr`) między caller a callbackiem. Przy timeoucie caller ustawia
   `abandoned = true` przed powrotem. Spóźniony callback najpierw sprawdza flagę i — jeśli
   sesja porzucona — tylko zwalnia swój udział i wraca, **bez** dotykania (już nieistniejącego)
   `QEventLoop`.

   Dodatkowo `QEventLoop` to `QObject`, więc do bezpiecznego `quit()` można użyć
   `QPointer<QEventLoop>` (auto-zeruje się, gdy lokalny loop zostanie zniszczony) jako drugiej
   warstwy ochrony. Callback wykonuje się w tym samym wątku co `loop.exec()` (glib event
   dispatcher Qt), więc flaga nie musi być atomowa.

2. **`GCancellable` + `g_cancellable_cancel()` na timeoucie — eliminuje wyciek/„no-reply".**
   Przekaż utworzony `GCancellable` zamiast `nullptr` do
   `xdp_portal_create_remote_desktop_session_full()` i `xdp_session_start()`. Na ścieżce
   timeoutu wywołaj `g_cancellable_cancel()` przed powrotem. Zgodnie z semantyką GIO anulowanie
   **nie tłumi** callbacku — wymusza jego wykonanie (z `G_IO_ERROR_CANCELLED`), dzięki czemu
   stan na stercie zostaje zwolniony i nie wycieka.

   Uwaga: samo `GCancellable` **nie** naprawia UAF — callback nadal odpala się po zniszczeniu
   ramki stosu. Dlatego punkt (1) jest konieczny.

Naprawę zastosuj **w obu miejscach**: `callback`/`createSession` oraz `startCallback`/start.
Zadbaj o zwolnienie `GCancellable` (`g_object_unref`) po zakończeniu operacji.

## Acceptance Criteria

- [ ] Callbacki tworzenia i startu sesji nie dereferencują już wskaźników na zmienne lokalne
      (stack) caller-a.
- [ ] Po timeoucie 30s spóźniony callback nie zapisuje do zniszczonego `QEventLoop` ani do
      zwolnionych zmiennych lokalnych (brak use-after-free).
- [ ] Stan współdzielony (success/error + flaga abandoned) jest zwalniany dokładnie raz na
      każdej ścieżce: sukces, błąd portalu, timeout — bez podwójnego zwolnienia i bez wycieku.
- [ ] Operacje `xdp_portal_create_remote_desktop_session_full()` i `xdp_session_start()`
      otrzymują niepusty `GCancellable`, anulowany na ścieżce timeoutu; `GCancellable` jest
      zwalniany (`g_object_unref`).
- [ ] Poprawka zastosowana w obu callbackach (`callback` oraz `startCallback`).
- [ ] Brak regresji ścieżki sukcesu: w normalnych warunkach sesja nadal tworzy się, startuje,
      a restore token zapisuje się do KWallet.
- [ ] Build (`cmake --build build-clang-debug`) przechodzi, clang-tidy bez błędów.

## Effort: M (2-8h)

## Powiązane pliki

- `src/daemon/input/portal_text_input.cpp` — główne miejsce zmian.
- `src/daemon/input/portal_text_input.h` — deklaracje (ewentualne zmiany sygnatury/helperów).
- `relation_to_existing: none` — nie jest to regresja ani duplikat żadnego istniejącego zadania;
  to nowy defekt w kodzie persystencji sesji Portal z v2.5.0.
