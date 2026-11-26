#include <Arduino.h>
#include <bootloader_random.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <WiFi.h>
#include <XPT2046_Touchscreen.h>
#include <esp_mac.h>
#include <esp32-hal-bt.h>
#include <esp_random.h>
#include <qrcode.h>
#include "browser_pairing.h"
#include "device_link.h"
#include "focus_timer.h"
#include "focus_sessions.h"
#include "identity.h"
#include "pairing_format.h"
#include "secure_ble.h"
#include "wifi_setup.h"

// Require the selected secure provisioning implementation in the actual SDK.
#if !CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_2
#error "Tomato needs Espressif protocomm Security 2 support"
#endif

static TFT_eSPI tft;
static SPIClass touchSpi(VSPI);
static XPT2046_Touchscreen touch(33, 36);
static tomato::PairingLabel pairing;
static bool ready;
static char hotspotName[20], hotspotPassword[13];
static const char *failure;
static tomato::FocusTimer focusTimer;
static time_t focusStartedAt;
static int32_t focusEpoch;
using QueueStatus = FocusSessions::Status;

static constexpr uint16_t TimerBackground = 0x10a3;
static constexpr uint16_t TimerInk = TFT_WHITE;
static constexpr uint16_t FocusRed = 0xfb8c;
static constexpr uint16_t BreakTeal = 0x5eb8;
static constexpr uint16_t TimerTrack = 0x31c8;
static constexpr uint16_t TimerControl = 0x2986;
static constexpr uint16_t ProgressGrey = 0x6b6d;
static constexpr int TimerX = 120;
static constexpr int RingY = 164;
static constexpr int RingRadius = 78;
static constexpr int RingInnerRadius = 70;
static constexpr int ArrowTouchWidth = TimerX - RingRadius - 2;
static constexpr int ArrowTouchHalfHeight = 24;

enum class View { Home, Settings, Hotspot, App, Browser, DiscardSession };

static bool fail(const char *reason) {
    failure = reason;
    return false;
}

static void drawCode(esp_qrcode_handle_t qr) {
    const int modules = esp_qrcode_get_size(qr);
    const int scale = std::min<int>(tft.width(), 190) / (modules + 8);
    const int left = (tft.width() - modules * scale) / 2;
    // White background leaves at least four quiet modules around the code.
    for (int y = 0; y < modules; ++y)
        for (int x = 0; x < modules; ++x)
            if (esp_qrcode_get_module(qr, x, y))
                tft.fillRect(left + x*scale, 46 + 4*scale + y*scale, scale, scale, TFT_BLACK);
}

static void drawSetupButton(const char *label, int x = 8, int width = 224,
                            uint16_t background = TFT_NAVY, uint16_t foreground = TFT_WHITE) {
    tft.fillRoundRect(x, 270, width, 42, 6, background);
    tft.setTextColor(foreground, background);
    tft.drawCentreString(label, x + width / 2, 283, 2);
}

static void drawSetup() {
    tft.fillScreen(TFT_WHITE);
    tft.setTextColor(TFT_BLACK, TFT_WHITE);
    tft.drawString("Tomato setup", 8, 2, 2);
    tft.drawString(pairing.name, 8, 22, 2);
    tft.drawString("Tap Wi-Fi setup to join a network.", 8, 78, 2);
    tft.drawString("Pair device for browser sign-in.", 8, 108, 2);
    drawSetupButton("Wi-Fi setup", 4, 74);
    drawSetupButton("Pair device", 83, 74);
    drawSetupButton("App setup", 162, 74);
}

static void drawAppSetup(AppSetup app, bool verified) {
    tft.fillScreen(TFT_WHITE);
    tft.setTextColor(TFT_BLACK, TFT_WHITE);
    tft.drawString("Setup with Tomato app", 8, 2, 2);
    tft.drawString(pairing.name, 8, 22, 2);
    const char *label = nullptr;
    if (app == AppSetup::Open) {
        esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
        cfg.display_func = drawCode;
        if (esp_qrcode_generate(&cfg, pairing.qr) != ESP_OK) {
            tft.drawString("Could not generate the setup QR", 8, 89, 2);
        }
        tft.drawString(verified ? "Secure connection verified" : "Scan QR in the Tomato app", 8, 245, 2);
    } else {
        if (app == AppSetup::Starting) label = "Starting Bluetooth...";
        else if (app == AppSetup::Closing) label = "Closing Bluetooth...";
        else label = "Bluetooth setup unavailable.";
        tft.drawString(label, 8, 89, 2);
    }
    if (app == AppSetup::Open || app == AppSetup::Failed) drawSetupButton("Back");
}

