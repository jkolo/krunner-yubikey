# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

# KRunner YubiKey OATH Plugin

YubiKey/Nitrokey OATH TOTP/HOTP codes in KRunner (KDE Plasma 6). A daemon reads the keys and answers KRunner over D-Bus; nothing of ours runs inside KRunner.

## Build & Install

```bash
cmake --preset clang-debug
cmake --build build-clang-debug -j$(nproc)
run0 cmake --install build-clang-debug
krunner --replace  # restart (NEVER killall)
```

**Verify installed artifacts:** `/usr/bin/yubikey-oath-daemon`, `/usr/share/krunner/dbusplugins/pl.jkolo.yubikey.oath.runner.desktop`, `/usr/lib/qt6/plugins/kf6/krunner/kcms/kcm_krunner_yubikey.so`. `/usr/lib/qt6/plugins/kf6/krunner/krunner_yubikey.so` must be gone: this plugin of version 2.6.0 has the same ID and wins over the `.desktop` file.

**Debug:** set `QT_LOGGING_RULES=pl.jkolo.yubikey.oath.*=true` for the daemon with `systemctl --user edit app-pl.jkolo.yubikey.oath.daemon.service`, then read its journal

**Daemon:** `systemctl --user {status,restart} app-pl.jkolo.yubikey.oath.daemon.service`, `journalctl --user-unit=app-pl.jkolo.yubikey.oath.daemon.service --follow`

> Naming note: classes/files use the `Oath*` prefix (post-v2.0.0 rename). The `YubiKey*` prefix survives only in: installed `.so`/binary names, the D-Bus service `pl.jkolo.yubikey.oath.*`, and config file `yubikey-oathrc`.

## Containerized Testing

```bash
scripts/run-tests-podman.sh                   # builds the image "test" on a clean Arch Linux and runs all tests in it
scripts/run-tests-podman.sh -R test_settings  # the arguments are for ctest
```

Shows whether the dependencies are complete. For everything else the tests are just as good outside, because they are isolated (see Testing). The pipeline uses the stage `builder` of the same `Containerfile`: `docs/CONTAINERS.md`, `docs/CI_CD.md`.

## Repository & Release

- **Dev origin:** GitLab `git@git.kolosowscy.pl:jkolo/krunner-yubikey-oath.git` (private)
- **Public mirror:** GitHub `github.com/jkolo/yubikey-oath-krunner` (auto-mirrored from GitLab; releases feed the AUR package `krunner-yubikey-oath`)
- **Tags:** `v{MAJOR}.{MINOR}.{PATCH}`

**Release steps:** bump version in `CMakeLists.txt` → update `CHANGELOG.md` → commit `chore: release version X.Y.Z` → `git tag -a vX.Y.Z` → push to GitLab (GitHub auto-mirrors) → create GitHub release manually, once the tag is there (generates tarball) → update AUR with new version + tarball SHA256. Details: `docs/CI_CD.md`.

## Architecture

**Source layout:** `src/shared/` (types, utils, config), `src/daemon/` (runner, services, oath, storage, pcsc, dbus objects, actions, ui, input, clipboard, utils, infrastructure), `src/config/` (KCM), `po/` (translations), `icons/`.

**Libraries** (all static): `yubikey_oath_shared` (what all parts have in common) ← `yubikey_oath_core` (the whole daemon except `main.cpp`, for the daemon and the tests). `yubikey_oath_core` leaves the PC/SC functions undefined: the daemon links `libpcsclite`, the tests bring their own.

### D-Bus Hierarchy

```
/pl/jkolo/yubikey/oath (Manager) → /devices/<id> (Device + DeviceSession)
/pl/jkolo/yubikey/oath/runner (org.kde.krunner1, only for KRunner)
```

One D-Bus object at `/devices/<id>` exposes **two interfaces** (split in v2.0.0):
- **pl.jkolo.yubikey.oath.Device** — hardware properties + OATH application ops (`ChangePassword`, `AddCredential`, `Forget`)
- **pl.jkolo.yubikey.oath.DeviceSession** — connection state + daemon config (`State`, `HasValidPassword`, `SavePassword`, `LastSeen`)

