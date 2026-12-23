# TASK-047: Refaktor pod Plasmę 6.8, Qt 6.12 i KDE Frameworks 6.33

## Priorytet: WYSOKI

## Status: W TOKU (od 2026-12-22, gałąź `refactor/plasma-6.8`)

Przegląd całej aplikacji z 2026-12-22 i jego rejestr. Przegląd polegał na czytaniu kodu i porównaniu go
ze specyfikacją YKOATH, z `yubikit` 5.8.0, ze źródłami KDE 6.33 / Plasmy 6.8.4 i ze źródłami Nitrokeya.

Zakres: 75 usterek w działaniu (A), 18 słabych miejsc w budowie programu (B), 14 w budowaniu, testach
i dokumentacji (C), 11 możliwości nowszych wersji (D). A52–A60 znalazły się dopiero w etapie 1: A52–A55 przy pisaniu
emulatora kluczy według ich specyfikacji i kodu źródłowego, A56 przy próbach z prawdziwym `pcscd`, A57 przy A44,
A58–A60 przy recenzji. A61–A64 pochodzą z etapu 2, z nowych testów, a A65 z recenzji tego etapu. A66 była w dzienniku
usługi po pierwszym sprawdzeniu z kluczem. A67–A75 znalazły się w etapie 3, przy pisaniu protokołu od nowa.

## Decyzje właściciela

- Całość naraz, etapami; po etapach 2–7 sprawdzenie z prawdziwym YubiKeyem, po 3 i 5 także z Nitrokeyem 3.
- Wyniki KRunnera wprost z daemona (`org.kde.krunner1`), bez wtyczki i bez obiektów D-Bus pojedynczych wpisów.
- Ustawienia w QML z Kirigami.
- Minimalne wersje: Plasma 6.8, Qt 6.12, KDE Frameworks 6.33; tylko Wayland.
- GPL-3.0-or-later w całym kodzie.

## Etapy

| Etap | Zakres | Status |
|---|---|---|
| 0 | Zapis gotowych poprawek, środowisko testów, rejestr | zrobiony 2026-12-22 |
| 1 | Najgroźniejsze błędy | zrobiony 2026-12-22 |
| 2 | Budowanie, testy, jedna konfiguracja | zrobiony 2026-12-23, sprawdzony z YubiKeyem |
| 3 | Protokół, błędy, modele | W TOKU |
| 4 | Akcje, powiadomienia, wpisywanie | otwarty |
| 5 | Wyniki w KRunnerze | otwarty |
| 6 | Okno ustawień | otwarty |
| 7 | Klucze i wątki | otwarty |
| – | Zakończenie: dokumentacja, raport | otwarty |

## Rejestr

Numery linii odnoszą się do commita z gotowymi poprawkami z etapu 0 (`fix(daemon): keep devices and dialogs
alive while requests use them`) i później się przesuwają; nazwy funkcji i plików są trwalsze.

Możliwe wyniki: **naprawione** (pokryte testem), **niepotwierdzone** (test przechodzi na starym kodzie, więc
usterki nie ma i kodu nie zmieniano) albo **świadomie zostawione** (z powodem).

„Odtworzone” oznacza, że usterka wystąpiła w działającym programie w poprzednich zadaniach. Potwierdzeniem pozostałych ma być test, który najpierw nie przechodzi.

### A. Złe działanie

