# Changelog

All notable changes to KRunner YubiKey OATH Plugin will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [3.0.1] - 2027-01-02

The code is shorter and easier to read. KRunner and the settings window work as in 3.0.0. Only programs that read the keys over D-Bus can
notice a change:

### Fixed

- **D-Bus:** the `State` of a key has the type `y` everywhere now. `GetManagedObjects`, `InterfacesAdded` and `PropertiesChanged` sent an
  `i`, contrary to the description of the interface.

## [3.0.0] - 2027-01-02

KRunner now gets its results straight from the daemon, the settings window is new, and accounts that count their codes (HOTP) or use
an unusual period work. Needs Plasma 6.8 on Wayland: version 2.6.0 is the last one for older versions and for X11. Accounts, passwords and
settings stay.

**After the update** log in again, or run
`systemctl --user daemon-reload && systemctl --user restart app-pl.jkolo.yubikey.oath.daemon.service plasma-krunner.service`.

### Fixed

- **Dead "Add OATH to…" dialog and daemon crash** — since 2.6.0 the dialog was created on a PC/SC
  worker thread, which has no event loop. It showed up late, its fields did not react, "Scan QR" and
  "Cancel" did nothing, and the daemon crashed once that thread had expired. The dialog is created on
  the GUI thread again; writing to the key stays in the background.
- **"Add OATH to…" for a disconnected device** silently did nothing, although KRunner promises to wait
  for the connection. It opens the dialog again.
- **Pressing Enter again while a credential was being saved** crashed the daemon and wrote the
  credential twice. The fields could still be changed at that time as well, but the changes were lost;
  now they are locked.
- **Closing the "Add OATH to…" dialog** now cancels the save, unless writing has already started. The
  dialog was only hidden, so one that was waiting for a device wrote the credential as soon as the
  device was plugged in. "Cancel" can now be clicked while the dialog is waiting, too.
- **Existing credential silently overwritten** by a new one of the same name if the device was plugged in
  after clicking "Add to YubiKey", if its credentials could not be read, if the period was not
  30 seconds, or if the name was longer than the 64 bytes that a device stores. The dialog now asks the
  device right before writing and refuses to overwrite.
- **Password-protected device plugged in after clicking "Add to YubiKey"** was refused with
  "Authentication required". The dialog now waits until the password has been loaded.
- **Daemon frozen while another application used a device** — this happened while a new credential waited
  for the device, right after it had been written, and while a code was generated after a reconnect. Now
  nothing in the main thread waits for a device, and devices do not wait for each other any more.
- **Crash or wrong device after a quick replug** — a device that was removed and plugged in again during an
  operation was replaced while the operation still used it. It could also stay connected without working
  until it was plugged in once more, because the daemon had missed that it was replaced.
- **Device not noticed** if it was plugged in at the moment between two checks of the readers, or if `pcscd`
  started after the daemon. Devices are also ready sooner after the daemon has started, because their
  commands no longer wait for the thread that checks the readers.
- **Crash or unusable device if it was plugged in while the daemon started**, because the daemon could
  connect to it twice at the same time.
- **Crash on shutdown** with a connected device, for example on logout from an X11 session. The daemon now
  waits up to 3 seconds for requests that still use a device. When systemd stopped it, which is what a logout
  does, it even ended in the middle of a request, for example after it had changed the password of a key and
  before it had saved the new one in KWallet.
- **No accounts in KRunner for a key that was just plugged in**, until it was plugged in again. If KRunner was busy
  at that moment, for example right after the login, it missed that the accounts had been read.
- **First change of a setting ignored until the next login**, because the daemon and KRunner only noticed changes of a
  file that already existed when they started.
- **Names of accounts stayed on the disk** if the cache for them was switched off while the daemon did not run. If it was
  running, KRunner still offered the accounts of keys that were not plugged in; and after the cache had been switched on, it
  stayed empty until the accounts were read again.