static bool startDiscovery() {
    uint8_t id[6], proof[16], hotspotSecret[6];
    if (esp_efuse_mac_get_default(id) != ESP_OK) return fail("Cannot read factory ID");
    char address[13];
    tomato::hex(id, address);
    Serial.printf("Device: Tomato-%s\n", address);
    // Use the ESP32 SAR entropy source until the BLE controller takes over.
    bootloader_random_enable();
    const bool identityOk = loadIdentity();
    esp_fill_random(proof, sizeof(proof));
    esp_fill_random(hotspotSecret, sizeof(hotspotSecret));
    if (!identityOk) {
        bootloader_random_disable();
        return fail("Cannot load device key");
    }
    pairing = tomato::label(id, proof);
    snprintf(hotspotName, sizeof(hotspotName), "Tomato-Setup-%s", address + 6);
    tomato::hex(hotspotSecret, hotspotPassword);
    char password[33];
    tomato::hex(proof, password);
    const bool appPrepared = prepareAppSetup(pairing.name, password);
    bootloader_random_disable();
    if (!appPrepared) Serial.println("Secure BLE setup unavailable.");
    // This board uses only BLE. Reclaim Classic Bluetooth memory before Wi-Fi starts.
    if (!btMemRelease(BT_MODE_CLASSIC_BT)) Serial.println("Could not release Classic Bluetooth memory.");
    restoreDeviceLink();
    if (!Activities::begin()) return fail("Activity storage unavailable");
    if (!FocusSessions::begin()) return fail("Session storage unavailable");
    focusTimer.setActivity(Activities::selected());
    if (!startWifiWorker(hotspotName, hotspotPassword)) return fail("Wi-Fi worker unavailable");
    return true;
}

static void drawHotspot(Hotspot status) {
    tft.fillScreen(TFT_WHITE);
    tft.setTextColor(TFT_BLACK, TFT_WHITE);
    tft.drawString("Wi-Fi setup", 8, 12, 2);
    if (status == Hotspot::Failed) {
        tft.drawString("Could not open hotspot.", 8, 66, 2);
        drawSetupButton("Back");
        return;
    }
    if (status == Hotspot::Starting || status == Hotspot::Closing) {
        tft.drawString(status == Hotspot::Starting ? "Opening hotspot..." : "Closing hotspot...", 8, 66, 2);
        return;
    }
    tft.drawString("Join this hotspot", 8, 66, 2);
    tft.drawString(hotspotName, 8, 90, 2);
    tft.drawString("Hotspot password", 8, 132, 2);
    tft.drawString(hotspotPassword, 8, 156, 2);
    tft.drawString("Then open http://192.168.4.1", 8, 204, 2);
    drawSetupButton("Close hotspot");
}

static void drawBrowserPairing(BrowserPairing status, const char *url) {
    tft.fillScreen(TFT_WHITE);
    tft.setTextColor(TFT_BLACK, TFT_WHITE);
    tft.drawString("Pair device with Google", 8, 12, 2);
    switch (status) {
    case BrowserPairing::CodeReady: {
        esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
        cfg.display_func = drawCode;
        if (esp_qrcode_generate(&cfg, url) != ESP_OK) {
            tft.drawString("Could not generate the setup QR", 8, 89, 2);
        }
        tft.drawString("Scan with a camera. Sign in once.", 8, 245, 2);
        break;
    }
    case BrowserPairing::Linked:
        tft.drawString("Device paired", 8, 86, 2);
        tft.drawString("You can close the browser.", 8, 114, 2);
        break;
    case BrowserPairing::Unavailable:
        tft.drawString("Pairing unavailable", 8, 86, 2);
        tft.drawString("The device may already be linked.", 8, 114, 2);
        break;
    case BrowserPairing::NeedsWifi:
        tft.drawString("Connect to Wi-Fi and wait for", 8, 86, 2);
        tft.drawString("internet time, then try again.", 8, 114, 2);
        break;
    case BrowserPairing::Expired:
        tft.drawString("Pairing code expired. Try again.", 8, 86, 2);
        break;
    case BrowserPairing::LowMemory:
        tft.drawString("Too little memory for pairing.", 8, 86, 2);
        tft.drawString("Restart the CYD and try again.", 8, 114, 2);
        break;
    case BrowserPairing::BackendMissing:
        tft.drawString("Pairing endpoint unavailable.", 8, 86, 2);
        tft.drawString("Deploy the pairing Functions.", 8, 114, 2);
        break;
    case BrowserPairing::DeviceRejected:
        tft.drawString("Device credential rejected.", 8, 86, 2);
        tft.drawString("Check the device enrollment.", 8, 114, 2);
        break;
    case BrowserPairing::Failed:
        tft.drawString("Could not open pairing.", 8, 86, 2);
        tft.drawString("See the serial log. Try again.", 8, 114, 2);
        break;
    default:
        tft.drawString("Opening one-time pairing...", 8, 86, 2);
        break;
    }
    drawSetupButton("Back");
}