| ID | Usterka | Miejsce (`src/…`) | Waga | Skąd wiem | Etap | Wynik |
|---|---|---|---|---|---|---|
| A01 | Wygenerowanie kodu HOTP kończy daemona (dzielenie przez zero) | `daemon/oath/oath_protocol.cpp:554` (okres 0 z `:664`), `daemon/services/credential_service.cpp:244,494` | krytyczna | czytanie | 1 | naprawione: `test_oath_device` (`testCalculatesHotpCodes`), `test_oath_dbus_service` (`testCopiesHotpCodes`) |
| A02 | Zły kod dla wpisów z okresem innym niż 30 s | `daemon/oath/yk_oath_session.cpp:311`, `credential_service.cpp:103,430` | krytyczna | czytanie, yubikit | 1 | naprawione: `test_oath_device` (`testListsNoCodesForOtherPeriods`), `test_oath_dbus_service` (`testCopiesCodeForOtherPeriod`). Węższe, niż wynikało z czytania: tylko YubiKey, a do użytkownika zły kod trafiał dopiero po usunięciu konta albo dodaniu go przez okno, w pierwszej połowie okresu |
| A03 | Ważność kodu liczona po odpowiedzi klucza, więc po długim czekaniu na dotknięcie nieważny kod wygląda na świeży | `credential_service.cpp:243,493`, `daemon/oath/yk_oath_protocol.cpp:254` | wysoka | czytanie, yubikit | 1 | naprawione: `test_oath_dbus_service` (`testCodeIsAsOldAsTheQuestion`), `test_notification_orchestrator`, `test_action_executor` (`testTimeInClipboard`) |
| A04 | LIST: zamienione miejscami typ i algorytm | `oath_protocol.cpp:463-468`; ukrywa to `tests/test_oath_protocol.cpp` (`testParseCredentialList`) | wysoka (starsze Nitrokeye) | czytanie, YKOATH | 1 | naprawione: `test_oath_protocol` (`testParseCredentialList`), `test_oath_device` (wiersz „Nitrokey with firmware 1.4”). Skutek był większy: firmware starszy niż 1.5 nie zna nowszej postaci listy, więc nazwy traciły ostatnią literę, kody się nie liczyły, a dodanie konta mogło po cichu nadpisać istniejące |
| A05 | Klucz, który nie potrafi udowodnić znajomości hasła, jest przyjmowany | `yk_oath_session.cpp:459-473` | wysoka | czytanie, yubikit | 1 | naprawione: `test_oath_device` (`testKeyMustKnowThePassword`) |
| A06 | Własna nazwa klucza ginie przy każdym podłączeniu | `daemon/services/device_lifecycle_service.cpp:288-302` | wysoka | odtworzone | 1 | naprawione: `test_oath_dbus_service` (`testKeyKeepsItsName`), `test_device_lifecycle_service` (`testNameOfConnectedKey`, `testNamesOfKeysWithoutSerialNumber`). Gdy klucz przy kolejnym podłączeniu nie poda numeru seryjnego, zostają też zapisany numer i model (`testKeepsWhatIsKnownAboutKey`) |
| A07 | Gdy inna aplikacja zresetuje kartę, operacje nie działają do ponownego włożenia klucza | `daemon/pcsc/card_transaction.cpp:31` | wysoka | wcześniejsze zadanie | 1 | naprawione: `test_oath_device` (`testWorksAfterReset`, `testConnectsAfterReset`, `testTriesAgainIfKeyDoesNotStart`), `test_oath_device_manager` (`testConnectsKeyThatIsResetMeanwhile`), `test_oath_dbus_service` (`testCopiesCodesAfterOtherApplicationsUsedKey`), prawdziwy `pcscd` z `ykman` i GnuPG. Sposób z planu, `SCardReconnect(SCARD_LEAVE_CARD)`, był błędny: po `ykman`, który odcina karcie zasilanie, psuł ją także innym programom. Zamiast niego usługa otwiera nowe połączenie. Usterka dotyczyła też samego podłączania klucza oraz karty, którą inny program zresetował albo wyłączył akurat wtedy, gdy usługa się z nią łączyła |
| A08 | Kod trafia do logu debugowania razem z treścią powiadomienia | `daemon/notification/dbus_notification_manager.cpp:77` | średnia | czytanie | 1 | naprawione: `test_oath_dbus_service` (`testLogsNoSecrets`), `test_match_builder` (`testLogsNoCode`: przy włączonym pokazywaniu kodów logowała go też wtyczka KRunnera), `test_clipboard_manager` (`testLogsNothingAboutText`), `test_oath_device` (`testLogTellsNothingAboutSecret`: długość komendy zdradzała długość sekretu) |
| A09 | „Błędne hasło” przy kluczu z hasłem, ale bez wpisów, oraz przy zajętej karcie | `daemon/services/oath_service.cpp:336` | średnia | czytanie | 3 | naprawione: `test_password` (`testSavesPassword`, `testKeepsRightPassword`, `testFollowsOtherPrograms`, `testKnowsPasswordOfNewKey`, `testTellsWhenListCannotBeRead`). Połowa o zajętej karcie **niepotwierdzona**: program wtedy tylko czeka (`testWaitsForOtherProgram` przechodzi też na starym kodzie) |
| A10 | Błąd z pustym tekstem liczy się jako sukces | `shared/common/result.h:66` | średnia | czytanie | 3 | zniknęło razem z `Result<T>`: błędu z `std::expected` nie da się pomylić z wynikiem |
| A11 | Odłączony Nitrokey 3A pokazywany jako „YubiKey 5”; marka zgadywana z nazwy, którą zmienia użytkownik | `shared/types/device_model.cpp:14`, `device_lifecycle_service.cpp:106`, `daemon/workflows/reconnect_workflow_coordinator.cpp:109` | średnia | czytanie | 3 | naprawione: `test_key_models` (`testKnowsUnpluggedNitrokey`), `test_device_model` (`testNitrokeys`). Marka wynika z kodu modelu, a dawne kody Nitrokeyów, podobne do kodów YubiKeyów, są rozpoznawane |
| A12 | Model Nitrokeya zgadywany z wersji aplikacji sekretów zamiast z firmware | `daemon/oath/nitrokey_model_detector.cpp:61,94`, `shared/types/device_brand.cpp:33` | średnia | czytanie, kod Nitrokey | 3 | naprawione: `test_key_models` (`testNamesNitrokeyWithoutGuessing`). Klucz nie podaje wariantu, więc nazywa się „Nitrokey 3” |
| A13 | „Wymagaj dotyku” niedostępne dla nowych Nitrokeyów | `daemon/ui/add_credential_dialog.cpp:234` | średnia | czytanie | 3 | **niepotwierdzona**: Nitrokey podaje wersję aplikacji sekretów (4.x), a nie firmware, więc dawna granica 4.2.4 zawsze go przepuszczała. Pilnuje tego teraz `test_add_credential` (`testOffersOnlyWhatKeyCanDo`) |
| A14 | Aplikacja „Management” to w rzeczywistości OTP; gdy OTP jest wyłączone, brakuje numeru seryjnego i NFC | `daemon/oath/management_protocol.cpp:17,41` | średnia | czytanie, yubikit | 3 | naprawione: `test_device_details` (`testManagement`, `testOtp`), `test_key_models` (`testRecognizesKey`); do sprawdzenia na prawdziwym kluczu. Dwie zapasowe drogi zniknęły: numer z PIV (Management odpowiada na każdym kluczu, który ma go w PIV) i zgadywanie z nazwy czytnika |
| A15 | Dwa różne wpisy mogą dostać tę samą ścieżkę D-Bus | `daemon/utils/credential_id_encoder.cpp:14`, `daemon/dbus/credential_object_manager.cpp:39` | średnia | czytanie, skutek niesprawdzony | 5 | otwarte |
| A16 | „Anuluj” przy dotknięciu nie anuluje: kod i tak trafia do schowka | `daemon/workflows/touch_workflow_coordinator.cpp:268`, `daemon/dbus/oath_credential_object.cpp:177` | wysoka | czytanie | 4 | otwarte |
| A17 | Limit czasu dotknięcia nie działa na zwykłej drodze | `oath_credential_object.cpp:177` | średnia | czytanie | 4 | otwarte |
| A18 | Komunikaty o nieudanym wpisywaniu nigdy się nie pokazują | `daemon/actions/action_executor.h:140`, `action_executor.cpp:43,51,85,101` | wysoka | czytanie | 4 | otwarte |
| A19 | Przytrzymany klawisz modyfikujący zamraża daemona do 15 s | `daemon/input/modifier_key_checker.cpp:408`, `action_executor.cpp:153-167` | wysoka | czytanie | 4 | otwarte |
| A20 | Zakładanie sesji portalu kręci zagnieżdżoną pętlą do 30 s, pierwszy raz przed rejestracją obiektu D-Bus | `daemon/input/portal_text_input.cpp:243,374`, `daemon/actions/oath_action_coordinator.cpp:105` | wysoka | czytanie | 4 | otwarte |
| A21 | Wpisywanie zakłada amerykański układ klawiatury (cyfry na układzie polskim działają) | `portal_text_input.cpp:575` | średnia | czytanie | 4 | otwarte |
| A22 | X11: kod widoczny na liście procesów (`xdotool type <kod>`) | `daemon/input/x11_text_input.cpp:31` | wysoka na X11 | czytanie | 4 | otwarte |
| A23 | Powiadomienia mieszają sobie przyciski i ikony | `daemon/notification/dbus_notification_manager.h:101-103` | średnia | czytanie | 4 | otwarte |
| A24 | Wyłączenie powiadomienia w Ustawieniach systemowych nie działa dla kodów; „postęp” wysyłany w podpowiedzi `value`, której Plasma nie czyta | `daemon/workflows/notification_orchestrator.cpp`, `notification_utils.h` | średnia | czytanie, notatki z Prithee | 4 | otwarte |
| A25 | Powiadomienia bez limitu czasu zostają po zakończeniu daemona | jak wyżej | niska | wcześniejsze zadanie | 4 | otwarte |
| A26 | KRunner: dane czytane z jednego wątku i zmieniane z drugiego (możliwa awaria całego KRunnera) | `krunner/oathrunner.cpp` (`match()`), `shared/dbus/oath_manager_proxy.cpp` | wysoka | czytanie | 5 | otwarte |
| A27 | Okno hasła w KRunnerze obsługiwane z niewłaściwego wątku | `oathrunner.cpp` (`showPasswordDialog()`), `shared/ui/password_dialog_helper.cpp` | wysoka | czytanie | 5 | otwarte |
| A28 | „Add OATH…” na szczycie wyników dla każdego słowa zawierającego „add”, np. „address” | `oathrunner.cpp` (`match()`) | średnia | czytanie | 5 | otwarte |
| A29 | Każdy wpisany znak generuje kody wszystkich pasujących wpisów; „⏳” nigdy się nie odświeża | `krunner/matching/match_builder.cpp` | średnia | czytanie | 5 | otwarte |
| A30 | Pytanie o usunięcie blokuje KRunnera i mówi „YubiKey” także o Nitrokeyu | `oathrunner.cpp:413` | niska | czytanie | 5 | otwarte |
| A31 | Wtyczka i moduł ustawień zmieniają domenę tłumaczeń całego procesu, który je wczytał | `oathrunner.cpp:40`, `config/oath_config.cpp:30` | średnia | czytanie | 2 | naprawione: `test_translations` |
| A32 | Blokujące wywołania D-Bus w wątku okien | `shared/dbus/oath_*_proxy.cpp` | średnia | czytanie | 5, 6 | otwarte |
| A33 | „Zapomnij” działa bez pytania i usuwa z listy także wtedy, gdy się nie uda | `config/oath_config.cpp:53`, `config/oath_device_list_model.cpp:286` | średnia | czytanie | 6 | otwarte |
| A34 | Lista kluczy w ustawieniach nie działa z klawiatury ani z czytnikiem ekranu | `config/device_delegate.cpp`, `device_card_painter.cpp`, `device_card_layout.cpp` | średnia | czytanie | 6 | otwarte |
| A35 | Różne wartości domyślne w trzech miejscach | `shared/config/yubikey_oath.kcfg:42`, `daemon/config/daemon_configuration.cpp:77,92,102`, `krunner/config/krunner_configuration.cpp:101,106` | średnia | czytanie | 2 | naprawione: jeden opis ustawień `shared/config/oath_settings.kcfg` (`test_settings`). Użytkownik różnic nie widział: dotyczyły tylko wartości, z których dany program nie korzystał |
| A36 | Zmiana ustawień niezauważona, jeśli plik nie istniał przy starcie | obie klasy konfiguracji (`QFileSystemWatcher`) | średnia | czytanie | 2 | naprawione: `test_oath_dbus_service` (`testCopiesCodeWhenKeyComesBack`), `test_settings` (`testFollowsFile`) |
| A37 | Wątek główny daemona może czekać na KWallet; odmowa odblokowania daje kilka pytań z rzędu | `device_lifecycle_service.cpp:132`, `forgetDevice()`, token portalu | średnia | wcześniejsze zadanie | 4 (token), 7 | otwarte |
| A38 | Klucz widoczny w dwóch czytnikach rozłącza się po wyjęciu z drugiego | `daemon/oath/oath_device_manager.cpp` | niska | wcześniejsze zadanie | 7 | otwarte |
| A39 | Klucz włożony do 500 ms po „Zapomnij” zostaje niewidoczny; hasło zapomnianego klucza może zostać | `device_lifecycle_service.cpp` | niska | wcześniejsze zadanie | 7 | otwarte |
| A40 | Nieudane połączenie z kluczem nie jest ponawiane; „limit czasu” połączenia nie działa (usunięty w etapie 1 razem z B06) | `daemon/oath/oath_device_manager.cpp` (`onConnected()`) | średnia | wcześniejsze zadanie | 7 | otwarte |
| A41 | Jeden zajęty klucz może zająć wszystkie wątki robocze; część pracy z kartą idzie drugą pulą | `daemon/infrastructure/pcsc_worker_pool.cpp`, `credential_service.cpp:463` | średnia | czytanie | 7 | otwarte |
| A42 | Zrzut ekranu do odczytu kodu QR blokuje wątek główny | `daemon/utils/screenshot_capturer.cpp:253` | średnia | czytanie | 5 | otwarte; do tego: `formatMap` porównuje teksty, a KWin podaje liczbę (`QImage::Format`), `stride` jest pomijany, przerwa dłuższa niż 1 s w środku obrazu uchodzi za jego koniec, a czytania w tle nie da się przerwać (do 30 s) |
| A43 | Adres `otpauth://`: etykieta dekodowana dwa razy, „+” nie staje się spacją | `daemon/utils/otpauth_uri_parser.cpp:43` | niska | czytanie | 3 | naprawione: `test_otpauth_uri_parser` (`testNames`). W wartościach zostawały też `%2B` i `%25`, a adres z odstępem na końcu był odrzucany |
| A44 | Wynik skrócony bez maski `0x7FFFFFFF` | `oath_protocol.cpp` (`formatCode()`) | niska | czytanie, yubikit | 1 | naprawione: `test_oath_protocol` (`testFormatCodeOfUnusualKeys`) |
| A45 | Base32: błędny znak trafia do logu, spacje nie są pomijane | `oath_protocol.cpp` (`decodeBase32()`) | niska | czytanie | 1 (log), 3 | naprawione: `test_base32`, `test_add_credential` (`testAcceptsSecretInGroups`), razem z myślnikami |
| A46 | W logu długość hasła i pozostawione ostrzeżenie „>>> onCredentialCacheFetched CALLED” | `daemon/oath/oath_device.cpp:466`, `oath_service.cpp:218` | niska | czytanie | 1 | naprawione: `test_oath_device` (`testLogsNoSecrets`); usunięte też inne krzykliwe wpisy „>>>” |
| A47 | Nitrokey z NFC dostaje nazwę ikony, której nie ma (`nitrokey-3c-nfc`), a YubiKey 4C `yubikey-4c`; pliku `yubikey-neo-n` nikt nie używa | `shared/utils/yubikey_icon_resolver.cpp` | średnia | czytanie, lista plików paczki | 3 | naprawione: `test_device_model` (`testIcons` i sprawdzanie plików w pozostałych testach). Plik `yubikey-neo-n` zostaje, choć nadal nikt go nie używa |
| A48 | SHA-512 i dotyk proponowane także kluczom, które ich nie obsługują | `daemon/ui/add_credential_dialog.cpp:124,234,550` | niska | czytanie, ykman | 3 | naprawione: `test_device_model` (`testLimits`: granice z ykman), `test_add_credential` (`testOffersOnlyWhatKeyCanDo`, `testRefusesScannedAccountThatKeyCannotUse`, `testRefusesAccountThatKeyCannotUse`) |
| A49 | Sekret dłuższy niż blok skrótu nie jest skracany, a jego długość od 128 bajtów zapisywana jest błędnie, więc takiego konta nie da się dodać | `oath_protocol.cpp:163-192` | niska | czytanie, yubikit | 3 | naprawione: `test_oath_device` (`testAddsLongSecrets`), bajty jak w yubikit: `test_oath_protocol` (`testCommands`) |
| A50 | Nitrokey 3 czeka na dotknięcie przy usuwaniu konta i przy dodawaniu konta z dotykiem, a program o tym nie mówi | `daemon/oath/oath_device.cpp` (`deleteCredential()`), `daemon/ui/add_credential_dialog.cpp` | średnia | czytanie, kod Nitrokey | 5 | otwarte |
| A51 | Zmiana hasła proponowana także Nitrokeyom, które nie znają haseł OATH; błąd nic nie wyjaśnia | `config/device_delegate.cpp:185`, `yk_oath_session.cpp` | niska | czytanie, kod Nitrokey | 3 | naprawione: `test_password` (`testSaysThatNitrokeyHasNoPasswords`): komunikat mówi, że klucz nie obsługuje haseł OATH. W etapie 6 nie pokazywać przycisku kluczom, które haseł nie znają |
| A52 | SET CODE podaje klucz jako „HOTP z SHA-1” (`01`) zamiast „TOTP z SHA-1” (`21`); klucze czytają tylko algorytm, więc dziś bez skutku | `oath_protocol.cpp` (`createSetCodeCommand()`) | niska | czytanie, yubikit | 3 | naprawione: `test_oath_protocol` (`testCommands`) |
| A53 | Nitrokey z kilkoma lub kilkunastoma kontami (lista dłuższa niż 256 bajtów) nie pokazuje żadnego | `yk_oath_session.cpp` (`sendApdu()`) | wysoka | kod Nitrokey, test | 1 | naprawione: `test_oath_device` (`testListsMoreThanOneAnswerHolds`); do sprawdzenia na prawdziwym kluczu |
| A54 | Zapisane hasła i inne wpisy Nitrokeya bez kodów pokazywane jako konta HOTP | `nitrokey_secrets_oath_protocol.cpp` (`parseCredentialListV1()`) | średnia | kod Nitrokey, test | 1 | naprawione: `test_oath_device` (`testListsOnlyAccountsWithCodes`). Nowe konto nie może też zastąpić takiego wpisu o tej samej nazwie (`testRefusesToOverwriteOtherEntries`) |
| A55 | Znany klucz ma w ustawieniach nazwę, model i numer seryjny z chwili startu usługi, także gdy przy podłączeniu okazały się inne | `daemon/dbus/oath_device_object.cpp` (`connectToDevice()`) | niska | czytanie | 3 | naprawione: `test_key_models` (`testTellsClientsWhatIsNewAboutKey`, `testKeepsWhatKeyDoesNotTellAnyMore`), `test_yubikey_proxy` (`testNoticesWhatIsNewAboutKey`) |
| A56 | GnuPG nie dostaje klucza, dopóki działa usługa: domyślnie używa własnego sterownika USB zamiast `pcscd`, a z `disable-ccid` chce klucza na wyłączność. Razem działają dopiero z `disable-ccid` i `pcsc-shared` w `~/.gnupg/scdaemon.conf` | stałe połączenie z kartą (`daemon/oath/oath_device.h`) | niska | sprawdzone z prawdziwym `pcscd` i GnuPG 2.4.9 | zakończenie (README) | otwarte |
| A57 | Uszkodzony klucz, który poda 32 cyfry kodu albo więcej, wywraca usługę zaraz po włożeniu (dzielenie przez zero) | `daemon/oath/oath_protocol.cpp` (`formatCode()`) | niska | test (`SIGFPE`) | 1 | naprawione: `test_oath_protocol` (`testFormatCodeOfUnusualKeys`) |
| A58 | Nie da się zmienić ani usunąć hasła klucza, który już je ma: usługa wybiera aplikację OATH drugi raz, a klucz zapomina wtedy, że podano stare hasło | `daemon/oath/yk_oath_session.cpp` (`setPassword()`) | wysoka | recenzja etapu 1, test | 1 | naprawione: `test_oath_device` (`testChangesPassword`, `testChangesPasswordOnlyWithOldOne`) |
| A59 | Po ponownym dodaniu konta pod tą samą nazwą usługa podaje kod ze starego sekretu, dopóki nie minie jego okres | `daemon/services/credential_service.cpp` (`m_codeCache`) | wysoka | recenzja etapu 1, test | 1 | naprawione: `test_oath_dbus_service` (`testCopiesCodeOfNewSecret`, `testUsesCodeAgainWhileItIsValid`) |
| A60 | Konto HOTP, którego nazwa zaczyna się od liczby i ukośnika, traci tę część nazwy; okres zapisuje się tak tylko dla TOTP | `daemon/oath/oath_protocol.cpp` (`parseCredentialId()`) | niska | recenzja etapu 1, yubikit | 3 | naprawione: `test_oath_protocol` (`testNames`) |
| A61 | Otwarte okno dodawania konta przeżywało usługę: zostawało razem z sekretem, a jego przyciski odwoływały się do usługi, której już nie było (tylko między zamknięciem usługi a końcem procesu) | `daemon/services/credential_service.cpp` | niska | test | 2 | naprawione: `test_oath_dbus_service` (`testStopsWithOpenDialog`) |
| A62 | Po dodaniu konta przez okno klucz był odczytywany dwa razy | `daemon/services/credential_service.cpp` (`saveCredentialToDeviceAsync()`) | niska | test | 2 | naprawione: `test_add_credential` (`testDialogSavesOnlyOnce`) |
| A63 | `systemctl stop` i wylogowanie (SIGTERM) kończyły daemona w środku pracy, np. między zmianą hasła klucza a zapisaniem go w portfelu | `daemon/main.cpp` | średnia | test | 2 | naprawione: `test_daemon_process` (`testStops`, `testFinishesRequestBeforeItStops`, `testStopsAlthoughOtherApplicationKeepsKey`, `testStopsAlthoughWalletIsLocked`) |
| A64 | KRunner i okno ustawień zapisują się na sygnały klucza dopiero po jego zgłoszeniu. Klucz, który zdążył wczytać konta wcześniej, zostawał u nich bez kont do następnego włożenia | `shared/dbus/oath_manager_proxy.cpp` (`onInterfacesAdded()`) | wysoka | test | 2 | naprawione: `test_yubikey_proxy` (`initTestCase`). Nowy model w etapie 6 ma zapisać się na sygnały przed `GetManagedObjects()` |
| A65 | Nazwy kont zostają w bazie, jeśli pamięć podręczną wyłączono, gdy daemon nie działał | `daemon/services/oath_service.cpp` | niska | recenzja, test | 2 | naprawione: `test_oath_dbus_service` (`testForgetsAccountsWhenCacheIsSwitchedOff`) |
| A66 | Powiadomienie z kodem zostaje na ekranie, dopóki ktoś go nie zamknie. Plasma odrzuca powiadomienie takie samo jak poprzednie, jeśli nie minęła sekunda, a program gubił wtedy numer pokazanego | `daemon/workflows/notification_orchestrator.cpp` | średnia | dziennik z pierwszego sprawdzenia, test | 3 | naprawione: `test_notification_orchestrator` (`testRefusedUpdate_DoesNotLeaveNotificationOpen`, `testShowCodeNotification_RefusedLeavesTheOldOneInUse`). W etapie 4 sprawdzić to samo dla `KNotification` |
| A67 | Okno dodawania konta nie ma ikony: wczytuje ją z zasobu, którego nie ma | `daemon/ui/add_credential_dialog.cpp:46` | niska | czytanie | 3 | naprawione: ikona `yubikey-oath` z motywu. Test sprawdza tylko, że jej plik istnieje (`test_device_model`), bo w testach nie ma motywów ikon; okno obejrzeć przy sprawdzeniu |
| A68 | Konto Nitrokeya o nazwie od 128 bajtów nie daje kodów, bo komenda podaje jej długość w złym zapisie | `daemon/oath/oath_protocol.cpp` (`createCalculateCommand()`) | niska | kod Nitrokey, test | 3 | naprawione: `test_oath_device` (`testWorksWithLongNames`) |
| A69 | Nowa nazwa dłuższa niż 64 bajty bywa ucięta w środku litery. Takie konto nie daje kodów i nie da się go usunąć | `daemon/oath/oath_protocol.cpp` (`storedName()`) | niska | czytanie, test | 3 | naprawione: `test_oath_device` (`testShortensNameAfterWholeLetter`) |
| A70 | Uszkodzony klucz, którego odpowiedź się nie kończy, zajmuje wątek roboczy na zawsze | `daemon/oath/yk_oath_session.cpp` (`sendApdu()`) | niska | czytanie, test | 3 | naprawione: `test_oath_device` (`testGivesUpOnEndlessAnswer`) |
| A71 | Przy włączonej pamięci podręcznej ostatnie konto klucza wracało na listę po usunięciu, a konto dodane do 5 s po odczycie nie było zapamiętywane | `daemon/services/credential_service.cpp` (`getCredentials()`), `daemon/services/oath_service.cpp` (`shouldSaveCredentialsToCache()`) | średnia | czytanie, test | 3 | naprawione: `test_oath_dbus_service` (`testRemembersAccountsOfKey`), `test_password` (`testDeletesLastAccount`), `test_credential_service` (`testUsesCacheUntilKeyIsRead`). Ustawienie `CredentialSaveRateLimit` znika, bo nic już nie robi |
| A72 | Gdy nikt nie dotknie klucza albo brakuje hasła, zamiast powodu pojawia się wewnętrzna nazwa błędu (`OATH_ERROR_PASSWORD_REQUIRED`) | `daemon/oath/yk_oath_session.cpp`, `daemon/oath/oath_error_codes.h` | średnia | czytanie, ykman, test | 3 | naprawione: `test_oath_dbus_service` (`testTellsThatKeyWasNotTouched`, `testTellsWhyThereIsNoCode`), `test_add_credential` (`testDialogTellsThatPasswordIsMissing`), `test_oath_protocol` (`testErrors`). Do sprawdzenia na prawdziwym YubiKeyu (postój 2): specyfikacja nie podaje, jakim słowem statusu odpowiada klucz, którego nikt nie dotknął |
| A73 | YubiKey Nano i 5Ci pokazywane jak zwykłe modele, a klucze FIPS bez dopisku, bo nikt nie ustawiał wariantu ani serii | `daemon/oath/yubikey_oath_device.cpp` | niska | yubikit, test | 3 | naprawione: `test_device_model` (`testYubiKeys`), `test_device_details` (`testManagement`) |
| A74 | Zeskanowanie kodu QR odznacza „Wymagaj dotyku”, choć kod nic o tym nie mówi | `daemon/ui/add_credential_dialog.cpp` (`fillFieldsFromQrData()`) | niska | test | 3 | naprawione: `test_add_credential` (`testFillsFieldsFromQrCode`) |
| A75 | Log nazywa CALCULATE ALL „SELECT”, bo obie komendy mają ten sam bajt instrukcji | `daemon/utils/secure_logging.cpp` | niska | test | 3 | naprawione: `test_secure_logging` (`testSafeApduInfo_SameInstruction`) |

