# Sauce Mode CYD firmware

The supported board is the ESP32-2432S028 CYD with an ST7789 display and
XPT2046 resistive touch. Mount it horizontally with the former portrait
bottom edge on the left. Open the repository root in VS Code with
PlatformIO installed, or run these commands from the root.

```sh
pio run
pio run -t upload
pio device monitor -b 115200
```

The root PlatformIO configuration builds `device/src/` and embeds the
activity editor from `device/web/activities.html`. The USB upload writes
the firmware and the partition table, which has a single 3 MiB app slot.
It preserves the NVS location used for Wi-Fi, the device key, activities,
and pending sessions. A full flash erase removes those settings.

If PlatformIO cannot choose a serial port, append
`--upload-port /dev/cu.usbserial-XXXX` to the upload command. Close the
serial monitor before uploading. If the ESP32 stays in normal boot mode,
hold **BOOT**, press and release **RESET**, then release **BOOT** when the
upload begins.

## Expected behavior

The **Sauce Mode setup** screen shows three setup choices.
Tap **App setup** to turn on Bluetooth and show the QR code for the
Sauce Mode app. Tap **Back** when finished to close Bluetooth and free memory
for Wi-Fi and browser pairing.
See the [secure Bluetooth guide](../mobile/docs/stage-04-secure-ble.md)
and [Wi-Fi guide](../mobile/docs/stage-05-wifi.md) for the app flow.

## Set up Wi-Fi from the touchscreen

1. Tap **Wi-Fi setup** on the Sauce Mode screen.
2. Join the open temporary `Sauce Mode-Setup-…` hotspot, then scan the QR code on
   the touchscreen to open `http://192.168.4.1/` in a browser.
3. In WiFiManager, choose **Configure WiFi** to scan for nearby networks,
   or **Configure WiFi (No scan)** to enter a hidden network manually.
   Enter the 2.4 GHz network password and choose **Save**. The board saves
   the new settings once it joins and receives an IP address. A failed
   attempt keeps the last working settings.
4. Tap **Close hotspot** on the touchscreen. The hotspot also closes after
   five minutes. The board reconnects to the saved network after reboot.

The Sauce Mode app can also set up Wi-Fi over Bluetooth. To change networks
over Bluetooth on an already-linked board, open **Settings → Change Wi-Fi**
in the app.

## Pair from a browser

1. Connect the board to Wi-Fi, then tap **Pair device**. If you opened
   **App setup**, tap **Back** first to close Bluetooth.
2. Scan the QR with your camera and open the link in a browser. Sign in with
   the Google account you want to link. The QR expires after five minutes.
3. The CYD shows **Device paired** and opens the focus timer. You can close
   the browser. The app, if installed later, finds the same link.

