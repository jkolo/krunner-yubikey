#!/bin/sh
# SPDX-FileCopyrightText: 2026 YubiKey KRunner Plugin Contributors
# SPDX-License-Identifier: GPL-2.0-or-later

# Runs a program together with a pcscd whose only reader contains an emulated key:
#
#   tests/manual/with_pcscd.sh <build directory> <program> [arguments]
#
# Both see neither the real readers, nor the network, nor the message bus. They can change nothing except /tmp, which is
# their own. The environment variable UNPLUGGED names the file to create in order to unplug the key.

set -eu
driver=$(realpath "$1")/bin/fake_reader.so
shift
exec bwrap --unshare-all --die-with-parent --ro-bind / / --dev /dev --proc /proc --tmpfs /sys --tmpfs /run --tmpfs /tmp \
    --tmpfs /usr/lib/pcsc/drivers --unsetenv PCSCLITE_CSOCK_NAME --setenv UNPLUGGED /tmp/unplugged --setenv DRIVER "$driver" \
    sh -c '
        mkdir /tmp/pcscd
        printf "FRIENDLYNAME \"Yubico YubiKey OTP+FIDO+CCID\"\nDEVICENAME /dev/null\nLIBPATH %s\nCHANNELID 1\n" "$DRIVER" > /tmp/pcscd/reader
        pcscd --foreground --disable-polkit --config /tmp/pcscd > /tmp/pcscd.log 2>&1 &
        attempts=50
        until [ -S /run/pcscd/pcscd.comm ]; do
            attempts=$((attempts - 1))
            if [ $attempts -eq 0 ]; then
                cat /tmp/pcscd.log >&2
                exit 1
            fi
            sleep 0.1
        done
        "$@"
    ' sh "$@"