static bool readyToRecord(time_t now, int32_t epoch) {
    return now >= 1704067200 && epoch >= 0;
}

static void saveFinishedFocus(tomato::FocusTimer::State before) {
    using State = tomato::FocusTimer::State;
    if (before == State::Focus && focusTimer.state() != State::Focus) {
        FocusSessions::save(focusTimer.activity(), focusStartedAt, focusTimer.actualSeconds(), focusEpoch);
    }
}

static void drawPendingSession(QueueStatus session) {
    const char *title = "Session ready to upload";
    const char *message = "Connect to Wi-Fi to sync.";
    switch (session) {
    case QueueStatus::Uploading:
        title = "Uploading session";
        message = "Waiting for Firestore.";
        break;
    case QueueStatus::Failed:
        title = "Session still pending";
        message = "The board will retry automatically.";
        break;
    case QueueStatus::MemoryOnly:
        title = "Flash save failed";
        message = "Keep the board on. Retry saving.";
        break;
    case QueueStatus::Acknowledged:
        title = "Session uploaded";
        message = "Finishing the local save.";
        break;
    case QueueStatus::Stale:
        title = "Session from a previous pairing";
        message = "This account cannot receive it.";
        break;
    default:
        break;
    }
    tft.drawCentreString(title, 120, 95, 2);
    tft.drawCentreString(message, 120, 150, 2);
    if (session == QueueStatus::Stale) drawSetupButton("Discard pending session", 8, 224, TimerControl, TimerInk);
    else if (session != QueueStatus::Uploading) drawSetupButton("Retry now", 8, 224, TimerControl, TimerInk);
}

static void drawDiscardSession() {
    tft.fillScreen(TimerBackground);
    tft.setTextColor(TimerInk, TimerBackground);
    tft.drawCentreString("Discard the pending session?", 120, 84, 2);
    tft.drawCentreString("This removes it from the CYD.", 120, 132, 2);
    drawSetupButton("Keep", 8, 108, TimerControl, TimerInk);
    drawSetupButton("Discard", 124, 108, TimerControl, TimerInk);
}

static void drawActivityName(String name) {
    constexpr int MaxWidth = 216;
    const int font = tft.textWidth(name, 2) <= MaxWidth ? 2 : 1;
    if (tft.textWidth(name, font) > MaxWidth) {
        const int available = MaxWidth - tft.textWidth("...", font);
        do {
            size_t end = name.length() - 1;
            while (end > 0 && (static_cast<uint8_t>(name[end]) & 0xc0) == 0x80) --end;
            name.remove(end);
        } while (tft.textWidth(name, font) > available);
        name += "...";
    }
    tft.drawCentreString(name, TimerX, 58, font);
}

static void drawActivityArrow(bool forward) {
    const int x = forward ? 2 * TimerX - ArrowTouchWidth / 2 : ArrowTouchWidth / 2;
    const int tip = x + (forward ? 4 : -4);
    const int tail = x + (forward ? -4 : 4);
    tft.fillRoundRect(x - 16, RingY - 21, 32, 42, 8, TimerControl);
    tft.drawWideLine(tail, RingY - 8, tip, RingY, 3, TimerInk, TimerControl);
    tft.drawWideLine(tip, RingY, tail, RingY + 8, 3, TimerInk, TimerControl);
}