- **Crashes when several things happened at once**: "Forget" while a password was being checked, a password
  that was replaced during a request, KWallet used by two requests, and a password change that was stored
  while the device list was read. "Forget" now also removes a password that is being saved at that moment.
- **Stored device password not found** after KWallet had closed the wallet, until the daemon was restarted.
- **Daemon crash on accounts that count their codes** (HOTP), as soon as a code was needed. Their codes do not
  expire, so the notification no longer counts down for them.
- **Wrong codes for accounts with a period other than 30 seconds** on a YubiKey, after an account had been
  deleted, or added in the dialog.
- **Wrong codes for an account from a QR code** with a period above 300 seconds or a counter above 999999. The dialog
  changed both to its own limit without a word.
- **Wrong codes for an account whose name begins with a number and a slash**, such as "24/7 Support", which was taken for
  a period of 24 seconds. An account that is on a key already has to be added again.
- **Wrong codes after `AddCredential` with an unknown algorithm**, which the daemon took for SHA1. It is an error now.
- **Expired code shown as a fresh one** if the key had waited long for a touch. The validity now starts when the
  key is asked, and the notification tells when the code has expired. It used to count the extra time for which
  it stays on the screen, too.
- **Notification with a code stayed on the screen** until it was closed by hand. Plasma refuses a notification that
  repeats the last one within a second, and the daemon then forgot the one that it had shown.
- **No accounts shown for a Nitrokey that holds about ten or more** — the daemon asked for the second part of
  a long list with a command that only YubiKeys know.
- **Saved passwords on a Nitrokey shown as accounts**, although they never give a code.
- **Accounts on a Nitrokey with firmware older than 1.5** lost the last letter of their names. So they gave no
  codes, and adding an account silently overwrote one that already had the same name.
- **A key that accepts every password was trusted**, because the daemon did not check whether it knows the
  password, too. Now it is refused, and the password is not saved.
- **Names of keys were lost** each time a key was plugged in. The daemon now only replaces a name that it has
  chosen itself, and only if it has found out the model or the serial number since.
- **Key unusable after another program had reset it**, as `ykman` does each time it ends: every request failed
  until the key was plugged in again. If that happened while the daemon connected to a new key, the key was not
  recognized at all. The daemon now opens a new connection, and other programs can still use the key as well.
- **Wrong code or daemon crash with keys that answer in an unusual way**: the highest bit of the value was not left
  out as RFC 4226 demands, and a damaged key that claimed to use 32 digits or more caused a division by zero.
- **Codes in the debug log**: with debug messages switched on, the log contained the text of each notification and
  so the code in it. It also gave away the length of passwords and secrets, and wrong characters of a secret.
- **Password of a key could not be changed or removed** once it had one. The daemon entered the old password
  correctly, but then made the key forget that before it set the new one.
- **Code of the old account copied** after an account had been deleted or overwritten and added again under the
  same name, until the old code expired.
- **Accounts with long secrets could not be added** if the secret had more than 64 bytes, or 128 with SHA-512. A key
  only takes the hash of such a secret, which gives the same codes.
- **Accounts with long names**: a name that is too long for a key could be cut in the middle of a letter, and then the
  account gave no codes and could not be deleted. On a Nitrokey, accounts with names of 128 bytes or more gave no codes.
- **Names of HOTP accounts that begin with a number and a slash** were shown without them.
- **Another key in the same reader**, for example on an NFC reader, got the requests for the one before it: it could learn
  that key's password, and accounts could be added or deleted on the wrong key. Every request now checks first which key it is.
- **Key did not show up after `ykman oath reset`** if the daemon had known it before, until it was forgotten in the settings.
  Entries that earlier versions have left behind for such a key are removed. The name that you have given it stays.
- **Nitrokey 3 with firmware older than 1.5** was listed as a new key each time it was plugged in, and not at all if it has a
  PIN. Two such keys now count as one, because nothing tells them apart. Entries of earlier versions stay in the settings until
  you forget them.
