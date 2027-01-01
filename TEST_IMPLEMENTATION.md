# Tests

The tests run anywhere. They need no key, no desktop and no `pcscd`, and they leave the session of whoever starts them
alone.

```bash
cmake --preset clang-debug
JOBS=$(nproc)
cmake --build build-clang-debug -j$JOBS
ctest --test-dir build-clang-debug --output-on-failure -j4
```

One test: `ctest --test-dir build-clang-debug -R test_oath_device$ --output-on-failure`. For something that only fails
sometimes, add `--repeat until-fail:50`. One test function:
`build-clang-debug/bin/test_oath_device testCalculatesHotpCodes`.

## Which test for what

| What changes | Test with | Example |
|---|---|---|
| A function without side effects | plain Qt Test | `test_oath_protocol` |
| What is sent to a key and what comes back | `OathDevice` with an emulated key | `test_oath_device` |
| Keys that come and go, busy cards, `pcscd` that restarts | `OathDeviceManager` with virtual readers | `test_oath_device_manager` |
| Anything that a user notices | the whole daemon, see `DaemonTest` | `test_oath_dbus_service`, `test_add_credential` |
| Start and end of the program | the finished daemon, see `DaemonProcess` | `test_daemon_process` |
| What KRunner gets to see | the whole daemon, and KRunner's own library with the finished daemon | `test_runner_service`, `test_krunner` |
| What the settings window knows of the keys | its model with the whole daemon | `test_devices_model` |
| The settings window | the finished daemon and the window as KRunner opens it, used through `QAccessible` | `test_kcm` |
| The database | the database alone, with `fixtures/devices-2.6.0.sql`, which version 2.6.0 has written. Never change that file | `test_oath_database` |
| Threads, or how long something lives | everything at once, at random | `test_load` |

A new test needs one line in `tests/CMakeLists.txt`. It links the library `yubikey_oath_core`, which is the whole daemon
except `main.cpp`, so nothing of the program is compiled again.

**A test must fail without the change that it belongs to.** Write it first and see it fail. Expected values come from the
specifications, the RFCs or another program such as `yubikit`, never from our own code.

## Isolation

Every test links the object library `test_environment`. Its `helpers/isolation.cpp` runs before `main()`. It gives the test
directories of its own, no screen, no keyboard, no message bus and no `pcscd`. The PC/SC functions come from
`mocks/virtual_pcsc.cpp`.

A test that needs a message bus starts one with `PrivateSession` (`helpers/private_session.h`). `offer<Service>()` puts a
stand-in for another service on it:

| Stand-in | For | Can |
|---|---|---|
| `fakes/fake_notifications.h` | Plasma's notifications | tell what the user sees and has seen, click a button, close, refuse repetitions like Plasma, take long to answer |
| `fakes/fake_portal.h` | the portal that types | give permission, refuse, hesitate, fail, end its sessions, tell what has been typed |
| `fakes/fake_wallet.h` | KWallet | keep passwords, take long to open, stay locked, invalidate handles |
| `fakes/fake_kwin.h` | KWin's screenshots | show a QR code, refuse, stop in the middle of the picture |
| `fakes/old_daemon.h` | our daemon before an update | show a key, but not its own version |

`mocks/fake_modifier_keys.h` holds modifier keys. It is no service, so a test hands it to its own `ActionController`, see
`test_typing`.

## Emulated keys

`VirtualYubiKey` and `VirtualNitrokey` (`tests/mocks/`) answer like real keys: they calculate real codes, check passwords and
split long answers. The version decides what they can do. They follow the YKOATH specification and the source of the Nitrokey
secrets app; `test_virtual_key` compares them with the values of RFC 4226 and RFC 6238.

```cpp
const auto key = std::make_shared<VirtualYubiKey>(QStringLiteral("1234567890ABCDEF"));
key->addAccount({.name = "GitHub:user", .type = OathType::HOTP});  // default secret: the one of the RFCs
VirtualPcsc::plugIn(QStringLiteral("Virtual reader"), key);
```