Daemon side: `OathDeviceObject` exposes both via two adaptors (`DeviceAdaptor` + `DeviceSessionAdaptor`) on the same object. What a key tells about itself (model, serial number, …) can get better known whenever it is plugged in, so clients have to follow `PropertiesChanged` for all of it. `InterfacesAdded` comes when the daemon gets to know a key, not when it is plugged in again. After "Forget", a key that is still plugged in is a new one.

Accounts have no objects: KRunner gets them as results, and `AddCredential` returns the name that the key has for the new account.

**Errors:** `SavePassword` and `ChangePassword` answer with a D-Bus error `pl.jkolo.yubikey.oath.Error.<Kind>` (see `OathError`), whose message is a translated text for the user.

**`Manager.ApiVersion`:** raise it if the settings window needs something from the daemon that an older one does not have. After an update, the old daemon goes on running until the user logs in again. The window then shows a message and does not change anything (`DevicesModel::isOutdated()`).

### Keys and Models


**Supported:** YubiKey (NEO, 4, 5), Nitrokey 3. A YubiKey Bio and a Security Key have no OATH application.

`OathDevice` (`src/daemon/oath/oath_device.{h,cpp}`) is a key of any brand in a reader. `OathDevice::open()` connects to it and asks what it is, which only a worker may do. It owns the `CardConnection` and a `YkOathSession`, which speaks the OATH protocol like a YubiKey. For a Nitrokey this is the subclass `NitrokeyOathSession`.

**Protocol differences:**

| Feature | YubiKey | Nitrokey 3 |
|---------|---------|------------|
| List of the credentials | CALCULATE ALL (0xA4), which also tells who requires a touch | LIST (0xA1) |
| LIST entries | type/algorithm, name | the same; from secrets app 4.11.0 (firmware 1.5) on also a properties byte at the end, if asked for with `01` |
| Rest of a long answer | SEND REMAINING (0xA5) | GET RESPONSE (0xC0) |
| OATH password | yes | none in released firmware (SET CODE and VALIDATE → 0x6D00) |
| Waits for a touch | at CALCULATE | at CALCULATE, at PUT of a credential that requires a touch, and at every DELETE |
| ID in SELECT (0x71) | the same until `ykman oath reset` | not stored, so another one at every SELECT, and none if the key has a PIN. The serial number is the ID instead, and keys that do not tell any all get the same one (`NitrokeyOathSession::idOf()`) |
| What it is | `readYubiKeyDetails()`: the Management application, or OTP | SELECT: 0x79 is the version of the secrets app, 0x8F the serial number (from 4.11.0 on). It does not tell its variant (3A, 3C, NFC) |
| SHA-512, touch | from some version on: `DeviceModel::supportsSha512()`, `supportsTouch()` | no SHA-512, always touch |

**⚠️ Gotchas:**
- **TAG_PROPERTY (0x78)** has no length: `78 02` correct, `78 01 02` wrong (→ 0x6A80).
- **SELECT and CALCULATE ALL** have the same instruction byte 0xA4; only the parameters after it differ.
- **0x6982** stands for a key that nobody has touched, but also for a locked one. SELECT tells whether there is a password, and `OathDevice::withCard()` enters it first, so afterwards 0x6982 means the touch. A wrong password is 0x6A80.
- **SELECT locks the key again**, so nothing may select an application between the password and the operation.
- **The card in a reader can be another one** than before without the daemon noticing. `OathDevice::withCard()` compares the ID from SELECT before it sends the password, and emits `cardReplaced()` if it is wrong or if the card has no OATH application.
- **An old Nitrokey on an NFC reader** answers SELECT like a YubiKey 4: version 4.x, no serial number. Only a second SELECT tells them apart (`isNitrokey()` in `oath_device.cpp`), and if that one gets lost, `OathDevice::open()` fails instead of guessing.
- **PUT on a YubiKey with firmware 4.0.1 to 4.3.4** also replaces an account whose name only begins like the new one (`DeviceModel::overwritesLongerNames()`), so `OathDevice::addCredential()` refuses such names (`NameConflict`).
- **CALCULATE ALL** is only used for the list of the credentials. Its codes are thrown away: it calculates all of them with the time step of 30 seconds, and they would be too old later. A code always comes from CALCULATE (0xA2), on request.
- **The period** of a credential is part of its name on the key (`60/GitHub:user`), and nothing else tells it. `OathProtocol::nameWithPeriod()` also puts the usual one in front of a name that looks like that itself (`30/24/7 Support`).
- **Validity of a code** comes from the `OathProtocol::TimeStep` that was sent to the key, never from the time of the answer: the user may have needed long to touch the key.
- **A YubiKey NEO** has a firmware of its own (3.x), while its OATH application tells another version (below 3.0.0).

