# YubiKey OATH for KRunner

One-time codes (TOTP and HOTP) from your YubiKey or Nitrokey, in KRunner. Press `Alt+Space`, type a part of the account's name and
press `Enter`: the code is in the clipboard, or in the window in which you were typing.

![KDE Plasma](https://img.shields.io/badge/KDE%20Plasma-6.8+-blue)
![Qt](https://img.shields.io/badge/Qt-6.12+-green)
![License](https://img.shields.io/badge/license-GPL--3.0--or--later-blue)

## What it can do

- **Find accounts** of all keys that are plugged in, and, if you want that, also of keys that are not. If you choose one of those, a
  notification asks for its key.
- **Copy** a code or **type** it into the active window. Typing works with every keyboard layout.
- **Ask for a touch** if the account requires one, with a countdown and a button to cancel.
- **Add accounts**, from a QR code on your screen or by hand, and **delete** them.
- **Passwords of keys**: entered once and then kept in KWallet. They can be set, changed and removed in the settings.
- **Several keys** at the same time, each with a name of your choice.

The secrets of your accounts never leave the key. The program has no access to the network.

## Requirements

- KDE Plasma 6.8 or newer, on Wayland
- Qt 6.12 and KDE Frameworks 6.33 or newer
- PC/SC Lite, with the service `pcscd`
- a key from this list:

| Key | |
|---|---|
| YubiKey NEO, 4, 5 and their variants | A YubiKey Bio and a Security Key have no OATH application, so they hold no codes |
| Nitrokey 3 | Has no password for the codes and does not know SHA-512. Accounts that you have protected with the PIN of the key are not supported |

Version 2.6.0 is the last one for older versions of Plasma and for X11.

## Installation

### Arch Linux

The package [`krunner-yubikey-oath`](https://aur.archlinux.org/packages/krunner-yubikey-oath) is in the AUR:

```bash
yay -S krunner-yubikey-oath
```

### From the sources

On Arch Linux, these packages are needed:

```bash
sudo pacman -S --needed base-devel cmake extra-cmake-modules \
    kcmutils kconfig kcoreaddons kguiaddons ki18n knotifications krunner kwallet kwidgetsaddons kwindowsystem \
    kirigami pcsclite qqc2-desktop-style qt6-base qt6-declarative zxing-cpp
```

The compiler has to know C++26. GCC 16 and Clang 23 do.

```bash
git clone https://github.com/jkolo/yubikey-oath-krunner.git
cd yubikey-oath-krunner
cmake -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DBUILD_TESTING=OFF
cmake --build build --parallel
sudo cmake --install build
```

### Afterwards

```bash
sudo systemctl enable --now pcscd.socket
```

Then log out and in again. That starts the new version everywhere, also after an update.

If you have installed version 2.6.0 or older with `cmake --install`, delete its plugin `/usr/lib/qt6/plugins/kf6/krunner/krunner_yubikey.so`
(the folder depends on your distribution). KRunner would go on using it. A package manager does that itself.

## Usage

Open KRunner with `Alt+Space` and type at least two letters.

| You type | You get |
|---|---|
| a part of an account's name | the accounts that match. `Enter` copies the code. The buttons beside the result type it instead, or delete the account |
| `add`, `oath`, `totp` or `hotp` | "Add OATH to …" for each key |
| anything, if a key needs a password that the program does not know | "YubiKey password required: …", which opens a window for it |

**Typing codes:** when a code is typed for the first time, the desktop asks you whether the program may do that. If you refuse, or
if typing fails for another reason, the code is copied, and a notification tells why.

**Adding accounts:** "Scan QR Code from Screen" finds a code on any of your screens. You see what it contains before anything is
written to the key.

**Accounts that count their codes (HOTP):** each time you choose one, the counter in the key moves on by one. So choose it only when
you need the code.

## Settings

System Settings → Plasma Search → "YubiKey OATH" → the button for its settings. At the top is the list of your keys,
where you can rename them, change their passwords and make the program forget them. Below are the options:

| Option | Default | Meaning |
|---|---|---|
| Notifications | on | A notification tells that a code was copied, and for how long it is valid |
| Extra notification time | 15 s | How long it stays after the code has expired |
| Show username | on | "GitHub (alice)" instead of "GitHub" |
| Show code | off | Codes in the results, as far as they need no touch |
| Show device name | off | The name of the key in the results. Or only if there are several |
| Primary action | copy | What `Enter` does: copy or type |
| Touch timeout | 10 s | How long the program waits for your touch. With 0, the key decides, usually after 15 seconds |
| Credentials cache | off | Remember the names of the accounts on the disk, so that you can find them while the key is not plugged in |
| Reconnect timeout | 30 s | How long the program waits for a key that you have to plug in |

You can switch each kind of notification on and off in System Settings → Notifications → "YubiKey OATH".

Two more settings are only in the file `~/.config/yubikey-oathrc`, in the group `[General]`:

- `PcscRateLimitMs=50` makes a pause of 50 ms between two commands (at most 1000). Try it if your card reader reports errors now and then.
- `PersistPortalSession=false` asks the desktop for the permission to type each time anew.

## If something does not work

**There are no results.** Is "YubiKey OATH" switched on in the settings of Plasma Search? Does the daemon run?

```bash
systemctl --user status app-pl.jkolo.yubikey.oath.daemon.service
```

It starts together with KRunner. To start both anew:

```bash
systemctl --user restart app-pl.jkolo.yubikey.oath.daemon.service plasma-krunner.service
```

**The key is not found.** Check whether `systemctl status pcscd.socket` says "active", and whether another program finds the key, for example
`ykman info` for a YubiKey.

**The key is in use by another application.** GnuPG keeps a key for itself after it has used it. With these two lines in
`~/.gnupg/scdaemon.conf`, it shares it:

```
disable-ccid
pcsc-shared
```

Then run `gpgconf --kill scdaemon`.

**The password is asked for each time.** The program keeps it in KWallet, in the folder "YubiKey OATH Application". Is KWallet switched on, and
have you unlocked it?

**For a bug report,** switch on all messages with `systemctl --user edit app-pl.jkolo.yubikey.oath.daemon.service`:

```ini
[Service]
Environment=QT_LOGGING_RULES=pl.jkolo.yubikey.oath.*=true
```

Restart the daemon as above, repeat what went wrong, and read the messages:

```bash
journalctl --user-unit app-pl.jkolo.yubikey.oath.daemon.service --since "10 minutes ago"
```

They contain no codes, secrets, passwords or names of accounts, but the serial numbers of your keys. Please report bugs on
[GitHub](https://github.com/jkolo/yubikey-oath-krunner/issues).

## How it works

```
KRunner ── D-Bus ──► daemon ── PC/SC ──► YubiKey, Nitrokey
System Settings ──►    │
                       └──► KWallet, notifications, clipboard, portal for typing
```

A daemon in your session talks to the keys and answers KRunner, so nothing of this program runs inside KRunner. It keeps the names of your keys
in `~/.local/share/krunner-yubikey/devices.db`, and the names of accounts only if you switch that on.

## Development

```bash
cmake --preset clang-debug
cmake --build --preset clang-debug --parallel
ctest --test-dir build-clang-debug --output-on-failure -j4
```

The tests need no key and no desktop, and they do not touch yours.

| Read | About |
|---|---|
| [CLAUDE.md](CLAUDE.md) | how the program is built up, its rules, and what is easy to get wrong |
| [TEST_IMPLEMENTATION.md](TEST_IMPLEMENTATION.md) | the tests, and the emulated keys |
| [docs/KEYS.md](docs/KEYS.md) | what the keys expect and answer, where the brands differ, and how to add one |
| [docs/TRANSLATIONS.md](docs/TRANSLATIONS.md) | translating the program |
| [docs/CI_CD.md](docs/CI_CD.md), [docs/CONTAINERS.md](docs/CONTAINERS.md) | the pipeline and the releases, building in a container |

Before you open a pull request, please run the tests, and `cmake --preset clang-tidy && cmake --build --preset clang-tidy`.

## License

GNU General Public License, version 3 or later, see [LICENSE](LICENSE).