- **Account overwritten although its name was different**: a YubiKey with firmware 4.0.1 to 4.3.4 also replaces an account whose
  name only begins like the new one. The daemon now refuses such a name, as `ykman` does. `AddCredential` also replaced an
  account that only had the same first 64 bytes in its name.
- **Damaged key whose answer never ends** no longer keeps a thread of the daemon busy for good.
- **"Password required" for keys that had accepted the password** but hold no accounts.
- **Right password forgotten** after somebody had entered a wrong one, or if an older one was in KWallet and the user had to
  unlock the wallet first.
- **KWallet asked for its password right after the login**, although no key was plugged in, if a known key has a password.
- **Request sent to a key right after it was plugged in** could fail with "Password required", although KWallet has the password.
  The daemon now says that the key is not ready yet.
- **Password set, changed or removed by another program** was not noticed, and the key then showed no accounts.
- **Refusal of KWallet to save a password** was reported as a wrong password. The daemon now uses the password until
  the key is unplugged, and tells that it could not be saved.
- **Deleted account came back** if it was the only one of a key and the accounts were remembered on the disk. An
  account that was added in the first five seconds after the key had been plugged in was not remembered.
- **Errors without a reason**: a key that nobody had touched, a missing password or an account that another program had
  deleted gave messages such as "OATH_ERROR_PASSWORD_REQUIRED". A Nitrokey 3 now says that it knows no passwords, and a
  YubiKey NEO that it is full.
- **Nitrokeys shown as YubiKeys** while they were unplugged. The daemon also guessed the variant of a Nitrokey 3 from a
  version that says nothing about it, so its name could change to "Nitrokey 3C NFC". It is called "Nitrokey 3" now. A name
  that you have chosen stays.
- **Model and serial number of a YubiKey** are known even if OTP is switched off on it, and Nano, 5Ci and FIPS models are
  told apart from the others.
- **System Settings showed what the daemon had known about a key before** it was plugged in, until the daemon was restarted.
- **"Add OATH to…" dialog offered what the chosen key cannot do**. A Nitrokey stored an account with SHA-512 and then never
  gave a code for it. The dialog and `AddCredential` now follow the limits of `ykman`.
- **QR codes with unusual names**: a percent sign or a plus was read in the wrong way.
- **"Cancel" in the request for a touch did not cancel**: the code still got into the clipboard after the touch.
- **The time limit for a touch** did not work for accounts that were started in KRunner.
- **Keys gave up before the time limit for a touch**: a YubiKey only waits for about 15 seconds, whatever the settings say. The
  daemon now asks it again until your own limit is over. With the value 0, the key still decides, and the settings say so.
- **No message when something went wrong**: nobody told you that the key had not been touched, that it needs a password, or that a
  code could not be typed. Now a notification names the reason, and that the code is in the clipboard instead.
- **Daemon frozen for up to 15 seconds** while you held Shift, Ctrl or Alt, and for up to 30 seconds while the desktop asked for the
  permission to type.
- **Codes typed wrongly with keyboard layouts** on which the digits need Shift, for example the French one.
- **Modifier keys held for too long**: the code was lost. It is copied now.
- **No request for a touch for HOTP accounts** that require one, although the key was blinking.
- **Notifications exchanged their buttons and icons** if two of them were on the screen, and some stayed there after the daemon had
  stopped. Switching them off in the System Settings had no effect.
- **Code typed into the wrong window**: while another application used the key, the daemon waited silently without a limit, and typed the
  code whenever the key was free again. Now it gives up after 20 seconds and tells the reason.