**`DeviceModel`** (`src/shared/types/device_model.{h,cpp}`) is one number: `0xSSVVPPFF` for a YubiKey, `0x83000000` for every Nitrokey 3. Brand, name, icon, applications and limits come from it. It is stored in the database and sent to the clients, so a code never gets another meaning.

**Same key, other ID:** a D-Bus path is made from the serial number, so there may be only one record for each. `DeviceRegistry::forgetOldIds()` removes the others and keeps the name that the user has chosen: when a key is connected, whose ID is the right one then, and when the daemon starts, because version 2.6.0 stored a second record after a reset. Then the one that was added last is right, because an old ID never comes back. The time of the last use does not tell it: the clock may have been put back.

**Names of keys:** the daemon only replaces a name that it has chosen itself (`hasDefaultName()` in `device_registry.cpp`), and only if it has found out the model or the serial number since.

**Add a brand:** codes, name and icon in `DeviceModel` → subclass of `YkOathSession` for its dialect and `readDetails()` → recognize it in `OathDevice::open()` → an emulator in `tests/mocks/`.

### Core Components

| Component | Location | Role |
|-----------|----------|------|
| `RunnerService` | `src/daemon/runner/runner_service.{h,cpp}` | what KRunner calls, see below |
| `KeyDialogs` | `src/daemon/ui/key_dialogs.{h,cpp}` | the windows for passwords, new accounts and deletions. They do what the user wants themselves |
| `OathDeviceManager` | `src/daemon/oath/oath_device_manager.{h,cpp}` | the keys in the readers: connects, tries again, lifetime of devices (`DeviceLease`) |
| `DeviceRegistry` | `src/daemon/services/device_registry.{h,cpp}` | all keys that the daemon knows, also those that are not plugged in. `devices()` and `device()` only read; the record changes when a key comes or goes, and with `rename()` and `forget()` |
| `CardReaderMonitor` | `src/daemon/pcsc/card_reader_monitor.{h,cpp}` | thread that watches the readers; signals `cardInserted()`, `cardRemoved()`, `pcscServiceLost()` |
| `CardConnection` | `src/daemon/pcsc/card_connection.{h,cpp}` | PC/SC context and handle of one card; gets a new connection after another application has reset the card; optional pause between commands |
| `YkOathSession` | `src/daemon/oath/yk_oath_session.{h,cpp}` | sends the OATH commands and reads the answers. **NOT thread-safe** |
| `OathProtocol` | `src/daemon/oath/oath_protocol.{h,cpp}` | functions that build commands and read answers, without any state |
| `CommandApdu`, `ResponseApdu`, `Tlv` | `src/daemon/oath/apdu.h`, `tlv.h` | the only places that know the bytes of a command and of a field |
| `readYubiKeyDetails()` | `src/daemon/oath/device_details.{h,cpp}` | model, firmware, serial number and form factor of a YubiKey. If an answer gets lost, `isComplete` is false and the database keeps what it knows |
| `OathError`, `OathResult<T>` | `src/daemon/oath_error.h` | why an operation has failed; `errorText()` (`src/daemon/ui/error_text.h`) makes a text for the user of it. `isAboutConnection()`: plugging the key in again can help, so who waits for a key goes on waiting |

### PC/SC Lock Management

Uses `SCARD_SHARE_SHARED` with **per-operation exclusive transactions** (RAII), so other apps (ykman) can access the card between operations. GnuPG only can with `disable-ccid` and `pcsc-shared` in `~/.gnupg/scdaemon.conf`.

**One PC/SC context for each user:** every `OathDevice` and the `CardReaderMonitor` establish their own. pcsc-lite locks a context for as long as a call that uses it lasts, also while `SCardGetStatusChange()` waits for a change or a key for a touch, so a shared context would make all other devices wait, too.

