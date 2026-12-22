# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

# KRunner YubiKey OATH Plugin

KDE Plasma 6 plugin: YubiKey/Nitrokey OATH TOTP/HOTP codes in KRunner via a D-Bus daemon.

## Build & Install

```bash
cmake --preset clang-debug
cmake --build build-clang-debug -j$(nproc)
run0 cmake --install build-clang-debug
krunner --replace  # restart (NEVER killall)
```

**Verify installed artifacts:** `/usr/bin/yubikey-oath-daemon`, `/usr/lib/qt6/plugins/kf6/krunner/krunner_yubikey.so`, `/usr/lib/qt6/plugins/kcm_krunner_yubikey.so`

**Debug:** `QT_LOGGING_RULES="pl.jkolo.yubikey.oath.*=true" QT_LOGGING_TO_CONSOLE=1 krunner --replace 2>&1` (covers both daemon `…daemon.*` and runner `…runner.*` categories)

**Daemon:** `systemctl --user {status,restart} app-pl.jkolo.yubikey.oath.daemon.service`, `journalctl --user-unit=app-pl.jkolo.yubikey.oath.daemon.service --follow`

> Naming note: classes/files use the `Oath*` prefix (post-v2.0.0 rename). The `YubiKey*` prefix survives only in: installed `.so`/binary names, the D-Bus service `pl.jkolo.yubikey.oath.*`, config file `yubikey-oathrc`, `YubiKeyIconResolver`, `YubiKeyOathDevice` (brand subclass), and `yubikey_model.h` types.

## Containerized Testing (Recommended)

```bash
./scripts/build-container.sh test  # builds builder + test stages
```

Image tag produced: `registry.kolosowscy.pl/krunner-yubikey-oath:test-latest`.

**Run all / single test:**
```bash
podman run --rm registry.kolosowscy.pl/krunner-yubikey-oath:test-latest sh -c "
Xvfb :99 -screen 0 1024x768x24 &
sleep 1
dbus-daemon --session --address=unix:path=/tmp/dbus-test-socket --fork
export DBUS_SESSION_BUS_ADDRESS=unix:path=/tmp/dbus-test-socket
ctest --test-dir build-clang-release --output-on-failure        # all
# ctest --test-dir build-clang-release -R test_result --output-on-failure  # single
"
```

**Alternative (podman-compose):** `./scripts/run-tests-podman.sh [all|unit|e2e|<filter>]`

## Repository & Release

- **Dev origin:** GitLab `git@git.kolosowscy.pl:jkolo/krunner-yubikey-oath.git` (private)
- **Public mirror:** GitHub `github.com/jkolo/yubikey-oath-krunner` (auto-mirrored from GitLab; releases feed the AUR package `krunner-yubikey-oath`)
- **Tags:** `v{MAJOR}.{MINOR}.{PATCH}`

**Release steps:** bump version in `CMakeLists.txt`, `yubikeyrunner.json`, `plasma-runner-yubikey.desktop`, `README.md` → update `CHANGELOG.md` → commit `chore: release version X.Y.Z` → `git tag -a vX.Y.Z` → push to GitLab (GitHub auto-mirrors) → create GitHub release manually (generates tarball) → update AUR with new version + tarball SHA256.

## Architecture

**Source layout:** `src/shared/` (types, dbus proxies, ui, utils, formatting, config, resources), `src/daemon/` (services, oath, storage, pcsc, dbus objects, actions, workflows, notification, input, clipboard, infrastructure), `src/krunner/` (plugin), `src/config/` (KCM), `po/` (translations).

**Libraries** (all static): `yubikey_oath_shared` (what all parts have in common) ← `yubikey_dbus_client` (proxies, for the plugin and the KCM) and `yubikey_oath_core` (the whole daemon except `main.cpp`, for the daemon and the tests). `yubikey_oath_core` leaves the PC/SC functions undefined: the daemon links `libpcsclite`, the tests bring their own.

### D-Bus Hierarchy

```
/pl/jkolo/yubikey/oath (Manager) → /devices/<id> (Device + DeviceSession) → /credentials/<id> (Credential)
```