### B. Budowa programu

| ID | Ustalenie | Miejsce | Etap | Wynik |
|---|---|---|---|---|
| B01 | Dwie równoległe drogi wykonania akcji (obiekt wpisu i koordynator po ponownym włożeniu klucza) z różnym zachowaniem | `daemon/dbus/oath_credential_object.cpp`, `daemon/actions/`, `daemon/workflows/` | 4 | otwarte |
| B02 | W procesie KRunnera żyje wtyczka, proxy, pamięć podręczna i okna (razem ok. 4,5 tys. linii) | `krunner/`, `shared/dbus/`, `shared/ui/` | 5 | otwarte |
| B03 | Sygnał o kluczu przechodzi przez pięć klas; `OathService` to głównie przekazywanie; deklaracje bez definicji | `daemon/services/oath_service.h:355,364`, `credential_service.h:163,174` | 7 | otwarte |
| B04 | `listDevices()` wygląda na odczyt, a pisze do bazy i czyta portfel | `device_lifecycle_service.cpp` | 7 | otwarte |
| B05 | Klasy YubiKey i Nitrokey mają prawie identyczne konstruktory, które rozmawiają z kartą; „blokada → transakcja → hasło → operacja” powtórzone 4–5 razy | `daemon/oath/*_oath_device.cpp`, `oath_device.cpp` | 7 | w większości zrobione w etapie 3: jedna klasa `OathDevice`, `OathDevice::open()` i `withCard()`; testy usług na `VirtualPcsc` w etapie 7 |
| B06 | Reset karty: zagnieżdżona pętla, koordynator i osobny wątek zamiast jednego wywołania | `yk_oath_session.cpp:119`, `daemon/infrastructure/device_reconnect_coordinator.cpp` | 1 | usunięte już w etapie 1: ta droga nigdy nie działała (A07), a nowe połączenie z kroku 1.8 nie może istnieć obok niej |
| B07 | Komendy do karty składane bajt po bajcie, 5–6 ręcznych pętli TLV | `oath_protocol.cpp`, `management_protocol.cpp`, `nitrokey_secrets_oath_protocol.cpp` | 3 | zrobione: `apdu.{h,cpp}`, `tlv.{h,cpp}`, a w nich jedyna pętla; bajty komend porównane z yubikit |
| B08 | Warstwa protokołu zwraca przetłumaczone teksty zamiast rodzajów błędów | `yk_oath_session.cpp`, `nitrokey_oath_session.cpp` | 3 | zrobione: `src/daemon/oath_error.h` (rodzaje), `src/daemon/ui/error_text.cpp` (teksty), błędy D-Bus `pl.jkolo.yubikey.oath.Error.*` |
| B09 | 885 linii obsługi dwóch tabel, ręczna migracja bez numeru wersji schematu | `daemon/storage/oath_database.cpp` | 7 | otwarte |
| B10 | Dwie prawie identyczne klasy konfiguracji i nieużywany opis `.kcfg` | `daemon/config/`, `krunner/config/`, `shared/config/` | 2 | zrobione: `LiveSettings` zamiast obu klas i ich interfejsu, także w testach; interfejs `ConfigurationProvider` zniknął od razu, bo klasa z KConfig ma te same metody |
| B11 | 2,5 tys. linii ręcznych proxy D-Bus zamiast generowanych interfejsów; 15 połączeń przez `SLOT()` | `shared/dbus/` | 6 | otwarte |
| B12 | Własne okna haseł (ok. 700 linii) zamiast gotowych z KDE | `shared/ui/` | 5, 6 | otwarte |
| B13 | Część wspólna korzysta z nagłówków daemona | `shared/dbus/oath_manager_proxy.cpp:7`, `shared/utils/device_name_formatter.cpp` | 2, 6 | w części: `device_name_formatter` jest w daemonie (etap 2), `oath_manager_proxy.cpp` zniknie w etapie 6 razem ze swoim nagłówkiem daemona |
| B14 | Martwy kod: `async_waiter.*`, `parseYkmanOutput()`, `reconnectCard()` (usunięte z B06), `cancelPendingOperation()`, `hasConnectedDevices()`, pośrednie metody `OathService`, stare typy D-Bus | różne | 2 | zrobione: ok. 2100 wierszy mniej; to, czego nie używa żaden program, wskazał linker (`--gc-sections`), a testy usuniętych funkcji sprawdzają teraz te, których program używa |
| B15 | Zbędne opakowania: `DeferredExecution`, `FormatOptionsBuilder`, `CredentialFormatter`, `CredentialFinder`, ręczne porównania `Version` | `shared/`, `daemon/utils/` | 2, 3, 5 | częściowo: `DeferredExecution` i ręczne porównania `Version` usunięte, reszta w etapie 5 |
| B16 | Trzy osobne instancje klienta powiadomień | `daemon/actions/`, `daemon/services/credential_service.cpp`, `daemon/services/oath_service.cpp` | 4 | otwarte |
| B17 | `AsyncResult` używany tylko we własnym nagłówku, `DBusConnectionHelper` tylko przez klienta powiadomień | `shared/common/async_result.h`, `shared/dbus/dbus_connection_helper.h` | 2, 4 | częściowo: `AsyncResult` usunięty, `DBusConnectionHelper` w etapie 4 |
| B18 | Klient podaje stałą wersję „2.0.0” i obsługuje właściwość `Credentials`, której nie ma | `shared/dbus/oath_manager_proxy.cpp:56,431` | 6 | otwarte |