- **No codes after another program had removed the password of a key**, until the key was plugged in again.
- **Waiting for a key ended too early** if you took the key away again before it had given the code.
- **Secrets in groups**, as many services show them ("JBSW Y3DP …"), are accepted, also with hyphens.
- Scanning a QR code switched off "Require physical touch", and so did a key in the list that cannot wait for a touch.
- The pause for unreliable readers (`PcscRateLimitMs`) did not yet work while the daemon found out what a key is.
- "Add OATH to…" dialog: the label "Initial Counter:" was shown for TOTP, without its field; and the text
  "Waiting for device connection......" had twice as many dots as intended.
- The "Credential Added" notification shows the credential name instead of `(I18N_ARGUMENT_MISSING)`.
- Polish translation: the settings window and many error messages were still in English.
- KRunner and System Settings could show their own texts in English, because our plugins took the translations away
  from the program that had loaded them.
- **Crashes of KRunner**: our plugin used the same data in two threads at once, and a password window in the wrong one. It is
  gone, see "Changed".
- **"Add OATH to…" on top of the results for words such as "address"**. It now needs a whole word: add, oath, totp or hotp, or
  one in your language.
- **Codes calculated after every letter** for all accounts that matched. With codes in the results, some only showed "⏳"
  and never changed.
- **Accounts missing in KRunner** if their names only differed in capital letters, or in the way in which D-Bus writes their
  special characters.
- **Nitrokey 3 waited silently for a touch** when an account was deleted, or added with "Require physical touch", and the error after
  15 seconds did not explain it. Now a notification asks for the touch.
- **Daemon frozen while it scanned the screen for a QR code**, for up to 30 seconds. The scan also failed with some kinds of pictures that
  KWin delivers, and if KWin paused for longer than a second.
- **KRunner blocked by the question whether to delete an account**, which also called a Nitrokey a YubiKey.
- **Time at which a key was last seen** did not change in an open settings window.
- **"Forget" in the settings** asks before it does anything, and the key only disappears from the list when the daemon has
  forgotten it.
- **Settings window without mouse**: the list of keys can now be used with the keyboard and with a screen reader.
- **Settings window froze** while the daemon was busy or started. It also changed the password of a key without showing that
  this takes time.
- **"Defaults" in the settings** also reset `PcscRateLimitMs` and `PersistPortalSession`, which the window does not show.
- **Everything had to wait for a single busy key**, if several requests for it were waiting. Each key now has a queue of its own.
- **Key that could not be read at the first attempt** stayed unusable until it was plugged in again. The daemon now tries again as long
  as the key is there, with longer and longer pauses.
- **Key on an NFC reader and plugged in at the same time** disappeared when one of the two lost it.
- **Key plugged in right after "Forget"** was not noticed. If it is still plugged in, it now comes back at once as a new key, and the
  settings say so before.
- **Daemon frozen while KWallet waited for its password**, for example after "Forget". If you refuse to unlock the wallet, the daemon does
  not ask again until you do something that needs it, or have unlocked it for another program.
- **Permission to type codes was asked for again** although it was stored, if the wallet was still locked when the key was plugged in.
- **"Forget" asked for the wallet** even for a key without a password.

### Removed

- Support for X11, because Plasma 6.8 has no session for it any more.
- The D-Bus objects of single accounts with their interface `pl.jkolo.yubikey.oath.Credential`, and the signals `CredentialAdded` and
  `CredentialRemoved` of `Device`. Scripts that used them do not work any more. Keys still have objects.
- The plugin `krunner_yubikey.so`, see "Changed".

### Changed

- KRunner asks the daemon for its results over D-Bus, so nothing of this program runs inside KRunner any more. Your favorites and the order of
  the results stay. After the update, KRunner has to be restarted once, or you log in again. A package manager removes the old plugin. If you
  have installed this program with `cmake --install`, delete `/usr/lib/qt6/plugins/kf6/krunner/krunner_yubikey.so` yourself (the folder depends
  on your distribution), because KRunner prefers it to the daemon.
- A code is calculated when you choose an account. If codes are shown in the results, KRunner waits for the key for a second at most, and
  leaves out the codes that are missing then. A code is used again until it expires.
