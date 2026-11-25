# Tomato Timer

Tomato is a focus timer for the ST7789 ESP32-2432S028 touchscreen. Set up
Wi-Fi on the CYD and pair it once in a browser or through the mobile app.
The board then runs the timer, saves sessions to flash, and uploads them
when it can reach Firebase.

## Build and use the CYD

From the repository root, with the board connected over USB:

```sh
pio run
pio run -t upload
pio device monitor -b 115200
```

The root PlatformIO project uses a single 3 MiB app partition. The normal
USB upload includes the partition table and preserves the saved Wi-Fi
settings, device key, activity list, and pending session.

Use **Wi-Fi setup** on the touchscreen to open the WiFiManager hotspot.
Once connected, tap **Pair device** to scan a browser link and sign in to
Google. The optional mobile app uses **App setup** for encrypted Bluetooth
provisioning. See the [device guide](device/README.md) for enrollment,
pairing, and troubleshooting.

On a paired board, open **Settings** to find the local activity editor.
Enter the displayed address in a browser on the same Wi-Fi and save your
changes. Open **Stats** on Firebase Hosting at `/stats/` and sign in with
the paired Google account to see saved sessions and the last synced list.

## Repository layout

| Path | Purpose |
| --- | --- |
| `device/src/` | Touchscreen timer, saved sessions, Wi-Fi, pairing, and local web server |
| `device/web/activities.html` | Activity editor embedded by the firmware build |
| `mobile/` | Flutter app for sign-in, Bluetooth setup, and managing the account link |
| `backend/` | Firebase Functions, board enrollment, and emulator tests |
| `hosting/pair/` and `hosting/stats/` | Browser pairing and private stats |
| `firebase.json` and `firestore.rules` | Shared Firebase configuration and access rules |

For the mobile app, run `flutter pub get` and `flutter run` from `mobile/`.
For the backend, use Node.js 24, then run `npm ci` and `npm test` from
`backend/`. The emulator suite uses Java and the `demo-tomato` project.

## Firebase

The firmware targets the development project `tomato-69b63`. New boards
need enrollment with the public key printed over USB. For enrollment and
deployment commands, see [Pair from a browser](device/README.md#pair-from-a-browser).

| Firestore path | Contents |
| --- | --- |
| `devices/{deviceId}` | Current owner and pairing version |
| `userDeviceLinks/{uid}` | The board linked to an account |
| `users/{uid}/activitiesConfig/current` | Latest activity list |
| `users/{uid}/sessions/{sessionId}` | Completed and stopped focus sessions |

The Stats page can also read activity lists stored by earlier firmware.