`VirtualPcsc` (`mocks/virtual_pcsc.h`) also resets cards like other programs do, keeps them busy and stops `pcscd`. Hooks run
code at the moments when something can go wrong, for example between two calls or before an answer. `VirtualPcsc::misuse()`
lists calls that the real `pcscd` would not forgive.

## The daemon in a test

A test class that derives from `DaemonTest` (`helpers/daemon_test.h`) starts each function with a running daemon:

```cpp
connectKey({{.name = "GitHub:user"}});                       // plugs in a key and waits until it is ready
call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {"wrong"});   // like a client of the daemon
choose("GitHub:user", "copy");                               // like the user in KRunner
QTRY_VERIFY(m_notifications->texts().contains(...));         // what the user sees
```

`HeldAnswers` keeps back the answers of a key, so that something else can happen in the meantime. The daemon runs in the
thread of the test: do not block it, use `QTRY_` and pending calls. Each function fails if Qt warns about threads. Wait for
what has to happen first, never for a time that should be long enough.

`DaemonProcess` (`helpers/daemon_process.h`) runs the finished program instead, with the module `fakes/fake_pcsc.cpp` in place of
`pcscd`. Use it only for what `main()` does, or for programs that talk to the daemon.

## Checks with the real pcscd and the real KWallet

The stand-ins behave as we have read the sources of the real ones. These two programs show whether that is true. They are built
with the tests, but `ctest` does not run them. Run them after changes to `src/daemon/pcsc/`, `src/daemon/storage/secret_storage.*`
or the stand-ins:

```bash
tests/manual/with_pcscd.sh build-clang-debug $PWD/build-clang-debug/bin/check_pcscd   # needs bwrap
build-clang-debug/bin/check_kwallet                                                    # needs ksecretd and kwalletd6
```

Neither can reach your keys or your wallet. `with_pcscd.sh` runs any program with a `pcscd` that knows only an emulated key, so
it also shows how other programs work with it: `tests/manual/with_pcscd.sh build-clang-debug ykman oath accounts list`.

What no emulator shows, for example how long a key waits for a touch, needs a real key.

## Everything at once

`test_load` plugs keys in and out, searches, copies, adds, deletes, changes passwords, locks the wallet, lets other programs reset the
cards, and restarts `pcscd` and the daemon, 200 times in a random order. Afterwards every call must have got its answer, and the keys must work. The order comes from a
number, which is the name of the test case, so a failure can be repeated, although not each time:

```bash
LOAD_ROUNDS=24 build-clang-debug/bin/test_load                                  # 24 orders instead of 3
LOAD_ROUNDS=17 build-clang-debug/bin/test_load testCalmsDownAfterEverything:17  # only number 17
```

## Memory errors and data races

```bash
cmake --preset clang-debug -B build-asan '-DECM_ENABLE_SANITIZERS=address;undefined'
cmake --build build-asan -j$JOBS
ASAN_OPTIONS=detect_leaks=0 ctest --test-dir build-asan --output-on-failure -j4
```

Without that option, each test that registers D-Bus objects fails, because QtDBus never frees some of its own.

`-DECM_ENABLE_SANITIZERS=thread` finds data races. It also reports a lot that is none, because it does not see how Qt synchronizes
threads. That ends with QtCore, QtDBus and QtConcurrent that are built with `-DFEATURE_sanitize_thread=ON` from the sources of the
installed version, and put in front of the installed ones with `LD_LIBRARY_PATH` (and `QT_PLUGIN_PATH=/usr/lib/qt6/plugins`). What
is left then are reports about QtDBus and libdbus alone.

## Coverage

Which lines of `src/` the tests run (needs `gcovr`):

```bash
cmake --preset clang-debug -B build-coverage -DENABLE_COVERAGE=ON
cmake --build build-coverage -j$JOBS
ctest --test-dir build-coverage --output-on-failure -j4
scripts/generate-coverage.sh build-coverage    # prints a summary, details in coverage-report/index.html
```
