# Tomato Timer

A focus timer for the ESP32-2432S028 touchscreen. Pair it with your Google account
once, then start sessions on the board. The CYD saves finished sessions to
Firestore over Wi-Fi. Edit activities on the local network and view your history
on the Firebase-hosted Stats page.

## Set up Firebase

1. In a Firebase project, enable **Google** and **Anonymous** in
   **Authentication → Sign-in method**. Google identifies the owner. Anonymous
   sign-in gives the CYD its own Firebase identity. If automatic cleanup for
   anonymous accounts is enabled, disable it for this project to keep the
   board's identity.
2. Register a Firebase **Web app**, set up the default Firebase Hosting site,
   and create the **(default)** Cloud Firestore database. Copy the web app's
   `apiKey`, `projectId`, and default `authDomain`.
3. Create `device/config.local.h` with your project settings and
   choose an 8–63 character ASCII password for the setup hotspot.

   ```cpp
   #pragma once
   #define CYD_FIREBASE_API_KEY "YOUR_FIREBASE_API_KEY"
   #define CYD_FIREBASE_PROJECT_ID "YOUR_FIREBASE_PROJECT_ID"
   #define CYD_FIREBASE_AUTH_DOMAIN "YOUR_PROJECT.firebaseapp.com"
   #define CYD_SETUP_WIFI_PASSWORD "YOUR_SETUP_HOTSPOT_PASSWORD"
   ```

4. From this directory, publish the pairing page, Stats page, and rules.

   ```sh
   firebase login
   firebase deploy --only hosting,firestore:rules --project YOUR_FIREBASE_PROJECT_ID
   ```

   If the project also serves another app, merge these files into that app's
   Hosting assets and rules before deploying. The pairing page uses your default
   Firebase Hosting domain for Google sign-in. The CYD's local IP can change
   without adding it to Firebase Authentication's Authorized domains.

## Build and pair the CYD

1. Upload the firmware with PlatformIO. The project targets the dual-USB CYD
   with an ST7789 display and XPT2046 resistive touch.

   ```sh
   pio run --target upload
   ```

2. If the CYD shows **Wi-Fi setup**, join the hotspot it displays and open the
   portal address. Enter your 2.4 GHz Wi-Fi details. The setup portal stays
   open until the CYD connects.
3. Tap **Pair device**. Scan the QR code or open the link printed in the serial
   monitor at 115200 baud. Sign in to Google. When the CYD shows **Device
   paired**, close the browser. The board saves its own Firebase credential
   and renews it as needed, including after a restart.

## Use the timer

- Tap **Next activity** and **Start focus**. The countdown finishes automatically
  or you can tap **Finish early**. A fresh setup includes Work (25 minutes),
  Arts (40 minutes), and a 10-second test.
- On a paired CYD, tap **Settings** and open the address shown on the screen
  from the same Wi-Fi. Anyone on the local network can edit up to ten
  activities. **Save to device** writes to the board's flash immediately. The
  CYD copies the list to Firestore in the background when the timer is idle.
  An active countdown keeps the settings captured at its start.
- Open `/stats/` on the project's default Firebase Hosting site and sign in
  with the paired Google account. The page shows actual focus time by day and
  activity, recent sessions, and each board's last synced activity list.
- For optional physical controls, connect momentary buttons from ground to
  **GPIO22** (start or finish) and **GPIO27** (next activity). The onboard LED
  shows green when ready, blue during focus or pairing, and red while a
  session is waiting to upload. [CYD pinout](https://github.com/witnessmenow/ESP32-Cheap-Yellow-Display/blob/main/PINS.md)

The board keeps one completed session in flash until Firestore accepts it.
**Retry now** queues an immediate attempt, and the CYD retries automatically
when it can connect. An active countdown is held in memory. After a cold boot,
the CYD syncs its clock over the internet before starting a dated session.

## Where things live

| Path | Purpose |
| --- | --- |
| `device/device.ino` | Startup, Wi-Fi setup, clock sync, and the main loop |
| `device/cyd_ui.cpp` | Touchscreen, buttons, LEDs, and pairing QR display |
| `device/device_auth.cpp` | Firebase device sign-in, pairing, and token renewal |
| `device/firebase_client.cpp` | Secure Firebase requests, timestamps, and document ID helpers |
| `device/focus_sessions.cpp` | Focus timer, pending-session storage, and Firestore uploads |
| `device/activities.cpp` | Activity selection, validation, flash storage, and Firestore sync |
| `device/activity_editor.cpp` | Local web server and activity API |
| `device/web/activities.html` | Activity editor page embedded in the firmware by PlatformIO |
| `hosting/esp32-pair/` | One-time Google account pairing |
| `hosting/stats/` | Private focus statistics and synced activity lists |
| `firestore.rules` | Access rules for paired boards and their owners |

Firestore stores pairing records in `deviceBindings/{deviceUid}`, sessions
in `users/{uid}/sessions/{sessionId}`, and activity settings in
`users/{uid}/devices/{deviceUid}/settings/activities`. The board submits its
own device credential and can write for the paired account. Repeating a
session upload uses the same document ID and data.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| Blank screen | Check the serial monitor for `CYD display initialized (TFT driver 0x7789).` after the board restarts. |
| Upload reports wrong boot mode | Close the serial monitor. Start Upload, then hold **BOOT** while pressing and releasing **RESET**. Reconnecting USB can help the uploader regain the connection. |
| The clock is waiting | Confirm the CYD has internet access for its NTP servers. |
| Firestore denies an upload | Check the rules published to the configured project's default database. Confirm the board still has a pairing record, then tap **Retry now**. |
| Activity editor is unavailable | Pair the CYD, open the current IP shown under **Settings**, and use the same local network. |

When sharing a folder copy, exclude `device/config.local.h`, `.pio/`, and `.firebase/`.
The repository ignores these files so a Git-based share contains the source
and placeholder configuration.
