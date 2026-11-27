# Stage 07 — register the physical Sauce Mode

**Status:** firmware built, Flutter analysis clean, all 13 Flutter tests passed.
Physical registration is pending. Stage 06 emulator tests passed on the Mac.

The real **Set up your Sauce Mode** flow verifies the QR and device, waits for Wi-Fi
readiness, then offers **Link Sauce Mode to my account**. The Pixel starts a session
with its Firebase ID token. Only the session ID and single-use ticket cross
encrypted BLE (opcode 2, 20 ASCII bytes of ID, 43 bytes of ticket). The ESP32
queues the request on the network worker, signs it locally, and calls the Stage
06 HTTPS function. A queue acknowledgement never proves ownership. The Pixel
confirms the exact account/device link from Firestore before showing success.
On exit the home screen reads the link again. Abandoned requests are cancelled
where possible and otherwise expire under Stage 06 rules.

## Mac: prepare the live development project

The board uses the public HTTPS endpoint in `tomato-69b63`; a local emulator
test does not deploy it. This check creates a **real link** between one board
and one account. Use the intended test account and a previously unclaimed
device. If already deployed/enrolled, skip those steps. No unlink is part of
this stage.

1. Use a project operator account and the [Stage 06 production prerequisites](stage-06-pairing.md#device-enrollment-and-production-configuration).
   From Terminal:

   ```sh
   cd /path/to/tomato-timer/backend
   npm ci
   cd ..
   backend/node_modules/.bin/firebase login
   backend/node_modules/.bin/firebase deploy --project tomato-69b63 --only firestore:rules,functions:pairingSessions,functions:expirePairingSessions
   ```

   This publishes the repository's rules to the default Firestore database.
   Check that they are the intended rules for this project before deployment.

2. Connect the ESP32 over USB. Close any monitor already using its port:

   ```sh
   cd /path/to/tomato-timer
   pio run -t upload --upload-port /dev/cu.usbserial-3120
   pio device monitor -b 115200 --port /dev/cu.usbserial-3120
   ```

   Press **EN/reset** once. Read the `Device:` and `Enrollment public key`
   lines from your board. Its saved Wi-Fi is sufficient.

3. In a second terminal, enroll the board once. The enrollment tool uses
   Google Application Default Credentials, separately from `firebase login`.
   If needed, run `gcloud auth application-default login` with the project
   operator account, then substitute the two values from USB:

   ```sh
   cd /path/to/tomato-timer/backend
   node scripts/enroll-device.cjs 'Tomato-REPLACE_WITH_ID' '04_REPLACE_WITH_PUBLIC_KEY' --production
   ```

   Only the public enrollment key is used. Existing device or credential
   records are never overwritten by this tool.

4. Connect and unlock the Pixel. Stop an older Flutter run and launch a new
   one **without** `--dart-define=LOCAL_FIRESTORE=true`:

   ```sh
   cd /path/to/tomato-timer/mobile
   flutter pub get
   flutter run -d 69291JEA337270
   ```

## Pixel and ESP32: acceptance

1. Sign in on the Pixel with the unlinked test account. Tap **Set up your
   Sauce Mode**, scan the board's current QR, and tap **Connect securely**.
2. When **Firebase HTTPS reachable** appears, tap **Link Sauce Mode to my
   account**. No need to send Wi-Fi settings again. Expect
   `Sauce Mode pairing: completion HTTP 200` on USB and **Sauce Mode linked to your
   account** on the Pixel.
3. Tap **Done**, then **Settings**. Verify the linked ID matches the board.
   Close and reopen the app; the same account should still show the same ID.
4. If registration times out or the BLE connection drops, return home first.
   A committed link should still appear; otherwise retry with the current QR.
   `HTTP 0` means no valid HTTP status was obtained. `401`/`403` during
   **pairing completion** are failures (unlike the read-only Wi-Fi probe).
   For troubleshooting, record the status and app message only.

**Observed on hardware:** begin returned 201, BLE queued the grant, and the
board signed it. The Functions connection then failed before the HTTP POST
(`completion HTTP 0`). The Pixel saw an absent link and later a Firestore
`unavailable` error. A successful Firestore Wi-Fi probe does not verify the
separate Functions hostname. Diagnostic firmware now reports Functions DNS,
TCP and TLS separately. Capture serial from `worker started` through
`completion HTTP`, including intervening BearSSL `> ERROR.` lines. TLS uses
the original hostname even when the TCP connection uses the resolved IP.

**Physical retest:** the board verified Functions TLS, sent the signed request
and received HTTP 200. The Pixel reported success and Firestore recorded the
paired owner. Returning to home still showed setup. A regression test reproduced
the debug-mode `setState()` callback returning a Future on route exit; the fixed
callback schedules the home rebuild. On the updated Pixel app the user confirmed
Activities, Statistics and Settings are visible and Settings shows the linked
Sauce Mode. Stage 07 physical pairing and linked-home acceptance passed.
