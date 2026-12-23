#!/bin/sh
# SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# Updates the translations in po/ after texts in the sources have changed. Needs gettext and kde-dev-scripts.
# With the code of a language as an argument, starts the translation into that language.

set -eu
cd "$(dirname "$0")/.."

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

find src -name '*.ui' | sort | xargs extractrc > "$work/rc.cpp"
{ find src -name '*.cpp' -o -name '*.h' -o -name '*.qml'; echo "$work/rc.cpp"; } | sort > "$work/sources"
xgettext --files-from="$work/sources" --output="$work/yubikey_oath.pot" \
    --from-code=UTF-8 --language=C++ --kde --add-location=file --package-name=krunner-yubikey-oath \
    --add-comments=i18n --keyword=i18n:1 --keyword=i18nc:1c,2 --keyword=i18np:1,2 --keyword=i18ncp:1c,2,3 \
    --keyword=ki18n:1 --keyword=ki18nc:1c,2 --keyword=ki18np:1,2 --keyword=ki18ncp:1c,2,3 \
    --keyword=i18nd:2 --keyword=i18ndc:2c,3 --keyword=i18ndp:2,3 --keyword=i18ndcp:2c,3,4
sed -i "s|$work/rc.cpp|rc.cpp|" "$work/yubikey_oath.pot"

if [ $# -gt 0 ] && [ ! -e "po/$1/yubikey_oath.po" ]; then
    mkdir -p "po/$1"
    msginit --no-translator --locale="$1" --input="$work/yubikey_oath.pot" --output-file="po/$1/yubikey_oath.po"
fi

for translation in po/*/yubikey_oath.po; do
    msgmerge --quiet --update --backup=none --no-fuzzy-matching --add-location=file "$translation" "$work/yubikey_oath.pot"
    msgattrib --no-obsolete --add-location=file --output-file="$translation" "$translation"
    echo "$translation: $(LC_ALL=C msgfmt --check --statistics --output-file=/dev/null "$translation" 2>&1)"
done
