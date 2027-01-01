# Keys and their protocol

What the program sends to a key, what it gets back, and where the brands differ. The code is in `src/daemon/oath/`:

| File | Knows |
|---|---|
| `apdu.h`, `tlv.h` | the bytes of a command, of an answer and of a field |
| `oath_protocol.cpp` | the commands and answers of the OATH application, without any state |
| `yk_oath_session.cpp` | the order in which they are exchanged, for a YubiKey |
| `nitrokey_oath_session.cpp` | what a Nitrokey does differently |
| `device_details.cpp` | model, firmware and serial number of a YubiKey |
| `../../shared/types/device_model.cpp` | names, icons and limits of the models |

The sources for all of this:

- [YKOATH](https://developers.yubico.com/OATH/YKOATH_Protocol.html), the specification by Yubico
- [yubikit](https://github.com/Yubico/yubikey-manager), the library of `ykman`: `yubikit/oath.py`, `management.py`, `yubiotp.py`. It knows more
  than the specification
- [trussed-secrets-app](https://github.com/Nitrokey/trussed-secrets-app), the application in a Nitrokey 3: `src/authenticator.rs`, `src/command.rs`
- [RFC 4226](https://www.rfc-editor.org/rfc/rfc4226) (HOTP) and [RFC 6238](https://www.rfc-editor.org/rfc/rfc6238) (TOTP), also for known codes

## Commands of the OATH application

Each command is `00 INS P1 P2 Lc data`. An answer ends with two bytes, the status word; `9000` means success.

| Command | INS P1 P2 | Data | Answer |
|---|---|---|---|
| SELECT | `A4 04 00` | `A0000005272101` | `79` version, `71` salt, `74` challenge if there is a password; a Nitrokey also `8F` serial number |
| VALIDATE | `A3 00 00` | `75` HMAC of the challenge of the key, `74` our own challenge | `75` HMAC of our challenge |
| LIST | `A1 00 00` | nothing, or `01` for a Nitrokey: with properties | `72` for each entry: one byte for type and algorithm, then the name |
| CALCULATE | `A2 00 01` | `71` name, `74` challenge | `76`: number of digits, then four bytes |
| CALCULATE ALL | `A4 00 01` | `74` challenge | for each account `71` name, then `76` code, `77` if it counts its codes (HOTP), or `7C` if it requires a touch |
| PUT | `01 00 00` | `71` name, `73` type and algorithm, digits, secret; `78 02` for a touch; `7A` counter for HOTP | |
| DELETE | `02 00 00` | `71` name | |
| SET CODE | `03 00 00` | `73` key, `74` challenge, `75` its HMAC; an empty `73` removes the password | |

- **Type and algorithm** share one byte: HOTP `10`, TOTP `20`, plus SHA-1 `1`, SHA-256 `2`, SHA-512 `3`. So `21` is TOTP with SHA-1.
- **Fields** consist of a tag, a length and the value. From 128 bytes on, the length is `81 xx` or `82 xx xx`. The property `78` is the
  only field without a length.
- **The challenge** for TOTP is the number of the time step with 8 bytes, the highest one first. For HOTP it is empty, because the key counts itself.
- **A code** consists of the last digits of the four bytes, without their highest bit (RFC 4226, 5.3).
- **A long answer** ends with `61 xx`. `A5` (SEND REMAINING) gets the next part from a YubiKey, `C0` (GET RESPONSE) from a Nitrokey.
- **Names** have at most 64 bytes in UTF-8: `issuer:account`. For TOTP with another period than 30 seconds, it is in front: `60/issuer:account`.
- **Secrets** that are longer than the block of the hash function are replaced with their hash, which gives the same codes. Short ones are filled up
  with zeros to 14 bytes.

## Passwords

The key does not get the password but a proof that we know it. The key for that comes from PBKDF2 with HMAC-SHA1, 1000 rounds and 16 bytes, and the
salt from SELECT. VALIDATE proves it to the key, and its answer proves that the key knows it as well. If that is wrong, the program refuses the key.

SELECT locks the key again. So each operation is one PC/SC transaction: SELECT, compare the ID, VALIDATE if necessary, and only then the command.

## Status words

| | Meaning |
|---|---|
| `6982` | VALIDATE: wrong password. Otherwise, the key is locked, or nobody has touched it. The program always enters the password first, so it means the touch |
| `6983` | the account exists already, from a Nitrokey since firmware 1.6. All others overwrite it |
| `6984`, `6A82` | there is no such account. For SELECT, `6A82` means that there is no such application |
| `6985` | nobody has touched the key. From a Nitrokey also for entries that give no codes |
| `6A80` | VALIDATE: wrong password. PUT: the key does not accept the data |
| `6A84` | the key is full. A YubiKey NEO says `6F00` |
| `6A81`, `6D00`, `6E00` | not supported |

## YubiKey

**Touch:** CALCULATE ALL tells which accounts require one, and CALCULATE then waits for about 15 seconds. For HOTP accounts, the key does not tell, so
the program asks for a touch if there is no answer after half a second.

**CALCULATE ALL** uses the same challenge for all accounts. The codes of accounts with another period are therefore wrong. The program uses none of these codes, only the list.

**What the key is:** the Management application (`A000000527471117`, command `1D` with the number of the page in P1) tells the serial number (`02`), the form
factor (`04`), the firmware (`05`) and whether the key has NFC (`0D`). From firmware 4.1 on. Older keys, and those that do not tell their serial number there, have
it in the OTP application (`A0000005272001`, command `01 10 00`), unless that is switched off. The OATH application of a YubiKey NEO has a version of its own.

**Limits**, as in `ykman`: a touch from firmware 4.2.6 on; SHA-512 from 4.3.1 on, but not on a YubiKey 4 FIPS. With firmware 4.0.1 to 4.3.4, PUT also replaces an account
whose name only begins like the new one, so the program refuses such names.

## Nitrokey 3

**Commands:** CALCULATE ALL, SET CODE and VALIDATE are not in the released firmware (`6D00`). So the program only gets the list, and a code when somebody wants it.
LIST also returns saved passwords (type `F0`), HMAC secrets (`40`) and reverse HOTP (`30`), which are no accounts.

**Versions:** SELECT tells the version of the secrets application with a 4 in front: 4.14.0 is 0.14.0. That is not the version of the firmware.

| Since | |
|---|---|
| application 4.11.0 (firmware 1.5) | the serial number in SELECT, and the properties in LIST: one more byte after each name, bit 0 is the touch |
| application 4.12.0 (firmware 1.6) | PUT refuses a name that exists |

**Touch:** CALCULATE for accounts that require one, PUT of such an account, and, since application 4.12.0, **every** DELETE wait for about 15 seconds.

**Identity:** the salt in SELECT is another one each time, and with a PIN there is none. So the serial number is the ID. Older keys do not tell it, and the program
cannot tell two of them apart.

**Recognition:** by the name of the USB reader. On an NFC reader, the serial number in SELECT shows it. An old Nitrokey there looks like a YubiKey 4, except that the
salt changes with a second SELECT.

**Variant:** the key does not say whether it is a 3A, 3C or Mini, so it is always called "Nitrokey 3".

**PIN:** accounts that are protected with it are not supported.

## Adding a brand

1. A code, the name, the icon and the limits in `DeviceModel`. The codes are in the databases of the users, so never give one another meaning.
2. A subclass of `YkOathSession` for what it does differently, and `readDetails()`.
3. Recognize it in `startSession()` in `oath_device.cpp`. Only a worker calls that, and the program must not guess if an answer gets lost.
4. An emulator in `tests/mocks/`, derived from `VirtualOathDevice`, and cases in `test_virtual_key`, `test_oath_device` and `test_key_models`.
5. Pictures in `icons/source/`, then `scripts/generate-icon-sizes.sh`.