- **`CardConnection`** (`src/daemon/pcsc/card_connection.{h,cpp}`) owns context and handle. If another application has reset the card, `SCardBeginTransaction()` returns `SCARD_W_RESET_CARD` until the connection is replaced, which `beginTransaction()` does with a **new `SCardConnect()`**. Never use `SCardReconnect(SCARD_LEAVE_CARD)` for that: ykman turns the power of the card off when it disconnects, and that call then makes the card useless for all applications. If somebody else has done so already, `SCardConnect()` returns `SCARD_W_UNPOWERED_CARD`, and only a reset through a `SCARD_SHARE_DIRECT` connection helps. Nobody is told about a reset that happens during `SCardConnect()` itself, so `beginTransaction()` also checks power and protocol with `SCardStatus()`. No reset can happen during a transaction.
- **`CardTransaction`** (`src/daemon/pcsc/card_transaction.h`) is the guard for `beginTransaction()` and `endTransaction()`, which leaves the card as it is. `begun()` tells why there is no transaction, if there is none.

**Transaction scope:** one transaction per operation: `OathDevice::withCard()` begins the transaction → SELECT, which has to tell the ID of this device → password (`YkOathSession::unlock()`) → operation → ends the transaction. Sessions only send commands and know nothing of transactions.

**Touch timing:** the key keeps the worker thread waiting until somebody touches it. So `OathDevice::generateCode()` calls its callback right **before** the command, and `CodeCalculation` tells the main thread that the user is needed. An account that counts (HOTP) is different: a YubiKey does not tell that it requires a touch, so the request comes if there is no answer after 500 ms, as in `ykman`. Without a touch, the key gives up after about 15 seconds (`TouchTimeout`). If the limit of the user is longer, `CodeRequest` asks it again in the same state, so the countdown goes on. Not in the last 3 seconds, because nothing can stop a key that waits.

### Async Architecture

D-Bus is available <100ms after start; all PC/SC work runs off the D-Bus thread, so daemon startup and hot-plug never block.

- **`PcscWorkerPool`** (`src/daemon/infrastructure/`): `PcscWorkerPool::instance().submit(queue, operation, priority)`. Each key has a queue of its own, ordered by `Normal < UserInteraction`, and only one operation of it runs at a time. So however much waits for a busy key, its queue takes one thread, and the other keys go on working. **Everything that talks to a key goes through `OathDevice::queue()`**, which is why `OathDevice` has no mutex for the card (Debug builds check it). Each `OathDevice` has its own queue, also if the same key is plugged in again. As long as a key is being connected to, the name of its reader is the queue.
- **Errors while connecting or reading the accounts** are tried again after 1, 2, 4 … 30 seconds, as long as the card is in the reader. Not if the card is no key (`NotSupported`, also for cards that only speak T=0 or have no ID) or if the password is wrong. Only the first failure is a warning in the log: what gets a code of PC/SC or a status word only logs it for debugging, and who knows the operation reports it.
- **Several readers:** `OathDeviceManager::m_cards` has an entry for each card. A key that is in two readers (USB and NFC) is one device, and when one of them loses it, the daemon connects through the other one.
- **`DeviceState`** (`src/shared/types/`): enum `Disconnected → Connecting → Authenticating → FetchingCredentials → Ready ↔ Error`; helpers `deviceStateToString()` and `isDeviceStateTransitional()`. The D-Bus property `State` has the type `y`.
- **State machine:** `OathDevice::setState()` emits D-Bus `PropertiesChanged`; transitions happen on worker threads.
- **Services** (`src/daemon/services/`): `DeviceRegistry` (see above). `CredentialService` works in the background: `calculateCode()` returns a `CodeCalculation` with the signals `touchRequired()` and `finished()`, or the one that already runs for this account; `addCredential()` and `deleteCredential()` return a `QFuture` and ask for a touch themselves if the key needs one. It also remembers the accounts of the keys in the database, if the user wants that. `PasswordService` changes passwords and keeps them in the wallet, also with a `QFuture`. `OathDBusService` puts all of it together, and `ActionTools` is the list of these parts for everybody who needs several.

### Threads and Lifetime