One D-Bus object at `/devices/<id>` exposes **two interfaces** (split in v2.0.0):
- **pl.jkolo.yubikey.oath.Device** — hardware properties + OATH application ops (`ChangePassword`, `AddCredential`, `Forget`)
- **pl.jkolo.yubikey.oath.DeviceSession** — connection state + daemon config (`State`, `HasValidPassword`, `SavePassword`, `LastSeen`)

Daemon side: `OathDeviceObject` exposes both via two adaptors (`DeviceAdaptor` + `DeviceSessionAdaptor`) on the same object.

**Client proxy objects** (`src/shared/dbus/`):

| Proxy | Responsibility | Key methods |
|-------|----------------|-------------|
| `OathManagerProxy` | singleton, ObjectManager | `devices()`, `getDevice()`, `getDeviceSession()`, `getAllCredentials()`; signals `deviceConnected/Disconnected`, `credentialsChanged` |
| `OathDeviceProxy` | OATH application (hardware) | `credentials()`, `changePassword()`, `forget()`, `addCredential()`, `setName()`, `requiresPassword()` |
| `OathDeviceSessionProxy` | connection state / daemon config | `state()`, `stateMessage()`, `hasValidPassword()`, `lastSeen()`, `isConnected()`, `savePassword()`; signals `stateChanged()`, `stateMessageChanged()` |
| `OathCredentialProxy` | per-credential ops | `generateCode()`, `copyToClipboard()`, `typeCode()`, `deleteCredential()`; signals `codeGenerated()`, `deleted()` |

Per-device state lives on the **session** proxy: `manager->getDeviceSession(id)->state()` (returns `DeviceState`). There is no bulk state-query method.

```cpp
OathManagerProxy *manager = OathManagerProxy::instance();
OathDeviceProxy *device = manager->getDevice(deviceId);
OathDeviceSessionProxy *session = manager->getDeviceSession(deviceId);

if (device->requiresPassword())
    device->changePassword(oldPass, newPass);   // modifies the key
device->addCredential(name, secret, ...);

if (session->state() == DeviceState::Ready)
    session->savePassword(password);             // saves to KWallet
```

### Multi-Brand OATH

**Supported:** YubiKey (NEO/4/5/Bio), Nitrokey (3A/3C/3Mini).

```
OathDevice (Template Method base)      YkOathSession (protocol base = YubiKey path, CALCULATE_ALL 0xA4;
├── YubiKeyOathDevice                                 implements IOathSelector)
└── NitrokeyOathDevice                 └── NitrokeyOathSession (LIST 0xA1 + CALCULATE 0xA2)
```

`OathDevice` (`src/daemon/oath/oath_device.{h,cpp}`) owns the `CardConnection` and implements all shared device ops (password ops, credential ops, `fetchCredentialsSync`) over a polymorphic `std::unique_ptr<YkOathSession> m_session`. Derived classes only create the session and find out the model in their constructors; the YubiKey path uses the `YkOathSession` base directly (there is no `YubiKeyOathSession`), while Nitrokey overrides it with `NitrokeyOathSession`.

**Protocol differences:**

| Feature | YubiKey | Nitrokey 3 |
|---------|---------|------------|
| Credentials with codes | CALCULATE ALL (0xA4) | LIST (0xA1) and CALCULATE (0xA2) for each |
| LIST entries | type/algorithm, name | the same; from secrets app 4.11.0 (firmware 1.5) on also a properties byte at the end, if asked for with `01` |
| Rest of a long answer | SEND REMAINING (0xA5) | GET RESPONSE (0xC0) |
| OATH password | yes | none in released firmware (SET CODE and VALIDATE → 0x6D00) |
| Touch status word | 0x6985 | 0x6982 |
| Serial | Management API | SELECT 0x8F |
| Firmware | Mgmt/PIV | SELECT 0x79 |