### C. Budowanie, testy, pakiet, dokumentacja

| ID | Ustalenie | Miejsce | Etap | Wynik |
|---|---|---|---|---|
| C01 | Każdy test kompiluje źródła programu od nowa; 958 linii CMake, 283 wpisy źródeł | `tests/CMakeLists.txt` | 2 | zrobione: biblioteka `yubikey_oath_core`; `tests/CMakeLists.txt` 935 → 137 linii, kompilacji 548 → 215 |
| C02 | clang-tidy włączony domyślnie jako błąd; z wersją 23 budowanie nie przechodzi | `CMakeLists.txt`, `.clang-tidy` | 2, zakończenie | zrobione: `src/` bez uwag; reguły obejmują teraz nagłówki i analizator, których przez błędy w `.clang-tidy` nigdy nie sprawdzano (analizator nie znalazł usterki); preset `clang-tidy` |
| C03 | Brak minimalnych wersji Qt i KF; CMake 3.16, ECM 6.0.0 | `CMakeLists.txt` | 2 | zrobione: CMake 3.25, Qt 6.12, KF i ECM 6.33; przestarzałe API nie jest deklarowane |
| C04 | Prawdopodobnie zbędne zależności: Qml, Quick, QuickWidgets, ConfigWidgets, KWayland (rozstrzygnie kompilacja) | `CMakeLists.txt`, `src/*/CMakeLists.txt` | 2, 4 | zrobione: Qml, Quick, QuickWidgets, ConfigWidgets, KWayland, Xtst i xkbcommon usunięte, program kompiluje się bez nich; libportal i X11 znikną w etapie 4 |
| C05 | CI nie egzekwuje clang-tidy (`\|\| true`), buduje to samo kilka razy, wywołuje `podman` w obrazach, które raczej go nie mają | `.gitlab-ci.yml`, `Containerfile` | 2 | zrobione: jedno budowanie, zadania `build`, `test` i `clang-tidy` przeszły w kontenerze tymi samymi poleceniami. Pełny przebieg na GitLabie dopiero po wypchnięciu. Zadania wydania nie działają i zostały bez zmian (`docs/CI_CD.md`) |
| C06 | Brak pliku licencji; pliki i README podają GPL 2.0+, paczka, kontener i znaczek w README 3.0; obcy nagłówek w `version.h.in` | nagłówki SPDX, `README.md:7,346`, `yubikeyrunner.json`, `Containerfile:192`, PKGBUILD | 2 | zrobione: `LICENSE`, GPL-3.0-or-later we wszystkich plikach źródłowych, w README i metadanych; `version.h.in` zastąpiło `ecm_setup_version()` |
| C07 | README opisuje inne wersje, klasy, skróty i adres repozytorium | `README.md` | zakończenie | otwarte |
| C08 | Metadane wtyczki z adresami zastępczymi; dwa nieinstalowane pliki `.desktop` | `krunner/yubikeyrunner.json`, `krunner/plasma-runner-yubikey.desktop`, `config/kcm_krunner_yubikey.desktop` | 2, 5 | zrobione: autor i adres projektu w `yubikeyrunner.json`, oba pliki `.desktop` usunięte; opis runnera jako usługi D-Bus w etapie 5 |
| C09 | Ikony powstają z ImageMagickiem przy każdym budowaniu | `scripts/generate-icon-sizes.sh` | 2 | zrobione: gotowe ikony w `icons/hicolor`, zdjęcia w `icons/source`; te same 94 pliki co w 2.6.0, obrazy co do piksela |
| C10 | Emulator kluczy odbiega od specyfikacji (format CALCULATE, licznik, hasło); brak testów HOTP i okresów ≠ 30 s | `tests/mocks/virtual_*.cpp` | 1 | zrobione: `VirtualYubiKey` i `VirtualNitrokey` według specyfikacji, `test_virtual_key` z wartościami z RFC 4226 i 6238; HOTP i inne okresy w `test_oath_device` i `test_oath_dbus_service` |
| C11 | Środowisko testów całego daemona (symulowany czytnik, KWin, portfel) istnieje tylko w katalogu tymczasowym | `/tmp/claude-1000/s/998029688188/scratchpad` | 0 (kopia), 2 | zrobione: `tests/fakes/`, `DaemonProcess` (`test_daemon_process`, `test_yubikey_proxy`) i `tests/manual/` z prawdziwym `pcscd` i KWalletem (`check_pcscd`, `check_kwallet`); zwykłe `ctest` nie dotyka już sesji ani klucza |
| C12 | Moduł ustawień leży poza zwyczajowym `kf6/krunner/kcms` (działa, ale nietypowo) | `src/config/CMakeLists.txt` | 6 | otwarte |
| C13 | Nieaktualny, nieużywany `yubikey_oath.pot` | `src/shared/po/` | 2 | zrobione: `po/pl/yubikey_oath.po`, `ki18n_install()`, `scripts/messages.sh` aktualizuje tłumaczenia (5 nieużywanych tekstów usuniętych) |
| C14 | Testy wyłączają `QT_NO_CAST_FROM_ASCII` | `tests/CMakeLists.txt` | nie robimy | świadomie zostawione: kosztowne, bez wpływu na program |

