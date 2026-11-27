# Stage 02 — device onboarding preview

After login, `lib/device_link.dart` reads the signed-in user's
`userDeviceLinks/{uid}` document from the server. Only a successful read of a
missing document opens the welcome screen. An unavailable server, denied read,
or malformed link displays Retry. The link check runs on entering the
signed-in screen and on retry, not on every rebuild.

`lib/device_home.dart` renders the welcome screen or the Activities, Statistics
and Settings tabs. `lib/mock_setup.dart` defines the seven preview steps, back
transitions and retry path. The user selects a demo network; no password, BLE
access or ESP32 is needed. Done returns to welcome because preview success
does not create an account link. The tabs are placeholders for later stages.

## Automated results

Flutter 3.50.1: `flutter analyze` passed and `flutter test` passed (4 tests)
in a Linux checkout of the app sources. `test/device_home_test.dart` injects
link results to cover loading, error, retry, linked navigation, unlinked
setup, both outcomes, system Back and Cancel. The existing login widget test
also passed. **Stage 02 accepted:** on the Pixel 10a the user confirmed
Test A (Back, Cancel, simulated failure, retry and success returned to welcome),
Test B (Settings showed `Linked Sauce Mode: pixel-demo`) and Test C (lookup error
followed by successful retry after emulator restart).

From `mobile/`:

```sh
flutter pub get
flutter analyze
flutter test
flutter build apk --debug
```

## Pixel acceptance with a local Firestore database

**Goal:** Check what a person sees on the Pixel after signing in. The app must
give three different answers to “does this account have a Sauce Mode?”:

| Test situation | What should appear on the phone |
| --- | --- |
| The account has no device | **Set up your Sauce Mode**. You can walk through the preview. |
| The account already has a device | **Activities**, **Statistics**, **Settings** instead of setup. |
| The app cannot reach the database | An error with **Retry**, not an invitation to set up another device. |

The Pixel runs the real app. The “emulator” here is just a disposable database
on your Mac, not a simulated phone. You change that database to try all three
situations without changing a real account's device ownership. Sign-in is real;
the nearby Sauce Mode, Wi-Fi choices and registration result are simulated. Leave
the ESP32 unplugged. Keep the Pixel on Wi-Fi for sign-in.

### Start the test (on the Mac)

1. Connect the Pixel by USB. Open a terminal in `mobile/`. Run:

   ```sh
   cd ../backend
   npm ci
   npx firebase emulators:start --config ../firebase.json --project tomato-69b63 --only firestore
   ```

   Leave this terminal running once it says the emulator is ready.

2. Open a **second terminal in `mobile/`**. Run `flutter devices` and find the
   Pixel's ID. In the commands below, replace `PIXEL_ID` with that ID:

   ```sh
   adb -s PIXEL_ID reverse tcp:8080 tcp:8080
   flutter run -d PIXEL_ID --dart-define=LOCAL_FIRESTORE=true
   ```

   The first command connects the phone to the test database over USB. The
   second installs and launches the app configured to use it. Building the APK
   alone does not do this. Leave this terminal running too.

### Test A: new user (on the Pixel)

Sign in. With the local database empty, you should see **Set up your Sauce Mode**.

1. Tap **Set up your Sauce Mode → Start discovery → Select demo Sauce Mode**. Press
   Android Back: you should be on discovery again. Tap **Cancel**: you should
   be back at welcome.
2. Repeat the first three taps. Tap **Continue**, choose a demo network, then
   **Use demo Wi-Fi → Simulate failure**. You should see **Setup failed**.
3. Tap **Retry → Simulate success → Done**. You should return to welcome.
   This is a pass: preview success must not claim a real device.

### Test B: returning user (Mac, then Pixel)

The next command makes the **local database** say “this account already owns
`pixel-demo`.” Open a third terminal in the repository’s `backend/` directory. In the Firebase
console, open **tomato-69b63 → Authentication → Users** and copy the UID for
the account signed in on the Pixel. Run this command and paste that UID
(not the email address) when prompted:

```sh
node scripts/link-pixel-demo.cjs
```

On the Pixel, log out and sign back in with the same account so the app checks
again. You should land on **Activities**. Tap **Statistics**, then **Settings**:
you should see `Linked Sauce Mode: pixel-demo`.

### Test C: database unavailable (Mac, then Pixel)

Log out on the Pixel. In the **first terminal**, press Ctrl+C to stop the
database. Sign in again on the Pixel. After the lookup fails you should see
**Could not check your device link** and **Retry**. Restart the database with
the same `npx firebase emulators:start ...` command from step 1. Once ready,
tap **Retry**. Welcome should return because the temporary database is empty
again.

Report `A: pass/fail; B: pass/fail; C: pass/fail`. For a failure, include the
step and the text you saw instead.

Normal launches (without the flag) expect a configured Firestore database
with the Stage 01 rules. This stage does not deploy anything to Firebase.