**⚠️ Gotchas:**
- **TAG_PROPERTY (0x78)** is Tag-Value, NOT TLV: `78 02` correct, `78 01 02` wrong (→ 0x6a80).
- **CALCULATE ALL** calculates every code with the time step of 30 seconds. The codes of credentials with another period are therefore left out of the listing and calculated on request.
- **Validity of a code** comes from the `OathProtocol::TimeStep` that was sent to the key, never from the time of the answer: the user may have needed long to touch the key.
- **Nitrokey detection** uses a firmware heuristic (≥1.6.0 → NK3C variant) — see `NitrokeyModelDetector::detectUSBVariant()`; may need tuning.

**Add a brand:** extend `DeviceBrand` enum → `detectBrand()` → new `*OathSession` → new `*OathDevice` → factory cases.

**Brand/model types** (`src/shared/types/`): `DeviceBrand` (`detectBrand()`, `detectBrandFromModelString()`), `DeviceModel` (unified encoding `0xSSVVPPFF`/`0xGGVVPPFF`, `hasNFC()`, `supportsOATH()`, `isFIPS()`), `DeviceCapabilities` (runtime `detect()`, `hasOATH()`, `hasNFC()`). `NitrokeyModelDetector` (`src/daemon/oath/`) does firmware-based generation detection with confidence tracking.

### Core Components

| Component | Location | Role |
|-----------|----------|------|
| `OathRunner` | `src/krunner/oathrunner.{h,cpp}` | KRunner plugin entry; uses `OathManagerProxy` |
| `OathDeviceManager` | `src/daemon/oath/oath_device_manager.{h,cpp}` | multi-device, hot-plug, lifetime of devices (`DeviceLease`), brand factories, config injection |
| `CardReaderMonitor` | `src/daemon/pcsc/card_reader_monitor.{h,cpp}` | thread that watches the readers; signals `cardInserted()`, `cardRemoved()`, `pcscServiceLost()` |
| `CardConnection` | `src/daemon/pcsc/card_connection.{h,cpp}` | PC/SC context and handle of one card; gets a new connection after another application has reset the card |
| `IOathSelector` | `src/daemon/pcsc/i_oath_selector.h` | OATH-applet-select interface (DIP); implemented by `YkOathSession` |
| `YkOathSession` | `src/daemon/oath/yk_oath_session.{h,cpp}` | OATH protocol base, PC/SC I/O, PBKDF2, configurable rate limiting. **NOT thread-safe** |
| `OathProtocol` | `src/daemon/oath/oath_protocol.{h,cpp}` | constants, TLV parsing, APDU builders, credential parsing |
| `OathErrorCodes` | `src/daemon/oath/oath_error_codes.h` | translation-independent error constants |
| `ManagementProtocol` | `src/daemon/oath/management_protocol.{h,cpp}` | GET DEVICE INFO (YubiKey 4.1+) |

### PC/SC Lock Management

Uses `SCARD_SHARE_SHARED` with **per-operation exclusive transactions** (RAII), so other apps (ykman) can access the card between operations. GnuPG only can with `disable-ccid` and `pcsc-shared` in `~/.gnupg/scdaemon.conf`.

**One PC/SC context for each user:** every `OathDevice` and the `CardReaderMonitor` establish their own. pcsc-lite locks a context for as long as a call that uses it lasts, also while `SCardGetStatusChange()` waits for a change or a key for a touch, so a shared context would make all other devices wait, too.

- **`IOathSelector`** abstracts `selectOathApplication()` and lives in the `pcsc/` layer; `YkOathSession` (oath/ layer) implements it. This inverts the dependency so `CardTransaction` (pcsc/) never depends on the oath/ layer.
- **`CardConnection`** (`src/daemon/pcsc/card_connection.{h,cpp}`) owns context and handle. If another application has reset the card, `SCardBeginTransaction()` returns `SCARD_W_RESET_CARD` until the connection is replaced, which `beginTransaction()` does with a **new `SCardConnect()`**. Never use `SCardReconnect(SCARD_LEAVE_CARD)` for that: ykman turns the power of the card off when it disconnects, and that call then makes the card useless for all applications. If somebody else has done so already, `SCardConnect()` returns `SCARD_W_UNPOWERED_CARD`, and only a reset through a `SCARD_SHARE_DIRECT` connection helps. Nobody is told about a reset that happens during `SCardConnect()` itself, so `beginTransaction()` also checks power and protocol with `SCardStatus()`. No reset can happen during a transaction.
- **`CardTransaction`** (`src/daemon/pcsc/card_transaction.{h,cpp}`): ctor does `CardConnection::beginTransaction()` + automatic `SELECT OATH` (via `IOathSelector`, unless `skipOathSelect=true`); dtor does `endTransaction()`, which leaves the card as it is. `isValid()`/`errorMessage()` report transaction/SELECT failures.