- The daemon opens the windows for passwords, new accounts and deletions. The question before a deletion shows the name as the key has
  stored it, for example "GitHub:alice".
- Accounts that are remembered on the disk appear while their key is still being read.
- An account without an issuer is shown as "alice" and no longer as "alice (alice)".
- If the key of an account is gone when you choose it, the daemon waits for this key. It no longer takes an account of the same name from
  another one, which would give a wrong code.
- `AddCredential` returns the name that the key has for the new account, and no longer the path of an object.
- Notifications have several kinds, which you can switch on and off one by one in the System Settings: codes, requests for a touch, for a key
  and for released modifier keys, problems, and information.
- There is no notification any more after you have cancelled something.
- A new action for a key replaces the one that still waits for it.
- Qt 6.12 and KDE Frameworks 6.33 are the oldest versions that work now.
- The code is licensed under GPL-3.0-or-later. The source files used to say GPL-2.0-or-later, the package 3.0.
- `SavePassword` and `ChangePassword` answer with a D-Bus error `pl.jkolo.yubikey.oath.Error.*` that tells the reason, and
  no longer with `false`.
- `CredentialSaveRateLimit` in `yubikey-oathrc` has no effect any more.
- Values in `yubikey-oathrc` that the settings window does not offer, such as a touch timeout of 100 seconds, count as the
  nearest possible one.
- The settings window is new and follows the style of Plasma. It tells if the daemon does not run, and if the one from before an
  update still runs. In that case keys can be changed there again after the next login.
- Nitrokeys are no longer offered a password, because they do not support it.
- New dependencies: Kirigami and qqc2-desktop-style.
- KConfigWidgets, KWayland, libportal, libX11, libxkbcommon and libXtst are no direct dependencies any more.
- Building does not need ImageMagick any more, because the finished icons are part of the sources.

## [2.6.0] - 2026-06-23

Code-review round 2: correctness, thread-safety and security hardening across the daemon,
KRunner plugin and KCM.

### Fixed

- **No reconnect prompt on offline activation** — activating a credential while its device was
  unplugged (or still initializing right after re-plugging) failed silently with no notification.
  The reconnect workflow (insert-device prompt + deferred auto-execute once the device is Ready)
  was unreachable from the KRunner activation path; it is now armed via a device-readiness gate in
  the credential D-Bus object, so the code is delivered automatically without a second attempt.
- **Device use-after-free** on hot-unplug / "Forget" during async operations — devices are now
  reference-counted via an RAII `DeviceLease`, with destruction deferred to the manager thread.
- **Portal RemoteDesktop session** use-after-free and memory leak on the 30s create/start timeout
  (shared state + `abandoned` flag + `GCancellable`).
- **Dangling `OathManagerProxy` singleton** after plugin reload (no longer parented to a transient host; `s_instance` reset).
- **Credential cache data race** (`m_credentials`) and TOCTOU update guard (now `std::atomic`).
- **`OathDeviceManager` state races**: reader map and `onCardRemoved` now guarded by the device mutex;
  bounded worker-pool drain on `pcscd` loss before releasing the PC/SC context.
- **KRunner deduplication** dropping same-named credentials from different devices (match id now includes the device).
- **Nitrokey**: unauthenticated device no longer reported as "Touch required"; locale-independent error codes.
- **YubiKey 5 FIPS** no longer mislabelled as "Nitrokey 3C" for offline/cached devices.
- Reconnect notification no longer reappears after being dismissed; `QElapsedTimer` leak in copy/type;
  `QMetaObject::Connection` leak + potential UAF in the add-credential device-wait.
- Reconnect/auth strings now use KDE `i18n()`; unique SQLite connection name per `OathDatabase` instance;
  Nitrokey firmware version comparison uses full semantic versioning.

### Changed

- Password save / change, add-credential and device reconnect now run **off the D-Bus thread**
  (delayed reply / worker pool) — the daemon stays responsive during hardware verification.