static void drawCycleProgress() {
    const int total = focusTimer.activity().allGold;
    const int completed = focusTimer.completedTomatoes();
    const int spacing = total <= 9 ? 12 : total <= 52 ? 8 : 5;
    const int perRow = 100 / spacing + 1;
    const int radius = std::min(4, spacing / 2 - 1);
    for (int start = 0; start < total; start += perRow) {
        const int count = std::min(perRow, total - start);
        const int left = TimerX - (count - 1) * spacing / 2;
        const int y = RingY + 20 + (start / perRow) * spacing;
        for (int dot = 0; dot < count; ++dot) {
            tft.fillCircle(left + dot * spacing, y, radius, start + dot < completed ? FocusRed : ProgressGrey);
        }
    }
}

static void drawTimerFrame(bool justPaired, QueueStatus queue, bool timeAndLinkReady) {
    using State = tomato::FocusTimer::State;
    const auto state = focusTimer.state();
    tft.fillScreen(TimerBackground);
    tft.drawFastHLine(8, 43, 224, TimerTrack);
    const char *title = "Focus timer";
    if (state == State::Focus) title = "Focus";
    if (state == State::ShortBreak) title = "Short break";
    if (state == State::LongBreak) title = "Long break";
    tft.setTextColor(TimerInk, TimerBackground);
    tft.drawString(title, 12, 14, 2);
    tft.fillRoundRect(151, 7, 81, 29, 6, TimerControl);
    tft.setTextColor(TimerInk, TimerControl);
    tft.drawCentreString("Settings", 191, 14, 2);
    tft.setTextColor(TimerInk, TimerBackground);
    if (!focusTimer.active() && !FocusSessions::canStart(queue)) {
        drawPendingSession(queue);
        return;
    }
    const String &name = focusTimer.activity().name;
    if (name.isEmpty()) {
        tft.drawCentreString("No activities", TimerX, 146, 2);
    } else {
        drawActivityName(name);
        drawCycleProgress();
    }
    const char *message = "";
    if (focusTimer.onBreak()) {
        if (queue == QueueStatus::Uploaded || queue == QueueStatus::Acknowledged) message = "Focus synced";
        else if (queue == QueueStatus::MemoryOnly) message = "Could not save to flash";
        else message = "Focus saved. Sync pending.";
    } else if (state != State::Focus) {
        if (state == State::BreakComplete) message = "Break complete";
        else if (queue == QueueStatus::Uploaded) message = "Session saved";
        else if (name.isEmpty()) message = "Add one in Settings";
        else if (!timeAndLinkReady) message = "Waiting for internet time and link";
        else if (justPaired) message = "Device paired";
    }
    tft.drawCentreString(message, TimerX, 245, 2);
    if (focusTimer.onBreak()) {
        drawSetupButton("Skip break", 8, 224, TimerControl, TimerInk);
    } else if (!focusTimer.active() && !name.isEmpty()) {
        drawActivityArrow(false);
        drawActivityArrow(true);
    }
}

static void drawRingArc(uint32_t start, uint32_t end, uint16_t color) {
    tft.drawArc(TimerX, RingY, RingRadius, RingInnerRadius, start, end, color, TimerBackground);
}

static void drawCountdown(uint32_t seconds, uint32_t previousSeconds, bool redraw) {
    const uint32_t duration = focusTimer.phaseDuration();
    if (!duration) return;

    const uint32_t drained = (duration - seconds) * 360 / duration;
    // The display library measures clockwise from 6 o'clock. Start at 12 instead.
    const uint32_t end = (drained + 180) % 360;
    tft.startWrite();
    if (redraw) {
        const uint16_t color = focusTimer.onBreak() ? BreakTeal : FocusRed;
        if (drained == 0) {
            drawRingArc(0, 360, color);
        } else {
            drawRingArc(0, 360, TimerTrack);
            drawRingArc(end, 180, color);
        }
    } else {
        const uint32_t previous = (duration - previousSeconds) * 360 / duration;
        if (drained > previous) drawRingArc((previous + 180) % 360, end, TimerTrack);
    }

    const bool wideTime = seconds >= 100 * 60;
    if (!redraw && wideTime != (previousSeconds >= 100 * 60)) {
        tft.fillRect(TimerX - 60, 139, 120, 32, TimerBackground);
    }
    char time[12];
    snprintf(time, sizeof(time), "%02lu:%02lu", static_cast<unsigned long>(seconds / 60),
             static_cast<unsigned long>(seconds % 60));
    tft.setTextColor(TimerInk, TimerBackground);
    tft.setTextSize(wideTime ? 3 : 4);
    tft.drawCentreString(time, TimerX, wideTime ? 143 : 139, 1);
    tft.setTextSize(1);
    tft.endWrite();
}