**Transaction scope:** one transaction per D-Bus operation — `BeginTransaction → SELECT OATH → authenticate (if needed) → operation → EndTransaction`. Managed at the `OathDevice` level (each public method creates a `CardTransaction`); `YkOathSession`/`NitrokeyOathSession` methods are **pure protocol** (send APDUs only, no transaction management).

**Touch timing:** `CardTransaction`'s CALCULATE blocks the worker thread while waiting for the user's touch (status 0x6985/0x6982). So `OathDevice::generateCode()` emits `touchRequired()` **before** calling the session's `calculateCode()`, letting the UI show the touch prompt immediately. Sessions have no such signal.

`skipOathSelect=true` is used when a method does its own SELECT (e.g. `getExtendedDeviceInfo()` SELECTs the Management applet).

### Async Architecture

D-Bus is available <100ms after start; all PC/SC work runs off the D-Bus thread, so daemon startup and hot-plug never block.

- **`PcscWorkerPool`** (`src/daemon/infrastructure/`): singleton thread pool (default 4) for all PC/SC ops; priority queue `Background < Normal < UserInteraction`. `PcscWorkerPool::instance().submit(deviceId, op, priority)`. (Rate limiting itself lives in `YkOathSession`, config `PcscRateLimitMs`.)
- **`DeviceState`** (`src/shared/types/`): enum `Disconnected → Connecting → Authenticating → FetchingCredentials → Ready ↔ Error`; helpers `deviceStateToString()`, `isDeviceStateTransitional()`, `isDeviceStateReady()`; D-Bus marshaling + Qt metatype.
- **`AsyncResult<T>`** (`src/shared/common/async_result.h`): `operationId` (UUID) + `QFuture<Result<T>>`; `void` specialization; `AsyncResult<T>::create(future)`. Standalone utility (tested by `test_async_result`); currently used narrowly (e.g. `PortalTextInput`), **not** the service-layer return type.
- **State machine:** `OathDevice::setState()` emits D-Bus `PropertiesChanged`; transitions happen on worker threads.
- **Services** (`src/daemon/services/`): `DeviceLifecycleService` is the device registry (`listDevices()`, `getDevice()`, `setDeviceName()`, `forgetDevice()`, `getDeviceLastSeen()`; signals `deviceConnected/Disconnected`). `CredentialService` exposes sync ops (`generateCode()`, `addCredential()`, `deleteCredential()`) plus fire-and-forget `*Async()` variants (`generateCodeAsync()`, `deleteCredentialAsync()`, `copyCodeToClipboardAsync()`, `typeCodeAsync()`) that emit `codeGenerated()`/`credentialDeleted()`. Also `PasswordService`, `OathService`. Off-thread execution goes through `PcscWorkerPool` or `QtConcurrent::run()`.
- **Fire-and-forget D-Bus** (`Credential.xml`): methods `GenerateCode()` / `Delete()` are **NoReply**; results arrive via signals `CodeGenerated(string code, int64 validUntil, string error)` / `Deleted(bool success, string error)`. `OathCredentialProxy::generateCode()`/`deleteCredential()` issue these and cache codes to avoid redundant calls.
- **KRunner filtering:** `OathRunner::match()` skips devices in transitional states and shows "X device(s) initializing" instead of stale data; only `Ready` devices contribute credentials.

### Threads and Lifetime