- KCM password operations run off the GUI thread.
- KRunner-process log categories use the `pl.jkolo.yubikey.oath.runner.*` prefix (distinct from the daemon's).

### Security

- OTP codes are never written to the log on a clipboard read-back mismatch.
- Portal restore token kept in `SecureString` end-to-end; base32 secret wiped from the add-credential dialog after use.
- KWallet handle recovery after lock/close.

> Note: threading and critical-path changes (021–024, 031) and the Portal/KWallet paths (025, 033)
> should be validated under ASAN/TSAN and on real Wayland/KWallet/KCM before relying on them.

## [2.0.0] - 2025-11-15

### ⚠️ Breaking Changes

**D-Bus Interface Split:**
- `pl.jkolo.yubikey.oath.Device` interface split into two separate interfaces:
  - **Device interface** (hardware/OATH operations): Removed `State`, `StateMessage`, `HasValidPassword`, `LastSeen`, `SavePassword()` properties/methods
  - **New DeviceSession interface** (connection state): Added `State`, `StateMessage`, `HasValidPassword`, `LastSeen`, `SavePassword()` properties/methods
- **Client Migration Required:**
  - Old code: Single `YubiKeyDeviceProxy` for all operations
  - New code: Use `OathDeviceProxy` (OATH operations) + `OathDeviceSessionProxy` (connection state)
  - Example:
    ```cpp
    // Before (v1.x):
    YubiKeyDeviceProxy *device = manager->getDevice(deviceId);
    device->savePassword(password);  // BROKEN in v2.0

    // After (v2.0):
    OathDeviceProxy *device = manager->getDevice(deviceId);
    OathDeviceSessionProxy *session = manager->getDeviceSession(deviceId);
    session->savePassword(password);  // Correct
    ```

**API Changes:**
- `IDeviceIconResolver` interface: `getModelIcon()` changed from 2 parameters to 3 parameters (added `capabilities`)
- D-Bus proxy classes renamed: `YubiKey*Proxy` → `Oath*Proxy` (DeviceProxy, DeviceSessionProxy, CredentialProxy, ManagerProxy)
- Internal device handling APIs changed for brand-agnostic support

### Added

**Multi-Brand OATH Support:**
- Added support for **Nitrokey devices** (Nitrokey 3A, 3C, 3 Mini) alongside YubiKey
- Brand detection from reader names and firmware versions
- Brand-specific protocol handling:
  - YubiKey: CALCULATE_ALL (0xA4) for bulk code generation
  - Nitrokey: Individual CALCULATE (0xA2) operations
- Device model detection with fallback hierarchy
- Brand-agnostic icon resolution with hicolor theme integration

**Async Architecture:**
- Full async operations with worker pool (4 threads by default)
- `PcscWorkerPool` for all PC/SC operations with per-device rate limiting (50ms minimum interval)
- `DeviceState` enum: Disconnected, Connecting, Authenticating, FetchingCredentials, Ready, Error
- `AsyncResult<T>` template wrapper for async operations with UUID tracking
- D-Bus available in <100ms startup time (vs 10-30s blocking in v1.x)
- Zero blocking during device hot-plug events

**Design Patterns:**
- **Template Method Pattern:** `OathDevice` base class with `createTempSession()` factory method
  - Eliminated ~550 lines of duplication between YubiKeyOathDevice and NitrokeyOathDevice
  - Single source of truth for 13 common operations
- **Rich Domain Model:** Moved behavior into `OathCredential` class (Tell, Don't Ask principle)
  - Eliminated ~50 lines from utility classes
  - Methods: `getDisplayName()`, `matches()`, `isExpired()`, `needsRegeneration()`
- **Dependency Inversion Principle:** `IOathSelector` interface (pcsc/ layer)
  - Breaks circular dependency between CardTransaction and YkOathSession
  - Enables polymorphic card operations

**PC/SC Improvements:**
- RAII `CardTransaction` class for automatic transaction cleanup
- Cooperative multi-access: Changed from `SCARD_SHARE_EXCLUSIVE` to `SCARD_SHARE_SHARED` with per-operation transactions
- Allows GnuPG and other tools to access card between OATH operations
- Preemptive touch notification signal emission (better UX timing)
- Automatic PC/SC service recovery from pcscd.service restarts (detection, cleanup, re-enumeration)

**Testing:**
- Virtual device emulators: `VirtualYubiKey`, `VirtualNitrokey` with full APDU emulation
- Isolated D-Bus test sessions via `TestDbusSession` helper
- E2E test suite: `test_e2e_device_lifecycle` (7 test cases covering detection → SELECT → CALCULATE)
- Service layer tests: PasswordService, DeviceLifecycleService, CredentialService
- Storage layer tests: YubiKeyDatabase (19 cases), SecretStorage (10 cases)
- **Target achieved:** ~85% line coverage, ~87% function coverage

**Security:**
- `OathErrorCodes` constants prevent i18n translation bugs in error handling
- `Result<T>` monad with `[[nodiscard]]` attributes enforce compile-time error checking
- `SecureMemory::SecureString` for automatic password memory wiping

### Changed

- Icon system: Migrated from Qt resources to hicolor theme standard (`/usr/share/icons/hicolor/`)
- Generated 85 icon files (12 models × 7 sizes + SVG generic) via ImageMagick build script
- Portal session lifecycle: Session-per-operation instead of persistent session (~30s faster daemon startup)
- Improved notification urgency handling (Critical for touch/reconnect/TOTP)
- Device-specific icons in notifications via `image-path` hint

### Fixed

- Touch notification timing (preemptive signal emission before blocking operations)
- PC/SC communication errors via 50ms rate limiting
- Daemon startup blocking D-Bus interface availability
- UI freezes during device hot-plug events
- Memory cleanup in portal sessions

### Documentation

- Comprehensive CLAUDE.md with architecture details, design patterns, testing strategy
- Polish translations (144 messages, 100% coverage)
- Multi-brand support documentation
- Breaking changes migration guide

---

## [1.1.0] - 2024-11-XX

### Added
- Initial multi-device support
- Enhanced UI components

### Fixed
- Various stability improvements

---

## [1.0.3] - 2024-XX-XX

### Fixed
- Bug fixes and stability improvements

---

## [1.0.2] - 2024-XX-XX

### Fixed
- Minor bug fixes

---

## [1.0.1] - 2024-XX-XX

### Fixed
- Initial bug fixes

---

## [1.0.0] - 2024-XX-XX

### Added
- Initial release
- YubiKey OATH TOTP/HOTP support
- KRunner integration
- KCM configuration module
- D-Bus daemon architecture
- SQLite credential database
- KWallet password storage
- Touch notification workflow
- Copy/type action support
- Polish localization

---

[3.0.1]: https://github.com/jkolo/yubikey-oath-krunner/compare/v3.0.0...v3.0.1
[3.0.0]: https://github.com/jkolo/yubikey-oath-krunner/compare/v2.6.0...v3.0.0
[2.0.0]: https://github.com/jkolo/yubikey-oath-krunner/compare/v1.1.0...v2.0.0
[1.1.0]: https://github.com/jkolo/yubikey-oath-krunner/compare/v1.0.3...v1.1.0
[1.0.3]: https://github.com/jkolo/yubikey-oath-krunner/compare/v1.0.2...v1.0.3
[1.0.2]: https://github.com/jkolo/yubikey-oath-krunner/compare/v1.0.1...v1.0.2
[1.0.1]: https://github.com/jkolo/yubikey-oath-krunner/compare/v1.0...v1.0.1
[1.0.0]: https://github.com/jkolo/yubikey-oath-krunner/releases/tag/v1.0
