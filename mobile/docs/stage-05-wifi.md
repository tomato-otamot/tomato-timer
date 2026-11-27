# Stage 05 — give the physical Sauce Mode a Wi-Fi connection

**What you are testing:** after you scan the board, the Pixel sends Wi-Fi
settings through the verified BLE session. The **board**, not the Pixel,
must join the router, get an IP address, and reach Firebase over verified
HTTPS. Rebooting the board should not require re-entering the password.
There is still no account registration.

## Install both updates

1. Connect the ESP32 to your Mac. In Terminal run:

   ```sh
   cd /path/to/tomato-timer
   pio run
   pio device list
   pio run -t upload --upload-port /dev/cu.usbserial-3120
   ```

   Substitute the listed ESP32 port if it has changed. Wait for `SUCCESS` and
   the board's QR screen. Use the normal **USB upload**, not erase-flash.
   The bigger firmware uses the standard `min_spiffs` partition layout: the
   app slots grow, unused filesystem space shrinks, and NVS stays at its
   original address so the board identity survives.

2. Connect and unlock the Pixel. Use the same unlinked account and local
   Firestore setup as Stage 04. Keep the emulator terminal running. If it is
   stopped, open a terminal and start it:

   ```sh
   cd /path/to/tomato-timer/backend
   npx firebase emulators:start --config ../firebase.json --project tomato-69b63 --only firestore
   ```

3. In another terminal run:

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

   The emulator is for the **phone's ownership check**. The ESP32 HTTPS test
   uses the public internet; it does not try to contact the Mac.

## What to do on the Pixel and ESP32

1. **Valid network:** sign in, tap **Set up your Sauce Mode → Scan real Sauce Mode**,
   scan the board and tap **Connect securely**. Below **Secure connection
   verified**, enter the exact name and password of a 2.4 GHz personal network
   and tap **Send Wi-Fi settings**. Expect a device IP, then **Wi-Fi connected.
   Firebase HTTPS reachable.** A verified BLE connection alone does not pass.
2. **Restart:** unplug/replug the ESP32. Scan its new QR and reconnect. Do
   **not** send any settings. The IP and successful HTTPS status should
   return on their own. This verifies persistence.
3. **Wrong password:** submit the right name with a deliberately wrong
   password of at least eight characters. Within about 20 seconds the phone
   should report that joining failed, with no IP. Correct the password and
   submit again without restarting either device. Expect success.
4. **Missing network:** use a made-up network name and an eight-character or
   longer test password. Expect network not found or join failure (the router
   and driver determine how specific the error is). Restore the valid settings.
5. **Interrupted Wi-Fi:** use a test router or 2.4 GHz hotspot you control.
   Turn it off immediately after tapping Send. BLE must remain available.
   Turn it back on; retry if the new settings had not yet been saved.
6. **Router vs internet:** leave the test router's Wi-Fi running but disconnect
   its internet uplink. Send the valid settings again. Expect an IP and
   **Wi-Fi connected, but Firebase HTTPS could not be verified**. Restore
   internet; the device retries the HTTPS check automatically. If the router
   itself is offline instead, expect a join/lost-link status rather than a
   backend status.
7. **Logs:** use a disposable test-network password. Watch the `flutter run`
   terminal and, in a separate terminal under `device/`, run
   `pio device monitor -b 115200 --port /dev/cu.usbserial-3120` during a
   submission. Confirm neither output contains the password or QR proof.
   Wi-Fi status and local IP are expected. Close the monitor with Ctrl+C.

Report `valid/IP/HTTPS`, `reboot`, `wrong password + retry`, `missing SSID`,
`Wi-Fi interruption`, `backend unreachable + recovery`, and `logs`: pass/fail.
For a failure, share the **status text** rather than credentials.

## Implementation and verification

- **Firmware:** `device/src/wifi_packet.h`, `wifi_setup.{h,cpp}`,
  `secure_ble.cpp`, `platformio.ini`, `device/README.md`. One encrypted
  `tomato-wifi` endpoint serves the session that completed the identity check.
  A FreeRTOS worker handles Wi-Fi, DHCP, time sync, HTTPS, persistence and
  retries so BLE remains responsive. Save only after receiving an IP, even
  if the backend is unavailable. Invalid attempts never replace the last saved
  network. Wi-Fi driver storage is RAM; one NVS blob stores last-good settings.