static void drawSettings(const IPAddress &address) {
    tft.fillScreen(TFT_WHITE);
    tft.setTextColor(TFT_BLACK, TFT_WHITE);
    tft.drawString("Settings", 8, 12, 2);
    tft.drawString(pairing.name, 8, 49, 2);
    tft.drawString("Edit activities", 8, 105, 2);
    tft.drawString(address == IPAddress() ? "Connect to Wi-Fi first" :
                   "http://" + address.toString(), 8, 129, 2);
    drawSetupButton("Wi-Fi setup", 4, 74);
    drawSetupButton("Back", 83, 74);
    drawSetupButton("App setup", 162, 74);
}

void setup() {
    Serial.begin(115200);
    pinMode(21, OUTPUT);
    digitalWrite(21, HIGH);
    tft.init();
    tft.setRotation(0);
    touchSpi.begin(25, 39, 32, 33);
    touch.begin(touchSpi);
    touch.setRotation(0);
    ready = startDiscovery();
    if (!ready) {
        tft.fillScreen(TFT_NAVY);
        tft.setTextColor(TFT_WHITE, TFT_NAVY);
        tft.drawString("Setup unavailable. Restart.", 8, 24, 2);
        tft.drawString(failure, 8, 50, 2);
        Serial.println(failure);
    }
}