- **Devices** can disappear at any time. A worker needs a `DeviceLease` from `OathDeviceManager::acquireDevice()` for the **whole** operation. In the main thread, the pointer from `getDevice()` is only valid until control returns to the event loop. The daemon has no nested event loops, and it has to stay like that. A key that comes back gets a **new** `OathDevice` with the same ID, so compare instances, not IDs, to find out if it is still the same one.
- **Main thread:** never waits for a card or for KWallet, because another application or the user can take any length of time. `OathDevice::credentials()` and the other getters do not wait either.
- **Password of a key that was plugged in:** comes from KWallet (`PasswordService::unlock()`). Until then the state is below `FetchingCredentials`, and `CredentialService` refuses requests with `NotReady`. `OathDevice::suggestPassword()` never replaces a password that the user has entered meanwhile.
- **"Forget"** deletes the record and the password and then connects to the key again if it is still plugged in, so it comes back as a new one. An operation that is still going on for the old `OathDevice` does not store its password any more (`PasswordService::m_timesForgotten`).
- **D-Bus objects and dialogs** can be gone when a worker finishes: capture a `QPointer` and use it in the main thread only.
- **`OathDatabase`:** main thread only (a Qt rule for SQL connections). Workers hand their writes over with `QMetaObject::invokeMethod(m_database, …)`.
- **`SecretStorage`:** has a thread of its own, in which KWallet lives, and does one thing after the other. Its methods can be called in any thread and return a `QFuture`. With `Caller::Daemon`, a user who has refused to open the wallet is not asked again until somebody has opened it, or until they want something themselves that needs it (`Caller::User`).
- **Shutdown:** the destructor of `OathDBusService` removes the D-Bus objects, the actions and the notifications, and then calls `OathDeviceManager::cleanup()`. That stops the monitor, disconnects all devices and waits for all workers, before anything that they use is destroyed. Passwords that a key has just accepted still get stored. SIGTERM (`systemctl stop`, logout) starts it: `main()` blocks the signal in all threads except for one that waits for it, calls `quit()` and ends the process after 3 seconds, whatever still runs. `SCardCancel()` cannot interrupt a command or the wait for a transaction, and nothing can interrupt KWallet.

### Domain Models

**`OathCredential`** (`src/shared/types/oath_credential.h`): an account as the key lists it, plain data. `OathCredentialData`: what it takes to add one. `accountLabel()` (`src/daemon/ui/account_label.h`) makes the name for the user from it, for results and notifications alike.

### Settings Window (`src/config/`)

- **`OathKcm`**: a `KQuickManagedConfigModule`, installed to `kf6/krunner/kcms/`, with the two properties `settings` (`OathSettings`) and `devices` (`DevicesModel`). KRunner loads it with the description of the runner, whose ID is another one, so the constructor passes the description of its own file on. Otherwise the base class would not find `ui/main.qml`.
- **`DevicesModel`**: the keys, straight from the D-Bus objects of the daemon. All calls are asynchronous. Each key does one thing at a time (`isBusy`); its `problem` stays until the user closes it or starts something else. `finished()` comes when both are known, but the new state of the key (`status`, `needsPassword`) can still follow.
- **`ui/`** (QML, Kirigami): `KeyDelegate` is a key in the list and loads its dialogs, which are all a `KeyDialog`. `Options` has a control for each setting.

Easy to get wrong:
- `applicationWindow()`, with which Kirigami finds the window for a dialog, does not exist in a settings module. So `KeyDialog` sets its `parent`.
- Texts need a `KI18nContext` with our domain. The plain `i18n()` of a settings module looks into the catalog with the name of the module, which does not exist.
- Qt does not give away the names of password fields to screen readers, so `PasswordInput` also sets the description.
- The spin box of the desktop style assigns to its own `value` while the user types, which destroys a binding there. So `OptionSeconds` has a `Binding` element.
- A button that disappears or gets disabled takes the keyboard focus with it. `KeyList` then moves it on, but not while a dialog is open, which gives it back itself.
- The daemon can keep a call waiting for as long as KWallet waits for the user, so no call of `DevicesModel` has a time limit.
- A setting that the window does not show must be removed from the `OathSettings` in `OathKcm`, or else "Defaults" resets it unnoticed.

### Storage

