# Stage 04 — connect the Pixel to the Sauce Mode in front of you

**Goal:** scan the ESP32's screen *in the Sauce Mode app* and see **Secure
connection verified** on both screens, next to the same device ID. A BLE scan
alone does not pass. Registration and Wi-Fi setup are not part of this test.

## 1. Install the new firmware (Mac → ESP32)

Plug in the ESP32 by USB. Open Terminal on the Mac and run:

```sh
cd /path/to/tomato-timer
pio run
pio device list
```

If the serial port is `/dev/cu.usbserial-3120`, run the following command.
Otherwise replace that port with the one you just found:

```sh
pio run -t upload --upload-port /dev/cu.usbserial-3120
```

Wait for `SUCCESS` and the QR to appear. **The QR screen looks much like
Stage 03. You still need this upload:** the previous firmware only advertised.

## 2. Run the new app (Mac → Pixel)

Use the Stage 02 local Firestore setup so the signed-in account shows **Set up
your Sauce Mode**. If that emulator is still running with an empty database, keep
it running. Otherwise open a terminal and run:

```sh
cd /path/to/tomato-timer/backend
npx firebase emulators:start --config ../firebase.json --project tomato-69b63 --only firestore
```

Leave that window open. Plug the Pixel into USB, unlock it, keep it on Wi-Fi
for Firebase login, and turn on Bluetooth. In a **different terminal** run:

```sh
cd /path/to/tomato-timer/mobile
flutter pub get
flutter analyze
flutter test
flutter build apk --debug
SDK_DIR="$(sed -n 's/^sdk\.dir=//p' android/local.properties)"
"$SDK_DIR/platform-tools/adb" -s 69291JEA337270 reverse tcp:8080 tcp:8080
flutter run -d 69291JEA337270 --dart-define=LOCAL_FIRESTORE=true
```

Use `flutter devices` if the Pixel ID has changed. Stop any old `flutter run`
first; new native plugins require a full rebuild. If you land on Activities
instead of welcome, the local test database still has a device link: restart
the disposable emulator without importing fixtures, then log out and back in.

## 3. What to tap and what to expect

1. **Connect.** On the Pixel sign in, tap **Set up your Sauce Mode → Scan real
   Sauce Mode**. Allow Camera and aim at the board. Check that the name on the
   phone matches the board; tap **Connect securely** and allow Nearby devices.
   Wait for **Secure connection verified** on both screens.
2. **Disconnect/reconnect.** Tap **Disconnect**. The board should return to its
   scan prompt. Tap **Scan real Sauce Mode** and connect again. Also try unplugging
   the ESP32 while connected: the phone should leave the verified screen and
   offer **Scan again**. Plug it back in before retrying.
3. **Wrong proof, one board.** Scan the QR and stop at **Connect securely**.
   Press EN/reset on the ESP32. Wait until it shows its new QR. *Without*
   rescanning, tap **Connect securely**. The name still matches, but the old
   proof must not work. A verification failure or disconnect is expected.
   Tap **Scan again**, scan the new QR and confirm connection now succeeds.
4. **Bluetooth off.** Disconnect, scan the QR, turn Bluetooth off in the Pixel's
   Quick Settings, then tap **Connect securely**. Expect an error, not success.
   Turn Bluetooth back on and retry with a fresh scan.
5. **Finish.** Disconnect and return to welcome. The account should still be
   unlinked. No Wi-Fi password, system Bluetooth pairing PIN, or backend
   registration is expected. No second ESP32 is required for the stale-proof
   test; substitution by a second physical peripheral has not been tested.

Report the build outcome plus `connect / reconnect / stale proof / Bluetooth
off: pass or fail`. For a failure share the displayed error and which step
failed. Keep the QR and its decoded proof private.

## What changed

- `device/src/main.cpp`, `secure_ble.h`, `secure_ble.cpp`, `device/README.md`:
  same persisted identity and QR format. Use the ESP32 hardware entropy source
  during boot, derive a fresh SRP verifier, then start Espressif's bundled
  protocomm BLE transport with **only** `prov-session` and `tomato-id`.
  The firmware checks for Security 2 patch 1. No Wi-Fi endpoint is installed.
- `mobile/lib/secure_ble.dart`: require the exact QR format, advertised ID and
  Sauce Mode service. Pin Security 2 patch 1 (SRP-6a mutual proof, incrementing
  AES-GCM nonces). After the handshake the only application request is `id`:
  both request and reply are encrypted and the returned ID must equal the QR
  ID. Keep session state in memory until disconnect. No ownership writes.
- `mobile/lib/secure_connect_screen.dart`, `mock_setup.dart`: camera scan,
  target confirmation, progress, failure, disconnect and retry; the earlier
  mock flow remains selectable. `android/app/src/main/AndroidManifest.xml`:
  camera, Bluetooth scan/connect, and location for pre-Android-12 scanning.
- `mobile/pubspec.yaml`, `pubspec.lock`, generated plugin registrations:
  `mobile_scanner` 7.5.0 (camera), `universal_ble` 2.3.0 (radio/permissions),
  `esp_prov_ble_universal` and `esp_prov_core` 0.1.0 (GATT and Security 2).
- `mobile/test/secure_ble_test.dart`: QR validation, service/name matching,
  and rejection of an unauthenticated reply before the identity endpoint.

## Verification status

`ili9341` firmware build passed (1,171,700 bytes of flash, 42,060 bytes of
static RAM); the existing host QR/ID test passed. Flutter 3.50.1 analysis
passed and all 6 app tests passed. An additional isolated run against the
pinned provisioning package's simulated SRP server passed 3 cases: correct
credentials and ID, wrong proof, and a different ID inside an authenticated
reply. Simulation does not test Android permissions, GATT timing or RF.

**Stage 04 accepted.** The user reported that the development-host build,
upload and one-board Pixel/ESP32 acceptance run passed: matching IDs and
verified connection on both screens, disconnect/reconnect, stale QR proof
rejection, Bluetooth-off recovery and no account link created. Substitution
by a second physical board was not tested; the identity mismatch case was
verified in simulation. Android is the
supported target for this stage. The existing prototype credential-storage
and QR visibility assumptions from Stage 03 still apply.