- **Devices** can disappear at any time. A worker needs a `DeviceLease` from `OathDeviceManager::acquireDevice()` for the **whole** operation. In the main thread, the pointer from `getDevice()` is only valid until control returns to an event loop, also a nested one as in `PortalTextInput`. A key that comes back gets a **new** `OathDevice` with the same ID, so compare instances, not IDs, to find out if it is still the same one.
- **Main thread:** never waits for a card, because another application can hold it for any length of time. `OathDevice::credentials()` and the other getters do not wait for the card. What it still waits for is KWallet, which can ask the user to unlock the wallet: in `DeviceLifecycleService::listDevices()` and `forgetDevice()`, and for the restore token of `PortalTextInput`.
- **Lock order:** `OathDevice::m_cardMutex` before `OathDeviceManager::m_devicesMutex`, never the other way round.
- **D-Bus objects and dialogs** can be gone when a worker finishes: capture a `QPointer` and use it in the main thread only.
- **`OathDatabase`:** main thread only (a Qt rule for SQL connections). Workers hand their writes over with `QMetaObject::invokeMethod(m_database, …)`.
- **`SecretStorage`:** any thread; calls wait for each other.
- **Shutdown** (`QCoreApplication::quit()`): `OathDBusService` destroys the D-Bus objects, then `OathService`, whose destructor calls `OathDeviceManager::cleanup()`. That stops the monitor, disconnects all devices and waits for all workers, before any service that they use is destroyed. `main()` ends the process if this takes longer than 3 seconds, because `SCardCancel()` cannot interrupt a command or the wait for a transaction. SIGTERM (`systemctl stop`, logout) calls `quit()`, too.

### Domain Models