- **`OathDatabase`** (`src/daemon/storage/oath_database.{h,cpp}`): SQLite at `~/.local/share/krunner-yubikey/devices.db`; tables `devices`, `credentials` (deleted together with their device). **Main thread only.** The tables are those of version 2.6.0, so that the user can go back to it (`test_oath_database` compares them with `tests/fixtures/devices-2.6.0.sql`, which that version has written). Raise `SCHEMA_VERSION` (`PRAGMA user_version`) with every change of them.
- **`SecretStorage`** (`src/daemon/storage/secret_storage.{h,cpp}`): KWallet, folder "YubiKey OATH Application" with a password for each key and the token of the portal; uses `SecureMemory::SecureString`.

### Security Features

- **`SecureMemory::SecureString`** (`src/daemon/utils/secure_memory.h`): `OathDevice::m_password` (declared in `oath_device.h`) wipes memory on destruction, as far as that is possible: Qt, D-Bus and KWallet make copies of their own. Read it with `password()`, which returns a copy, because another thread can set a new one at any time.
- **Configurable rate limiting** (`CardConnection`): optional delay between APDUs (default 0). Set `PcscRateLimitMs=50` for flaky readers.
- **Automatic PC/SC service recovery**: when `pcscd` stops, `CardReaderMonitor` emits `pcscServiceLost()` once, and `OathDeviceManager` disconnects all devices. The monitor then tries to get a new context every second and emits `cardInserted()` for every card it finds, so keys that stayed plugged in are connected to again. It waits in the same way if `pcscd` does not run yet when the daemon starts.

### KRunner (`src/daemon/runner/`)

`match_provider` is a pure function: query, keys and settings → results. `RunnerSearch` collects what it needs and waits for the keys if it has to. `RunnerService` is the D-Bus object.

- **`Match()`** never asks KWallet, never writes to the database and never logs the query. It answers at once, except if a key is being connected to or read, if the daemon has just started and has not looked at the readers yet, or if the settings want codes in the results: then it waits for a second at most. KRunner cannot refresh a result later, so what is missing then is left out. A new search of the same program ends its last one.
- **Codes:** only calculated when the user chooses an account, or for the results if the settings say so. Never for the results if the account counts (HOTP), requires a touch, or if the key does not tell whether it does (`DeviceModel::tellsTouch()`).
- **IDs of results** (`yubikey_<keyId>_<name>`, `add-oath-to-<publicId>`, `yubikey_password_error_<keyId>`) are in the usage statistics of KRunner, so never change them. The name of the runner, `krunner_yubikey`, is in its favorites.
- **`Run()`** gets the activation token right before it, and with that a window of ours may take the focus. The token only counts for the program that has sent it. Typing starts 100 ms later at the earliest, because the window of KRunner has to close first.
- **The `.desktop` file** needs `X-Plasma-API=DBus2`: without it KRunner takes it for a C++ plugin. With it, KRunner calls `Config()` when it starts, which starts the daemon long before the first search.

### Actions of the User (`src/daemon/actions/`)

`ActionController::start(Copy | Type, deviceId, credentialName)` runs one `CodeRequest` for each key. A new one cancels the last one of that key.

- **`ActionTools`**: the parts of the daemon that actions, windows, searches and D-Bus objects work with. A plain struct of pointers, made by `OathDBusService::tools()`.
- **`CodeRequest`**: calculate → (wait for the key) → (wait for a touch) → copy, or wait for modifier keys and type. Each step has a scope object (`enterState()`), to which all connections and timers of the step belong, so nothing of an earlier step can come late. `cancel()` works in every step. The time limits are here and not in the notifications, because those can be switched off.
- **Waiting for the key**: a request for the key appears only if the key is not there. If it is still being read, the daemon waits silently. After a communication error with the key still in place, it waits 2 seconds to see if the key is being removed, and then tells the error.
- **Key in use**: if the key has not got the command after 20 seconds, because another application uses it, the request ends with a message. Nobody expects the code any more then, and the focus may be in another window.
- **After "Cancel"** the key still waits for the touch, because nothing can interrupt `SCardTransmit()`. Who starts the same account again joins that calculation, so one touch is enough and the counter of a HOTP account moves on by one only. Who starts another account is asked for a touch at once, because the key does nothing else before it.
- **`CodeCalculation::giveUp()`**: a calculation that nobody wants any more does not get its command. Worker and main thread decide that with one atomic step (`tryEnter()`), so a calculation is either left out or can be joined, never both.
- **Typing that fails** (no permission, portal problem, not done after 30 seconds, modifier keys held for 15 seconds) copies the code and tells the reason.