- **Flutter:** `lib/wifi_protocol.dart`, `wifi_setup_form.dart`,
  `secure_ble.dart`, `secure_connect_screen.dart`. The form validates credentials,
  masks and clears the accepted password, and reads status over BLE. All
  requests reuse the existing Security 2 session and are serialized to keep
  AES-GCM counters in sync. A failed encrypted exchange requires a fresh scan.
- **Protocol:** encrypted `[0]` reads status. Encrypted
  `[1, ssidByteLength, ...ssidUtf8, ...passwordAscii]` submits settings.
  Encrypted replies contain only `state|IPv4` (address empty before DHCP).
  The probe makes a read-only, unauthenticated Firestore GET with TLS 1.2,
  hostname validation, network time and the four public Google Trust Services
  roots from `https://pki.goog/roots.pem` (`device/src/gts_roots.h`). Review
  those anchors if Google changes its trust chain. HTTP 200, 401, 403 or 404
  proves reachability, not access rights. DNS, time sync, TLS and backend
  failures are reported separately from joining the router.
- **Scope:** 1–32 SSID bytes, 8–63 printable ASCII password characters,
  WPA2-compatible personal networks. No open/enterprise or captive-portal
  workflow. Prototype NVS is not encrypted at rest. The phone does not persist
  credentials. Provisioning stays enabled after success. No Firebase credentials
  or ownership changes are involved. The HTTPS probe uses `mobizt/ESP_SSLClient`
  3.1.3 (BearSSL, one shared TLS record buffer). BLE still uses Espressif Security 2.
- **Automated:** `flutter analyze` clean, all nine Flutter tests passed,
  both firmware host tests passed, and `ili9341` builds with the new partition
  layout. The new tests are `mobile/test/wifi_setup_test.dart` and
  `device/test/host/wifi_packet.cpp`. To repeat the host test from the repository root:

  ```sh
  c++ -std=c++11 -Wall -Wextra -Werror device/test/host/wifi_packet.cpp -o /tmp/tomato-wifi-test
  /tmp/tomato-wifi-test
  ```

**Physical result so far:** Wi-Fi join worked. Serial diagnostics confirmed
`mbedtls_ssl_setup = -0x7F00` (SSL allocation failure), before certificate
verification. The firmware now starts a single-connection BLE-only controller
and releases unused Bluetooth Classic memory. A physical retest still failed at
TLS setup or handshake (`-0x0010`: big-integer allocation failure). The subsequent
single-buffer client passed a physical reachability test: the board obtained an
IP, logged `verified TLS, HTTP 403`, and reached `ready`. The probe does not
authenticate, so access denial is expected. The user confirmed the Pixel
remained connected over BLE during this successful HTTPS check and the Pixel
app displayed **Firebase HTTPS reachable**. The user also confirmed the reboot
check: the ESP32 rejoined its saved network and the Pixel showed the device IP
and HTTPS success without resubmitting credentials on the first reset. On the
next reset the board again obtained an IP, but its clock was not ready within
the old 10-second window. No TLS request was attempted on that check. On the
same boot the automatic retry verified TLS, received HTTP 403 and reached
`ready` without another Wi-Fi join. The new
firmware reports `waiting-for-time` and checks the clock every second while
SNTP runs; it attempts HTTPS once time is available. Repeated-reset verification
of this change is pending. If waiting persists for several minutes, check DNS
and outbound NTP (UDP port 123) on the test network. A host TLS
1.2 request with the selected roots returned
HTTP 404. With the updated firmware and serial monitor
open, press EN/reset and capture the `Sauce Mode HTTPS:` line. It distinguishes an
unsynchronized clock from a transport/TLS error or a verified HTTP response.
The saved network is sufficient; no need to send the password again.
**Handoff to Stage 06:** user reported the other manual checks passed and
approved proceeding with checks 5 (interrupt Wi-Fi during submission) and
6 (router reachable but internet uplink unavailable and then restored) **not
run**. These two recovery scenarios remain unverified on physical hardware.