**`OathCredential`** (`src/shared/types/oath_credential.{h,cpp}`) — rich domain model (Tell-Don't-Ask):
- Data: `originalName`, `issuer`, `account`, `code`, `validUntil`, `requiresTouch`, `isTotp`, `deviceId`, `digits`, `period`, `algorithm` (`OathAlgorithm` enum class), `type` (`OathType` enum class).
- Behavior: `getDisplayName(options)`, `getDisplayNameWithCode(...)`, `matches(name, deviceId)`, `isExpired()`, `needsRegeneration(threshold)`.

`CredentialFormatter` (`src/shared/formatting/`) is a namespace facade delegating to `OathCredential`. `CredentialFinder` (`src/shared/utils/`) wraps `OathCredential::matches()`.

### UI Components (KCM)

- **`OathConfig`** (`src/config/oath_config.{h,cpp}`): `KCModule` → `kcm_krunner_yubikey.so`; uses `OathManagerProxy`, `OathDeviceListModel`, an `IDeviceIconResolver` adapter. UI is Qt **Widgets** (`oath_config.ui`), not QML.
- **`OathDeviceListModel`** (`src/config/oath_device_list_model.h`): `QAbstractListModel`; roles include `DeviceModelStringRole`, `CapabilitiesRole`.
- **`DeviceDelegate`** (`src/config/device_delegate.{h,cpp}`): `QStyledItemDelegate` styled cards, inline edit; renders via `DeviceCardLayout` + `DeviceCardPainter` + `RelativeTimeFormatter`.
- **`IDeviceIconResolver`** (`src/config/i_device_icon_resolver.h`): 3-param `getModelIcon(modelString, modelCode, capabilities)` — KCM context, no PC/SC. Implemented by `OathConfigIconResolver`.

### Storage

- **`OathDatabase`** (`src/daemon/storage/oath_database.{h,cpp}`): SQLite at `~/.local/share/krunner-yubikey/devices.db`; tables `devices`, `credentials` (CASCADE FK); `TransactionGuard` RAII. **Main thread only.** `CredentialCacheSearcher` does offline cache search.
- **`SecretStorage`** (`src/daemon/storage/secret_storage.{h,cpp}`): KWallet, per-device, folder "YubiKey OATH Application"; uses `SecureMemory::SecureString`.

### Security Features

- **`OathErrorCodes`** (`oath_error_codes.h`): translation-independent error constants — never compare `result.error()` against a translated string (breaks in non-English locales).
- **`Result<T>`** (`src/shared/common/result.h`): Rust-style monad, `[[nodiscard]]` on all methods.
- **`SecureMemory::SecureString`** (`src/daemon/utils/secure_memory.h`): `OathDevice::m_password` (declared in `oath_device.h`) wipes memory on destruction. Read it with `password()`, which returns a copy, because another thread can set a new one at any time.
- **Configurable rate limiting** (`YkOathSession`): optional delay between APDUs (default 0). Set `PcscRateLimitMs=50` for flaky readers.
- **Automatic PC/SC service recovery** (v2.4.0+): when `pcscd` stops, `CardReaderMonitor` emits `pcscServiceLost()` once, and `OathDeviceManager` disconnects all devices. The monitor then tries to get a new context every second and emits `cardInserted()` for every card it finds, so keys that stayed plugged in are connected to again. It waits in the same way if `pcscd` does not run yet when the daemon starts.

### Input System

`TextInputFactory` → Portal (`libportal` RemoteDesktop, `xdp_session_keyboard_key`, all Wayland) → X11 (XTest) fallback.

**Portal session (v2.5.0+)** — `PortalTextInput` (`src/daemon/input/portal_text_input.cpp`):
- The cached `XdpPortal` handle is reused across operations; the RemoteDesktop **session** has two modes, selected by config `PersistPortalSession` (default true):
  - **Persistent (default):** `OathActionCoordinator` calls `setPersistSession(true)` + `preInitialize()` at startup, pre-creating the session so the first type is fast.
  - **Per-operation:** when disabled, `typeText()` creates and tears down the session each call.
- **Restore token** saved in KWallet — user approves the permission dialog once; later sessions auto-approve (~1-2s vs ~30s first time).
- `typeText()` → (create session if needed) → type → (close if not persistent). `closeSession()` closes the session but keeps the portal handle; `cleanup()` (destructor) tears down both.
- **Fallback:** session-creation failure → clipboard, with notification "Could not type code (portal session error). Code copied to clipboard instead."
- `QElapsedTimer` logs portal/session/typing timings under `pl.jkolo.yubikey.oath.daemon.*`.

### Workflow / Action Components (daemon)

`OathActionCoordinator` (`src/daemon/actions/`) orchestrates daemon-side actions. Supporting pieces: `ActionExecutor` (copy/type), `ClipboardManager` (secure clipboard, auto-clear), `TouchHandler` + `TouchWorkflowCoordinator` (touch detection/polling), `ReconnectWorkflowCoordinator` (device reconnect), `NotificationOrchestrator` (countdown/progress state), `NotificationHelper` + `notification_utils` (notification utilities), `DeviceNameFormatter`. KRunner side: `ActionManager` (`src/krunner/actions/`), `MatchBuilder` (`src/krunner/matching/`).

## Design Patterns

- **Template Method + Factory:** `OathDevice` base implements ops; derived classes create the brand's session (single source of truth for shared device logic, polymorphic `m_session`, easy brand addition).
- **Dependency Inversion:** `CardTransaction` (pcsc/) depends on `IOathSelector` (pcsc/), which `YkOathSession` (oath/) implements — clean layering, no circular dependency.
- **Rich Domain Model:** behavior lives on `OathCredential` (Tell-Don't-Ask), not in utility classes.
- **FormatOptionsBuilder:** fluent options — `FormatOptionsBuilder().withUsername().withDevice(name).withDeviceCount(count).onlyWhenMultipleDevices().build()`.

### Notification Management

`NotificationUrgency` (`src/daemon/workflows/notification_utils.h`): Low=0, Normal=1, Critical=2 (freedesktop.org). **Critical** notifications bypass Do-Not-Disturb — used for touch requests, device reconnect, and TOTP code display (time-sensitive). Notifications use the `image-path` hint with theme icon names (e.g. `yubikey-5c-nfc`, fallback `yubikey-oath`).

**Countdown impl:** `timeout=0` + manual 1s `QTimer`; call `updateNotification()` (not `showNotification()`); urgency passed as `uchar` via `QVariant::fromValue()`.

**Touch workflow** (`TouchWorkflowCoordinator`): show notification + countdown → poll for touch completion → on touch: close, execute, show code; on timeout: cancel.

## i18n & Logging

- **i18n:** KDE `i18n()` NOT Qt `tr()` — `i18n("text")`, `i18n("Device %1", name)`, `i18np("1 item", "%1 items", n)`. Catalogs in `po/<language>/yubikey_oath.po`; the Polish one is complete, also for the texts in `oath_config.ui`. After every change of a text run `scripts/messages.sh`, which updates the catalogs and prints what is missing. The domain comes from `TRANSLATION_DOMAIN` in `src/CMakeLists.txt`; never call `setApplicationDomain()` in the plugins, because KRunner and System Settings load them.
- **Logging:** per-module Qt categories with a "Log" suffix to avoid name clashes (`OathDaemonLog`, `OathRunnerLog`, `TextInputLog`, …). Daemon categories share the `pl.jkolo.yubikey.oath.daemon.*` prefix; KRunner-process categories (`OathRunnerLog`, `MatchBuilderLog`, `ActionExecutorLog`) use `pl.jkolo.yubikey.oath.runner.*`. Filter each process independently, e.g. `QT_LOGGING_RULES="pl.jkolo.yubikey.oath.runner.*=true"`.

## Testing

**Framework:** Qt Test. The tests link `yubikey_oath_core`, so a new test needs one line in `tests/CMakeLists.txt`. See `TEST_IMPLEMENTATION.md`.

**Run:** `ctest --test-dir build-clang-debug --output-on-failure` (single: `-R test_result`), or in a container (see above).

**Isolation:** every test links the object library `test_environment`. `tests/helpers/isolation.cpp` runs before `main()` and gives the test directories of its own, no screen, no message bus and no `pcscd`, and `tests/mocks/virtual_pcsc.cpp` contains its PC/SC functions. So `ctest` never touches the session, the wallet or the key of whoever runs it. A test that needs a message bus starts one with `PrivateSession` (`tests/helpers/private_session.h`).

**Whole daemon in a test:** derive from `DaemonTest` (`tests/helpers/daemon_test.h`), as `test_oath_dbus_service` and `test_add_credential` do. Each test function starts with a running daemon; `connectKey({{.name = "GitHub:user"}})` plugs in an emulated key, `call()` sends D-Bus calls like a client, `m_notifications->texts()` tells what the user has seen, `m_wallet` and `m_kwin` stand in for KWallet and KWin, and `HeldAnswers` keeps back the answers of a key so that something can happen in the meantime.

**Finished daemon in a process of its own:** `DaemonProcess` (`tests/helpers/daemon_process.h`), with the module `tests/fakes/fake_pcsc.cpp` in place of `pcscd`. For start and end of the program (`test_daemon_process`) and for its clients (`test_yubikey_proxy`).

**Real `pcscd` and real KWallet:** `check_pcscd` and `check_kwallet` (`tests/manual/`), also isolated from the keys and the wallet of the user. `ctest` does not run them: run them after changes to `src/daemon/pcsc/`, to `SecretStorage` or to the stand-ins.

**Emulators** (`tests/mocks/`): `VirtualYubiKey` and `VirtualNitrokey` on the common base `VirtualOathDevice`. They follow the YKOATH specification and the source of the Nitrokey secrets app, calculate real codes and passwords, and split long answers. The version decides what they can do, as with real keys.

**PC/SC in tests:** `tests/mocks/virtual_pcsc.{h,cpp}` replaces the PC/SC functions with virtual readers, into which a test plugs a `VirtualOathDevice`.

```cpp
const auto key = std::make_shared<VirtualYubiKey>(QStringLiteral("1234567890ABCDEF"));
key->addAccount({.name = "GitHub:user", .type = OathType::HOTP});  // default secret: the one of the RFCs, so the codes are known
VirtualPcsc::plugIn(QStringLiteral("Virtual reader"), key);
VirtualPcsc::resetCard(QStringLiteral("Virtual reader"), VirtualPcsc::Reset::PowerCut);  // like ykman
QCOMPARE(VirtualPcsc::misuse(), QStringList());
```

## Debugging

- **PC/SC:** `sudo systemctl status pcscd`, `pcsc_scan`
- **D-Bus:** `busctl --user list | grep yubikey`, `busctl --user tree pl.jkolo.yubikey.oath.daemon`, `dbus-monitor --session "sender='pl.jkolo.yubikey.oath.daemon'"`
- **"Could not register D-Bus service"** → another daemon instance is running; check `$DBUS_SESSION_BUS_ADDRESS`.

## Configuration

**Config file:** `~/.config/yubikey-oathrc` (KConfig, group `General`, shared by daemon and KRunner). Keys in `src/shared/config/configuration_keys.h`; defaults in `daemon_configuration.cpp` and `krunner_configuration.cpp`. **The two providers do not always agree** — where they differ, both defaults are listed.

| Key | Type | Default | Description |
|-----|------|---------|-------------|
| `ShowNotifications` | bool | true | Show desktop notifications |
| `ShowUsername` | bool | true | Include username in display |
| `ShowCode` | bool | false | Show TOTP code in KRunner results |
| `ShowDeviceName` | bool | false | Show device name in results |
| `ShowDeviceNameOnlyWhenMultiple` | bool | true | Show device name only with multiple devices |
| `TouchTimeout` | int | 10 | Seconds to wait for touch (kcfg UI default is 15) |
| `NotificationExtraTime` | int | 15 | Extra seconds for notification display |
| `PrimaryAction` | string | "copy" | Default action: "copy" or "type" |
| `DeviceReconnectTimeout` | int | 30 | Seconds before reconnect attempt |
| `EnableCredentialsCache` | bool | KRunner true / daemon false | Cache credentials for offline display |
| `CredentialSaveRateLimit` | int | KRunner 1000 / daemon 5000 | Min ms between credential cache saves |
| `PcscRateLimitMs` | int | 0 | Min ms between PC/SC APDU operations (0 = no delay) |
| `PersistPortalSession` | bool | true | Keep the Portal RemoteDesktop session alive across operations |

**Tuning:** `PcscRateLimitMs=0` = max speed; `=50` if a reader throws communication errors.

## Dependencies

**Runtime:** Qt 6.12 (Core, Gui, Widgets, DBus, Concurrent, Sql), KDE Frameworks 6.33 (Config, CoreAddons, GuiAddons, I18n, KCMUtils, Notifications, Runner, Wallet, WidgetsAddons), PC/SC Lite, libportal-qt6, X11, ZXing-C++.

> `CMakeLists.txt` sets these minimum versions (`QT_MIN_VERSION`, `KF_MIN_VERSION`). What was deprecated up to them is not declared, so code that uses it does not compile.

**Build-time only:** ImageMagick 7 (`magick`, icon generation), optipng (optional optimization).

## Icon System

Icons follow the freedesktop.org hicolor theme. `scripts/generate-icon-sizes.sh` converts source 1000px PNGs (`src/shared/resources/models/`, 12 models) into 7 sizes (16/22/32/48/64/128/256) via the CMake `generate-icons` target; installed to `/usr/share/icons/hicolor/{SIZE}x{SIZE}/devices/`. No Qt resources — everything loads via `QIcon::fromTheme()`.

- **Naming:** `{brand}-{series}[{usb}][-{variant}][-nfc]` (no extension), e.g. `yubikey-5c-nfc`, `nitrokey-3c`; generic fallback `yubikey-oath`.
- **API:** `YubiKeyIconResolver::getIconName(deviceModel)` returns the theme name (FIPS shares the non-FIPS icon).
- Models: YubiKey (9), Nitrokey (3); extensible.

## Code Style

- **C++26** (`CMAKE_CXX_STANDARD 26`), modern Qt6/KF6, SOLID.
- **`QStringLiteral()` mandatory** — `QT_NO_CAST_FROM_ASCII` is enabled via `KDECompilerSettings` (`include(KDECompilerSettings)`), so bare ASCII→QString casts won't compile.
- **clang-tidy must pass with zero errors** (config in `.clang-tidy`): `bugprone-branch-clone` → use fallthrough for identical branches; `misc-const-correctness` → `const` if never modified.
- **`[[nodiscard]]`** required on `Result<T>` methods and critical getters.
- **CMake only**, absolute paths (no raw make/ninja invocation). Interface-based config (`ConfigurationProvider`), `Result<T>` error handling, smart pointers.