### D. Co dają nowsze Qt, KDE Frameworks i Plasma

| ID | Możliwość | Zastępuje | Etap | Wynik |
|---|---|---|---|---|
| D01 | Runner przez D-Bus z tokenem aktywacji okna i własnym modułem ustawień | wtyczkę w procesie KRunnera | 5 | otwarte |
| D02 | `KModifierKeyInfo` (stan klawiszy z KWin) | czytanie `/dev/input` i odpytywanie co 30 ms | 4 | otwarte |
| D03 | Portal z symbolami klawiszy (keysym), asynchronicznie przez QtDBus | tabelę układu amerykańskiego, libportal i zagnieżdżone pętle | 4 | otwarte |
| D04 | `KNotification` | własnego klienta powiadomień | 4 | otwarte |
| D05 | KConfigXT; `KConfig::sync()` jest przestarzałe od 6.33 (`config/oath_config.cpp:167`) | dwie klasy konfiguracji | 2 | zrobione: `OathSettings` z `oath_settings.kcfg`; okno ustawień przez `KCModule::addConfig()` (`test_kcm`) |
| D06 | Moduł ustawień na `KQuickManagedConfigModule` | ręczne wczytywanie, zapis i rysowanie listy | 6 | otwarte |
| D07 | `QT_ENABLE_STRICT_MODE_UP_TO`, wyłączanie przestarzałego API przez ECM | ręczne pilnowanie starego API | 2, zakończenie | częściowo: przestarzałe API wyłączone przez ECM w etapie 2, tryb ścisły Qt w zakończeniu |
| D08 | `std::expected`, inicjalizatory nazwane, `<=>` | `Result<T>`, `FormatOptionsBuilder`, `Version` | 3, 5 | częściowo: `std::expected`, inicjalizatory nazwane i `<=>` w etapie 3, `FormatOptionsBuilder` w etapie 5 |
| D09 | `qt_add_dbus_interface` i `QDBusPendingReply` | `QDBusInterface` z blokującą introspekcją | 6 | otwarte |
| D10 | `KPasswordDialog`, `KMessageDialog`, `KPasswordLineEdit` | własne okna haseł i pytań | 5 | otwarte |
| D11 | Plasma 6.8 nie ma sesji X11 | cały kod X11 | 4 | otwarte |
