# Stage 00 — development baseline

**Decision: Stage 00 accepted on Wi-Fi; the mobile-data login issue remains open.** Inspected on 2026-11-24 against mobile
`1237730` and device `3d92260`. Use the existing development host and Android
debug signing key for the Pixel checks.

| Check | Result |
| --- | --- |
| Android configuration | Source inspection: Gradle and `google-services.json` agree on `com.example.tomato_app`; FlutterFire and the Android configuration target `tomato-69b63`. |
| Firebase startup | `lib/main.dart` awaits Firebase and Google Sign-In initialization before displaying the app. User confirmed successful launch and sign-in on the Pixel 10a. |
| Flutter checks on development host | Passed after switching the two deprecated imports to the existing `material_ui` dependency: `flutter analyze` found no issues, `flutter test` passed (1 test), and the debug APK built. |
| Firmware build | **Passed.** `pio run -e ili9341` produced `firmware.bin` with PlatformIO 6.2.0, Espressif 32 8.0.0 and Arduino-ESP32 3.3.12. Flash: 288,944 bytes (22%); RAM: 22,980 bytes (7%). |
| ESP32 USB upload | Passed: firmware hashes verified and board reset. User confirmed `PlatformIO ready!` appeared and taps displayed coordinates. |
| Pixel authentication | User confirmed all 10 Google logout/login cycles passed on Wi-Fi, the same account remained signed in after force-stop and reopen, and email/password sign-in worked. |

The original widget test referenced `MyApp` and counter controls that do not
exist in Sauce Mode. Its replacement exercises the real `LoginScreen` without
network access. It does not verify either identity provider. No application
dependencies, authentication code, signing settings or firmware were changed.

For the current firmware behavior, see the [device guide](../../device/README.md).
The acceptance observations below are from the original baseline.

## Automated checks and builds

From `mobile/`, on the development host:

```sh
flutter --version
flutter doctor -v
flutter pub get
flutter analyze
flutter test
flutter build apk --debug
```

From the repository root:

```sh
pio --version
pio run
```

The firmware uses Arduino on `esp32dev`, TFT_eSPI and XPT2046_Touchscreen.
TFT_eSPI warned that its own touch functions are disabled and reported an unused
variable. The firmware reads touch through XPT2046_Touchscreen instead.

## Physical acceptance run

1. Connect and unlock the Pixel 10a, authorize USB debugging, then run
   `flutter devices` and `flutter run -d <pixel-id>` from `mobile/`.
2. Tap **Continue with Google**. Verify **Successfully logged in!** and the
   expected account. Record whether startup and this initial login succeeded.
3. Complete **10 additional logout/login cycles**. Each time, verify **Log out**
   returns to the login screen and selecting the account returns to the signed-in
   screen with the same Firebase UID. Record each outcome, including retries.
4. While signed in, run `adb -s <pixel-id> shell am force-stop com.example.tomato_app`.
   Reopen from the launcher without clearing storage or reinstalling. Verify the
   same user is signed in without another account prompt.
5. Log out. Choose **Continue with email** and sign in using an existing
   email/password test account. Verify the expected account and log out.
6. Connect the ESP32 with a data cable. From the repository root, run `pio device list`,
   then `pio run -t upload --upload-port <port>`. After reset, verify
   `PlatformIO ready!` appears and tapping the screen displays raw coordinates.

### Intermittent authentication errors

User reports the login issue occurs on mobile data and goes away on Wi-Fi.
Wi-Fi is a workaround; the failing authentication step, error code, frequency
and root cause remain unknown. For each failure, record the attempt number,
whether it followed restart/logout, the displayed `FAILED AT` stage and error
code. Check debug output for `Google sign-out warning` even if logout returned
to the login screen. Redact account identifiers and omit credentials. Record a
successful retry separately; it does not resolve the original failure.