**`Notifier`** is the only place that shows notifications, with `KNotification`. Each kind is an event in `src/daemon/krunner_yubikey.notifyrc`, which also sets the urgency: critical ones come through "Do not disturb". `askFor…()` return a `Countdown`; destroying it closes the notification. Facts about Plasma 6.8 and KNotification 6.33 that are easy to get wrong:
- Plasma refuses a notification that repeats the last one (same title, text, icon and buttons) within a second. A refused first one never appears, so the next code updates the open notification, and a repeated question waits for a second.
- `KNotification::close()` has no effect until the desktop has answered, so `closeNotification()` tries again.
- `KNotification` sends a changed text only 100 ms later. If the notification is being closed by then, the desktop shows it again for good, so `closeNotification()` waits for 150 ms first.
- A critical notification stays on the screen until the program closes it.
- `closed()` does not mean that the user has cancelled, only the button does.

### Input (`src/daemon/input/`)

- **`PortalKeyboard`**: RemoteDesktop portal over QtDBus, without libportal. `type()` returns a future; cancel it if the code must not be typed any more. The portal gets characters (keysyms), so the keyboard layout does not matter. Nothing blocks: texts wait in a queue while the session opens. `PortalSession` is the conversation with the portal.
- **Session:** stays open with `PersistPortalSession` (default), otherwise each text gets a new one. Nobody tells if it has ended because the portal has crashed, so a text that fails at its first character gets a new session if the old one had been idle. Each session needs a path of its own, or else closing the old one hits the new one. It is opened beforehand when the first key is connected, but only if there is a restore token, or else the user would be asked without a reason. The token is in KWallet.
- **`ModifierKeys`** / `DesktopModifierKeys`: which modifier keys the user holds (`KModifierKeyInfo`, from KWin). Keys that are released within 50 ms are not mentioned.

## Design Patterns

- **One device class, one session class for each dialect:** what differs between the brands is in `DeviceModel` (data) and in the sessions (commands), and nowhere else.
- **Kinds of errors instead of texts:** everything below the D-Bus objects and dialogs returns an `OathError`. Only `errorText()` makes a translated text of it, so no code ever compares texts.

## i18n & Logging

- **i18n:** KDE `i18n()` NOT Qt `tr()` — `i18n("text")`, `i18n("Device %1", name)`, `i18np("1 item", "%1 items", n)`. Catalogs in `po/<language>/yubikey_oath.po`; the Polish one is complete. After every change of a text run `scripts/messages.sh`, which updates the catalogs and prints what is missing. The domain comes from `TRANSLATION_DOMAIN` in `src/CMakeLists.txt`; never call `setApplicationDomain()` in the KCM, because KRunner and System Settings load it.
- **Logging:** per-module Qt categories with a "Log" suffix to avoid name clashes (`OathDaemonLog`, `TextInputLog`, …). They begin with `pl.jkolo.yubikey.oath.daemon.`. A log never contains codes, secrets, passwords, queries or activation tokens, and not even their length.

## Testing

**Framework:** Qt Test. The tests link `yubikey_oath_core`, so a new test needs one line in `tests/CMakeLists.txt`. See `TEST_IMPLEMENTATION.md`.

**Run:** `ctest --test-dir build-clang-debug --output-on-failure` (single: `-R test_oath_device`), or in a container (see above).

**Isolation:** every test links the object library `test_environment`. `tests/helpers/isolation.cpp` runs before `main()` and gives the test directories of its own, no screen, no keyboard, no message bus and no `pcscd`, and `tests/mocks/virtual_pcsc.cpp` contains its PC/SC functions. So `ctest` never touches the session, the wallet or the key of whoever runs it. A test that needs a message bus starts one with `PrivateSession` (`tests/helpers/private_session.h`).