Browser pairing uses a board enrolled with the existing
[enrollment procedure](../mobile/docs/stage-06-pairing.md#device-enrollment-and-production-configuration).
It requires Google sign-in to be enabled. With Node.js 24 active in your
terminal, run the following from the repository root. `npm exec` uses the
Firebase CLI installed by `npm ci` in `backend/`.

```sh
cd backend
npm exec -- firebase deploy --config ../firebase.json \
  --project tomato-69b63 \
  --only hosting,functions:pairingSessions,functions:expirePairingSessions
```

The browser page uses the project's existing Firebase Hosting domain. The
board's local Wi-Fi setup address is separate from Google sign-in.

If pairing reports `invalid-device-proof`, restart the CYD with the USB
serial monitor open at 115200 baud. Match the ID on its `Device:` line to
both `devices/{deviceId}` and `deviceCredentials/{deviceId}` in
`tomato-69b63`. Compare the serial `Enrollment public key (P-256 SEC1)`
with the `publicKey` field in the credential document. Hex case is
irrelevant. If both records are missing, enroll the physical board using
that ID and public key. If an existing credential differs, keep the
records intact while investigating whether the board's flash was erased
or a different board was originally enrolled.

## Use the focus timer

Pairing from the browser or app opens the timer automatically. After a
reboot, the CYD uses its saved link and checks it again when online. A board
paired before this update can recover the link once online after the updated
`pairingSessions` Function is deployed. No new rules are needed for that check.

Use the arrows beside the timer ring to choose a recipe. Tap inside the ring
or briefly press the physical button to start cooking. Tap or press again to
pause or resume. Hold the centre of the ring or the button for one second to
end a tomato early and record the time worked. Paused time is excluded.
Each focus session is a tomato. There’s a short break between tomatoes.
Finish the number set in your recipe to make **All Gold** and start a
long break. When the break ends, tap the ring or press the button to start the
next tomato. During a break, a short press pauses or resumes it. Hold for one
second or tap **Skip break** to end the break. Switching recipes or restarting
the board starts a new cycle.
The countdown and breaks run on the board even while offline.

## Edit recipes

On a paired CYD, open **Settings** and scan the recipe QR code with a phone on
the same Wi-Fi. You can also type `http://` followed by the IP address shown
on the CYD.
The editor saves up to ten recipes to the board's flash. Any browser on the
local subnet can edit the list after pairing. An empty list starts with one
recipe named **Focus**.
Enter minutes and seconds for each duration, from 5 seconds to 99 minutes.
Saving an empty list in the editor restores **Focus** with the defaults below.
A running cycle phase keeps the activity and timing settings
it started with. **Save to device** works with a local Wi-Fi connection even
when the internet is unavailable.

When the board can reach Firebase, it syncs the latest list to
`users/{ownerUid}/activitiesConfig/current`. Each entry has an ID, a name, and four timing fields.

| Field | Meaning | Default for new recipes |
| --- | --- | --- |
| `tomato_time` | Duration of one tomato in seconds | 1500 (25 minutes) |
| `short_break` | Break duration in seconds between tomatoes | 300 (5 minutes) |
| `all_gold` | Tomatoes to cook to make All Gold | 4 |
| `long_break` | Break duration in seconds after a full cycle | 900 (15 minutes) |

If the board has a list saved in the previous format, it starts with the
default **Focus** activity. Recreate any custom activities in the editor.
Deploy `functions:pairingSessions`, Hosting, and Firestore rules before
uploading the firmware so the backend and Stats page use the new format.

## Save and sync focus sessions

Start a session once the CYD has verified its link and synced its clock.
You can lose Wi-Fi after that and keep using the timer. Finishing a session
saves a record to flash, and the CYD uploads it in the background when online.
Up to 24 sessions can wait for upload, including across reboots. Retrying
uses the same session ID, and the CYD clears each record when the backend
acknowledges it. If the queue fills up, the timer shows **Session storage full**
and waits for a slot to free up before starting another focus session.

The backend checks the current pairing before writing to
`users/{ownerUid}/sessions/{sessionId}`, the history already used by the
Stats page. Sessions from a previous pairing stay on the CYD. If they contribute
to a full queue, **Discard old sessions** lets you remove them from the board.
Deploy the updated `pairingSessions` Function for this upload route.

To test it, let the paired CYD sync its clock, take it offline, complete a
10-second focus session, and reboot with Wi-Fi still unavailable. When you
restore Wi-Fi, the session should appear once on the Stats page. Use the
firmware's normal USB upload to preserve data in flash.

## CYD pin mapping

### Customize the timer LEDs

Edit the three presets in [`src/timer_led_settings.h`](src/timer_led_settings.h).
`Focus.stepMs` controls how long each pixel stays lit; `ShortBreak.cycleMs`
and `LongBreak.cycleMs` independently control the full bright–dark–bright cycle.
Each colour is **red, green, blue** (0–255), regardless of the strip's wire order.
For example, `{{0, 0, 32}, 5000}` makes a dim blue break pulse every five seconds.
Upload with `pio run -e st7789 -t upload` from the repo root. These presets
change the animations, not the activity's timer or break durations.

| Signal | ESP32 GPIO |
| --- | ---: |
| TFT SCLK | 14 |
| TFT MOSI | 13 |
| TFT MISO | 12 |
| TFT CS | 15 |
| TFT DC | 2 |
| Backlight | 21 |
| Touch CLK | 25 |
| Touch MOSI | 32 |
| Touch MISO | 39 |
| Touch CS | 33 |
| Touch IRQ | 36 |
| Start/Stop button (CN1 IO27) | 27 |
| Timer strip data (8 GRB pixels, 800 kHz) | 22 |

Use a normally open momentary switch. Connect **COM** to **GND** and **NO**
to **IO27** on **CN1**. The firmware enables the internal pull-up.

## macOS USB notes

Check the USB serial device with `pio device list` or `ls /dev/cu.*`. Some board revisions use CH340/CH341 USB-serial chips and can require a suitable macOS driver if not recognised. Try a different data USB cable or USB port before installing third-party drivers.

## Relevant sources

- Communica listing: https://www.communica.co.za/products/bdd-esp32-lvgl-wifi-bt-2-8in-lcd
- Original CYD pinout: https://github.com/BOlaerts/ESP32-2432s028
- ST7789 family variation: https://github.com/ShanukJ/cyd-starlink/blob/main/docs/hardware/esp32-2432s028-st7789.md
- PlatformIO: https://docs.platformio.org/
