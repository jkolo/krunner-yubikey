# TASK-008: Zwiększenie pokrycia testami do 90%

## Priorytet: NISKI (część luk podniesiona do ŚREDNI — ścieżki dotykane przez TASK-021..025/028)

## Status: PARTIAL (Phase 1+2 done; Portal/X11/UI + service-loss mocks pending)

> **Aktualizacja 2026-06-22 (drugi przegląd).** 41 plików `test_*.cpp` daje szerokie pokrycie
> protokołu/serwisów/storage/formatowania/modeli domenowych oraz wielu helperów workflow/UI. Konkretne
> pozostające luki (priorytetowo te dotykane przez nową rundę correctness-fixów):
> - **PC/SC service-loss recovery** (`CardReaderMonitor::checkAndHandlePcscServiceLoss` +
>   `OathDeviceManager::handlePcscServiceLost`) — brak testu symulującego `SCARD_E_NO_SERVICE`.
>   Bezpośrednio istotne dla **TASK-022/028**.
> - **Portal text input** (`portal_text_input.cpp`, ~639 linii) — cykl życia sesji RemoteDesktop,
>   restore-token, fallback do schowka; istotne dla **TASK-025**.
> - X11 fallback (`x11_text_input.cpp`) + `TextInputFactory` (wybór Portal-vs-X11).
> - KCM UI (`OathConfig`/`DeviceDelegate`/`DeviceCardPainter`/`OathDeviceListModel`) — tylko
>   `DeviceCardLayout` i logika ikon są testowane.
> - `AddCredentialDialog` + interaktywna ścieżka `deviceConnected`-wait w `CredentialService`
>   (istotne dla **TASK-030**).
> - `DBusNotificationManager` (transport powiadomień).
> - `workflows/ReconnectWorkflowCoordinator` — żywy (tworzony w `OathActionCoordinator`), ale bez
>   bezpośredniego testu (testowany jest tylko `infrastructure/DeviceReconnectCoordinator`).
> - `OathRunner::match()`/`run()` — bez bezpośredniego unit-testu (tylko `MatchBuilder`/`ActionManager`).
>
> **Rekomendacja:** testy współbieżności/cyklu życia (Forget/hot-unplug w trakcie operacji async,
> utrata `pcscd`) dodać razem z **TASK-021..024** jako testy regresji pod ASAN/TSAN.
>
> _(Uwaga: `todo_count` w kodzie = 0 — wcześniejsze „6 TODO" to false-positive (XXX jako placeholdery hex/D-Bus path).)_

## Stan obecny

- **Coverage**: ~87% lines (estimated), ~89% functions (estimated)
- **Cel**: 90% lines, 90% functions
- **Test count**: 555+ test cases w 41 plikach testowych (39 CTest targets)
- **Added**: 5 new test files with ~70 test methods (credential_id_encoder, password_derivation, secure_logging, device_reconnect_coordinator, notification_utils)

## Obszary z niskim pokryciem

### 1. UI Components (~60% coverage)

- `src/config/device_delegate.cpp` (425 linii) - custom painting, UI events
- `src/config/yubikey_config.cpp` - KCM module
- `src/daemon/ui/add_credential_dialog.cpp` (572 linii)
- `src/daemon/ui/password_dialog.cpp`

**Wyzwanie**: Testy UI wymagają Qt Test UI framework, mogą być flaky.

### 2. Input System (~70% coverage)

- `src/daemon/input/portal_text_input.cpp` (579 linii) - Portal/libportal
- `src/daemon/input/x11_text_input.cpp` - XTest extension

**Wyzwanie**: Wymaga mockowania systemowych API (Portal, X11).

### 3. Edge Cases w Workflows (~75% coverage)

- `src/daemon/workflows/reconnect_workflow_coordinator.cpp`
- Error recovery paths
- Timeout handling

## Plan zwiększenia coverage

### Faza 1: Low-hanging fruit (+ ~3%)

1. [x] test_credential_id_encoder (22 tests) - D-Bus path encoding, Polish transliteration, special chars
2. [x] test_password_derivation (9 tests) - PBKDF2-HMAC-SHA1 with RFC 6070 test vectors
3. [x] test_secure_logging (18 tests) - Sensitive data masking, APDU descriptions, serial masking
4. [ ] Pokryć error paths w credential_service
5. [ ] Testy dla timeout scenarios

### Faza 2: Infrastructure and workflow tests (+ ~2%)

1. [x] test_device_reconnect_coordinator (12 tests) - Reconnection lifecycle, signals, cancellation
2. [x] test_notification_utils (11 tests) - Notification hints, urgency, timer progress
3. [ ] Stworzyć mock dla libportal (PortalTextInput)
4. [ ] Mock dla XTest (X11TextInput)
5. [ ] Testy dla input system

### Faza 3: UI testing (opcjonalne, + ~3%)

1. [ ] Qt Test z QTest::mouseClick, QTest::keyClick
2. [ ] Testy dla DeviceDelegate rendering
3. [ ] Testy dla dialog flows

## Nowe testy do dodania

### Test: Password Dialog Flow

```cpp
class TestPasswordDialog : public QObject {
    Q_OBJECT

private slots:
    void testCorrectPasswordAccepted();
    void testWrongPasswordRejected();
    void testCancelClosesDialog();
    void testEmptyPasswordRejected();
    void testPasswordVisibilityToggle();
};
```

### Test: Reconnect Workflow

```cpp
class TestReconnectWorkflow : public QObject {
    Q_OBJECT

private slots:
    void testDeviceReconnected();
    void testTimeoutWithoutReconnect();
    void testCancelReconnect();
    void testMultipleDevicesReconnect();
};
```

### Test: Portal Text Input

```cpp
class TestPortalTextInput : public QObject {
    Q_OBJECT

private slots:
    void testTypeTextSuccess();
    void testPortalSessionError();
    void testRestoreTokenUsed();
    void testFallbackToClipboard();
};
```

## Metryki

| Obszar | Obecnie | Cel |
|--------|---------|-----|
| Services | 85% | 90% |
| Storage | 95% | 95% |
| D-Bus | 90% | 92% |
| Workflows | 60% | 80% |
| Input | 70% | 85% |
| UI | 50% | 70% |
| **Total** | **85%** | **90%** |

## Acceptance Criteria

- [ ] Line coverage >= 90%
- [ ] Function coverage >= 90%
- [ ] Nowe testy nie są flaky (3x pass w CI)
- [ ] Mocking framework dla systemowych API
- [ ] Dokumentacja jak uruchamiać UI testy

## Narzędzia

```bash
# Generate coverage report
cmake -DENABLE_COVERAGE=ON -B build-coverage
cmake --build build-coverage
cd build-coverage && ctest
gcovr --html-details coverage.html
```

## Uwagi

- UI testy mogą wymagać Xvfb lub podobnego
- Portal testy wymagają dbus-run-session
- Nie forsować 100% - niektóre ścieżki są trudne do przetestowania (hardware errors)