**Whole daemon in a test:** derive from `DaemonTest` (`tests/helpers/daemon_test.h`), as `test_oath_dbus_service` and `test_add_credential` do. Each test function starts with a running daemon; `connectKey({{.name = "GitHub:user"}})` plugs in an emulated key, `choose(account, action)` does what the user does in KRunner, `callRunner()` and `call()` send D-Bus calls like a client, `m_notifications->open()` and `texts()` tell what the user sees and has seen, `m_wallet` and `m_kwin` stand in for KWallet and KWin, `HeldAnswers` keeps back the answers of a key so that something can happen in the meantime, and `restartWithoutDatabase()` shows what still works then. `FakeWindowSystem` (`tests/mocks/`) tells which window has asked for the focus, and with which token.

**Finished daemon in a process of its own:** `DaemonProcess` (`tests/helpers/daemon_process.h`), with the module `tests/fakes/fake_pcsc.cpp` in place of `pcscd`. For start and end of the program (`test_daemon_process`) and for its clients (`test_kcm`, `test_krunner`).

**Everything at once:** `test_load` does 200 things in a random order with two keys and three readers. Run it with `LOAD_ROUNDS=24` and with the sanitizers (see `TEST_IMPLEMENTATION.md`) after changes to threads or lifetimes.

**Settings window:** `test_kcm` opens it like KRunner does and uses it like somebody with a screen reader and a keyboard, through `QAccessible`. It fails on every warning of the QML engine. `check_qml` runs `qmllint`. `OldDaemon` (`tests/fakes/`) is a daemon without `ApiVersion`. `test_translations` checks the Polish texts of the QML and of the C++ part.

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

**Config file:** `~/.config/yubikey-oathrc` (KConfig, group `General`). `src/shared/config/oath_settings.kcfg` describes every setting with its default, limits and meaning. KConfig generates the class `OathSettings` from it (`#include "oath_settings.h"`). The keys are in the files of the users, so never rename them.

- **`LiveSettings`** (`src/shared/config/live_settings.h`) = `OathSettings` that follow the file. The daemon uses it. Every setting has a signal, for example `enableCredentialsCacheChanged()`. Values can change whenever the event loop runs, so give copies to workers.
- **Settings window:** a new setting needs a control in `src/config/ui/Options.qml`.
- **Only in the file, not in the settings window:** `PersistPortalSession` and `PcscRateLimitMs` (0 = full speed, 50 if a reader reports communication errors).

## Dependencies

**Runtime:** Qt 6.12 (Core, Gui, Widgets, DBus, Concurrent, Qml, Sql), KDE Frameworks 6.33 (Config, CoreAddons, GuiAddons, I18n, KCMUtils, Kirigami, Notifications, Wallet, WidgetsAddons, WindowSystem), PC/SC Lite, ZXing-C++. KRunner itself is only linked by the tests (`test_krunner`).

> `CMakeLists.txt` sets these minimum versions (`QT_MIN_VERSION`, `KF_MIN_VERSION`). What was deprecated up to them is not declared, so code that uses it does not compile.

## Icon System

`icons/hicolor/` is installed as it is, into the theme hicolor. No Qt resources — everything loads via `QIcon::fromTheme()`. `scripts/generate-icon-sizes.sh` (needs ImageMagick 7) makes the 7 sizes from the pictures in `icons/source/` (1000 px, 9 models): run it after a change there and commit both.

- **Naming:** `{brand}-{series}[{usb}][-{variant}][-nfc]` (no extension), e.g. `yubikey-5c-nfc`, `nitrokey-3a`; generic fallback `yubikey-oath`.
- **API:** `DeviceModel::iconName()` returns the theme name (FIPS shares the non-FIPS icon).
- Models: YubiKey (8), Nitrokey (1, because a Nitrokey 3 does not tell its variant); extensible.

## Code Style

- **C++26** (`CMAKE_CXX_STANDARD 26`), modern Qt6/KF6, SOLID.
- **`QStringLiteral()` mandatory** — `QT_NO_CAST_FROM_ASCII` is enabled via `KDECompilerSettings` (`include(KDECompilerSettings)`), so bare ASCII→QString casts won't compile.
- **clang-tidy must pass with zero errors** for `src/`: `cmake --preset clang-tidy && cmake --build --preset clang-tidy -j$(nproc)`; the pipeline checks it, too. `.clang-tidy` says why a check is switched off. No `NOLINT` without a reason next to it.
- **`[[nodiscard]]`** for everything that returns an `OathResult<T>` and for critical getters.
- **CMake only**, absolute paths (no raw make/ninja invocation). `std::expected` for errors, smart pointers.