void loop() {
    static View view = View::Home;
    static bool shownLinked = deviceLinked();
    static bool touchDown, dirty = true, justPaired;
    static Hotspot shownHotspot = Hotspot::Off;
    static AppSetup shownApp = AppSetup::Off;
    static bool shownPeer;
    static BrowserPairing shownBrowser = BrowserPairing::Idle;
    static uint32_t shownSeconds = UINT32_MAX;
    static uint32_t activityGeneration = Activities::generation();
    static IPAddress shownAddress;
    static QueueStatus shownQueue = QueueStatus::Empty;
    static bool shownCanRecord;
    if (!ready) {
        delay(10);
        return;
    }

    const auto now = millis();
    const bool linked = deviceLinked();
    const auto hotspot = setupHotspot();
    const auto app = appSetupStatus();
    const bool verified = peerVerified();
    if (linked != shownLinked) {
        shownLinked = linked;
        justPaired = linked;
        if (!linked) {
            focusTimer = {};
            focusTimer.setActivity(Activities::selected());
        }
        if (view == View::Browser || view == View::Home || (view == View::App && justPaired)) {
            if (app == AppSetup::Open) closeAppSetup();
            view = View::Home;
        }
        dirty = true;
    }

    if ((view == View::Hotspot && hotspot == Hotspot::Off) ||
        (view == View::App && app == AppSetup::Off)) {
        view = linked ? View::Settings : View::Home;
        dirty = true;
    }
    if ((view == View::Settings || view == View::DiscardSession) && !linked) {
        view = View::Home;
        dirty = true;
    }
    const auto before = focusTimer.state();
    focusTimer.tick(now);
    if (focusTimer.state() != before) {
        saveFinishedFocus(before);
        dirty = true;
    }
    const auto queue = FocusSessions::status();
    const auto wallTime = time(nullptr);
    const int32_t epoch = devicePairingEpoch();
    const bool timeAndLinkReady = readyToRecord(wallTime, epoch);
    if (shownQueue != queue || shownCanRecord != timeAndLinkReady) {
        shownQueue = queue;
        shownCanRecord = timeAndLinkReady;
        dirty = true;
    }
    if (view == View::DiscardSession && queue != QueueStatus::Stale) {
        view = View::Home;
        dirty = true;
    }
    const uint32_t generation = Activities::generation();
    if (activityGeneration != generation && !focusTimer.active()) {
        activityGeneration = generation;
        focusTimer.setActivity(Activities::selected());
        dirty = true;
    }

    switch (view) {
    case View::Home:
        if (linked) {
            const auto seconds = focusTimer.remaining(now);
            if (dirty) drawTimerFrame(justPaired, queue, timeAndLinkReady);
            if ((focusTimer.active() || FocusSessions::canStart(queue)) && (dirty || seconds != shownSeconds)) {
                drawCountdown(seconds, shownSeconds, dirty);
                shownSeconds = seconds;
            }
        } else if (dirty) {
            drawSetup();
        }
        break;
    case View::Settings: {
        const auto address = WiFi.isConnected() ? WiFi.localIP() : IPAddress();
        if (dirty || address != shownAddress) drawSettings(address);
        shownAddress = address;
        break;
    }
    case View::DiscardSession:
        if (dirty) drawDiscardSession();
        break;
    case View::App:
        if (dirty || app != shownApp) {
            drawAppSetup(app, verified);
        } else if (app == AppSetup::Open && verified != shownPeer) {
            tft.fillRect(0, 245, 240, 22, TFT_WHITE);
            tft.setTextColor(TFT_BLACK, TFT_WHITE);
            tft.drawString(verified ? "Secure connection verified" : "Scan QR in the Tomato app", 8, 245, 2);
        }
        shownApp = app;
        shownPeer = verified;
        break;
    case View::Hotspot:
        if (dirty || hotspot != shownHotspot) drawHotspot(hotspot);
        shownHotspot = hotspot;
        break;
    case View::Browser: {
        char url[BrowserPairingUrlSize];
        const auto status = browserPairingStatus(url);
        if (dirty || status != shownBrowser) drawBrowserPairing(status, url);
        shownBrowser = status;
        break;
    }
    }
    dirty = false;

    const bool touched = touch.touched();
    if (touched && !touchDown) {
        const TS_Point point = touch.getPoint();
        const int x = constrain(map(point.x, 395, 3895, 0, 239), 0, 239);
        const int y = constrain(map(point.y, 300, 3900, 0, 319), 0, 319);
        const int dx = x - TimerX, dy = y - RingY;
        const bool insideRing = dx * dx + dy * dy <= RingInnerRadius * RingInnerRadius;
        if (view == View::Home && linked && x >= 145 && y < 45) {
            view = View::Settings;
            dirty = true;
        } else if (view == View::Home && linked && !focusTimer.active() &&
                   FocusSessions::canStart(queue) && !focusTimer.activity().name.isEmpty() &&
                   abs(y - RingY) < ArrowTouchHalfHeight &&
                   (x < ArrowTouchWidth || x >= 2 * TimerX - ArrowTouchWidth)) {
            focusTimer.setActivity(Activities::selectAdjacent(x > TimerX));
            justPaired = false;
            dirty = true;
        } else if (view == View::Home && linked && insideRing && !focusTimer.onBreak()) {
            const auto state = focusTimer.state();
            const bool running = state == tomato::FocusTimer::State::Focus;
            const bool canStart = FocusSessions::canStart(queue) && timeAndLinkReady &&
                                  focusTimer.activity().tomatoTime > 0;
            if (running || canStart) {
                if (!running) {
                    focusStartedAt = wallTime;
                    focusEpoch = epoch;
                }
                focusTimer.startOrStop(now);
                saveFinishedFocus(state);
                justPaired = false;
                dirty = true;
            }
        } else if (y >= 267 && y < 318) {
            switch (view) {
            case View::Home:
                if (!linked) {
                    if (x < 80) {
                        setSetupHotspot(true);
                        view = View::Hotspot;
                    } else if (x < 160) {
                        startBrowserPairing();
                        view = View::Browser;
                    } else {
                        openAppSetup();
                        view = View::App;
                    }
                } else if (focusTimer.onBreak()) {
                    focusTimer.startOrStop(now);
                    justPaired = false;
                } else if (!focusTimer.active() && !FocusSessions::canStart(queue)) {
                    if (queue == QueueStatus::Stale) view = View::DiscardSession;
                    else if (queue != QueueStatus::Uploading) FocusSessions::retryNow();
                }
                break;
            case View::DiscardSession:
                if (x >= 120) FocusSessions::discardStale();
                view = View::Home;
                break;
            case View::Settings:
                if (x < 80) {
                    setSetupHotspot(true);
                    view = View::Hotspot;
                } else if (x < 160) {
                    view = View::Home;
                } else {
                    openAppSetup();
                    view = View::App;
                }
                break;
            case View::Hotspot:
                if (hotspot == Hotspot::Failed) view = linked ? View::Settings : View::Home;
                else if (hotspot == Hotspot::Open) setSetupHotspot(false);
                break;
            case View::App:
                closeAppSetup();
                break;
            case View::Browser:
                view = View::Home;
                break;
            }
            dirty = true;
        }
    }
    touchDown = touched;
    delay(10);
}
