# Stage 03 — identify and discover the board

The ESP32 shows a QR and advertises over Bluetooth Low Energy (BLE). The test
is to identify the **same board** three ways: its screen, its QR, and a BLE
scan. The Stage 02 Flutter app still uses its mock onboarding screens.

**Verification:** The host formatting test passed. The `ili9341` build passed
with 1,126,943 bytes of application flash (86.0%) and 41,996 bytes of static
RAM (12.8%). On one physical board the user confirmed that the display, QR
and BLE scan showed the same ID. After reboot the ID stayed the same and the
QR proof changed. The two-board uniqueness check was not run because only
one physical ESP32 was available.

## On the Mac: build and upload

1. Connect the ESP32 using the USB data cable used in Stage 00.
2. Open Terminal. Run:

   ```sh
   cd /path/to/tomato-timer
   pio run
   pio device list
   ```

3. Look for the ESP32 serial port. If it is still `/dev/cu.usbserial-3120`,
   run the command below. If the name changed, replace just the port:

   ```sh
   pio run -t upload --upload-port /dev/cu.usbserial-3120
   ```

4. Wait for `SUCCESS`. The board should restart, and the screen should
   show **Sauce Mode setup**, `Tomato-` followed by 12 hexadecimal digits, and
   a square black-and-white QR. If it says “Setup unavailable”, report that
   instead; that is not a successful test.

## On the Pixel: check both identifiers

1. Use a QR scanner that shows the **decoded text locally** (e.g. Binary Eye).
   Point it at the board, not the phone's Sauce Mode app. Expect text shaped like
   `tomato:v1:Tomato-<12 digits>:<32 hex characters>`. The middle part must
   exactly match the board's printed ID. Don't open a website, upload the QR,
   or share the final 32 characters: they are the physical pairing proof.
2. Enable Bluetooth. Open a BLE scanner such as **nRF Connect for Mobile**.
   Allow **Nearby devices**, open **Scanner**, then tap **Scan**. Find the
   `Tomato-…` entry matching the board. Expand its advertising details; the
   advertised service UUID is `809af100-851c-4f02-973b-cdcaf0000001`.
   Scan actively so the scanner receives the name in the scan response. There
   is no Connect step in this stage.
3. Press the board's **EN/reset** button (or unplug/replug USB). Rescan the
   QR and BLE. The **ID stays the same**, the **QR proof changes**. The public
   enrollment key should stay the same too: optionally open serial with
   `pio device monitor -b 115200`, reset twice, and compare the public key line.
   Use Ctrl+C to leave the monitor.
4. If you have a second board, upload the same firmware and check the two
   IDs and public keys differ. If only one board is available, record the
   two-board check as **not run**.
5. No user registration is expected: this firmware never contacts Firebase.
   An unlinked account remains unlinked. No Firebase setup or emulator is needed.

## Identity and security contract

- **Public ID**: `Tomato-` + the full factory eFuse base MAC in uppercase hex.
  The eFuse is already persistent storage; no NVS copy or writable override
  is needed. This stable ID is publicly trackable nearby. The ID, name and
  service UUID are discovery hints, not evidence that a radio is authentic.
- **Device credential**: on first boot, generate a secp256r1 private key with
  mbedTLS and the ESP hardware RNG after Bluetooth initialization. Store the
  fixed-width scalar in `tomato-id/p256-v1` (NVS). On subsequent boots validate
  it and derive the public key. Invalid records fail startup rather than being
  overwritten. USB serial exposes only the ID and SEC1 public key for later
  enrollment by a trusted operator physically holding the board. No enrollment,
  signing API or cloud endpoint is implemented by Stage 03.
- **Physical proof**: 128 random bits per boot, encoded as 32 uppercase hex
  characters in the on-screen QR. Neither the proof nor private key is put
  in BLE advertisements or serial output. A QR photo can authorize a nearby
  client for that boot: keep it private; reboot to invalidate it.
- **Protocol selected for Stage 04**: Espressif protocomm **Security 2** over
  BLE (SRP-6a mutual proof, AES-GCM authenticated encryption). Use the exact
  case-sensitive ID as username, QR proof text as password; derive the
  salt/verifier on-device. Require both proof checks before accepting sensitive
  operations; reject missing proof, Security 0/1 downgrade and ID mismatch.
  Future successful registration must retire provisioning. Stage 03 emits
  scannable, non-connectable advertisements only. A matching advertised UUID
  alone must never authorize Wi-Fi credentials or a pairing ticket.
- **Prototype limits**: ordinary development NVS does not protect the key from
  someone who reads flash. Production needs controlled enrollment, protected
  key storage (e.g. secure element), secure boot and flash protection. Erasing
  NVS creates a different key on next boot, **not** a new ID or permission to
  replace an enrolled key. The later backend must not auto-enroll or release an
  owned device based on ID or reset.

[Espressif provisioning security](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/provisioning/protocomm.html)
defines the session protocol. The firmware requires Security 2 support in the
SDK configuration at compile time. It uses SDK-provided BLE, QR, NVS and
mbedTLS APIs with the existing display and touch libraries.

## Repeatable host check

From `device/`, run:

```sh
c++ -std=c++11 -Wall -Wextra -Werror device/test/host/pairing_format.cpp -o /tmp/tomato-format-test
/tmp/tomato-format-test
```

Success produces no output. This checks the exact QR/name encoding, leading
zeros, distinct IDs and proof changes without claiming to verify RF, camera
readability, flash persistence or hardware uniqueness.
