# Translations

The texts of the program are written in English and translated with gettext, as in all KDE programs. There is one file for
each language: `po/<language>/yubikey_oath.po`. The Polish translation is complete.

## For developers

Mark every text that a user can see:

```cpp
#include <KLocalizedString>

i18n("Code for %1", accountName);                              // never put sentences together from pieces
i18np("Expires in %1 second", "Expires in %1 seconds", n);     // plural forms
i18nc("@action:button", "Copy");                               // a note for translators, if the text can mean several things
```

`src/CMakeLists.txt` sets the name of the catalogue, `TRANSLATION_DOMAIN`, for the whole program. Do not call
`KLocalizedString::setApplicationDomain()` in code that other programs load, such as the settings: it would take their own
translations away from them.

In QML, each file has a `KI18nContext` with this name, and the texts are `texts.i18n("…")`. The plain `i18n()` of a settings
module looks for a catalogue with the name of the module, which does not exist.

After you have added or changed texts, run

```bash
./scripts/messages.sh    # needs gettext
```

The script reads the texts from the sources, adds the new ones to every translation, removes the ones that nobody uses any
more, and prints how many are not translated yet.

## For translators

Edit `po/<language>/yubikey_oath.po` with [Lokalize](https://apps.kde.org/lokalize/), Poedit or a text editor. To start a new
language, for example German:

```bash
./scripts/messages.sh de
```

- Keep `%1`, `%2` and so on. Their order may change.
- "YubiKey", "Nitrokey", "OATH", "TOTP" and "HOTP" are names and stay as they are.
- The accelerators (`&`) and `\n` belong to the text.

Check your work with

```bash
msgfmt --check --statistics --output-file=/dev/null po/de/yubikey_oath.po
```

## How the translations get into the program

`ki18n_install(po)` in `CMakeLists.txt` compiles each file to `<build directory>/locale/<language>/LC_MESSAGES/yubikey_oath.mo`
and installs it to `/usr/share/locale/<language>/LC_MESSAGES/`. A program finds the translations in the build directory, too, if
it is started with `XDG_DATA_DIRS=<build directory>:/usr/share` and, for example, `LANGUAGE=de`.

`tests/test_translations.cpp` checks that the settings show Polish texts.
