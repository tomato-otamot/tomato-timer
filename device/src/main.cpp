#include <Arduino.h>
#include <Adafruit_NeoPixel.h>
#include "timer_led_settings.h"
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
#error "Sauce Mode needs Espressif protocomm Security 2 support"
#endif

static TFT_eSPI tft;
static SPIClass touchSpi(VSPI);
static XPT2046_Touchscreen touch(33, 36);
static tomato::PairingLabel pairing;
static bool ready;
static char hotspotName[sizeof("Sauce Mode-Setup-000000")];
static const char *failure;
static tomato::FocusTimer focusTimer;
// CN1 IO27 is the start/stop button in this board configuration.
static Adafruit_NeoPixel timerStrip(8, 22, NEO_GRB + NEO_KHZ800);

static void resetTimerStrip() {
    timerStrip.clear();
    delayMicroseconds(350);
    timerStrip.show();
}

static void updateTimerStrip(uint32_t now) {
    using State = tomato::FocusTimer::State;
    static State previous = State::Ready;
    static bool previouslyPaused = false;
    static uint32_t phaseStart, lastShow;
    static int lastFrame = -1;
    const State state = focusTimer.state();
    const bool paused = focusTimer.paused();
    if (state != previous || paused != previouslyPaused) {
        previous = state;
        previouslyPaused = paused;
        phaseStart = now;
        lastFrame = -1;
    }
    int frame = 0;
    if (paused) {
        const auto &colour = state == State::Focus ? TimerLeds::Focus.colour :
            state == State::ShortBreak ? TimerLeds::ShortBreak.colour : TimerLeds::LongBreak.colour;
        const bool on = ((now - phaseStart) / TimerLeds::PausedToggleMs) % 2 == 0;
        frame = on ? timerStrip.Color(colour.red, colour.green, colour.blue) : 0;
        if (frame == lastFrame) return;
        timerStrip.fill(frame);
    } else if (state == State::Focus) {
        const auto &preset = TimerLeds::Focus;
        if (lastFrame >= 0 && now - lastShow < preset.stepMs) return;
        // Advance one physical pixel, even if a redraw delayed the loop.
        frame = (lastFrame + 1) % timerStrip.numPixels();
        timerStrip.clear();
        timerStrip.setPixelColor(frame, preset.colour.red, preset.colour.green, preset.colour.blue);
    } else if (focusTimer.onBreak()) {
        const auto &preset = state == State::ShortBreak ? TimerLeds::ShortBreak : TimerLeds::LongBreak;
        const uint32_t phase = (now - phaseStart) % preset.cycleMs;
        const uint32_t half = preset.cycleMs / 2;
        const auto fade = [&](uint8_t peak) -> uint8_t {
            return phase < half ? uint64_t(peak) * (half - phase) / half
                                : uint64_t(peak) * (phase - half) / (preset.cycleMs - half);
        };
        frame = timerStrip.Color(fade(preset.colour.red), fade(preset.colour.green), fade(preset.colour.blue));
        if (frame == lastFrame) return;
        timerStrip.fill(frame);
    } else {
        if (lastFrame == 0 && now - lastShow < 500) return;
        timerStrip.clear();
    }
    timerStrip.show();
    lastFrame = frame;
    lastShow = now;
}
static time_t focusStartedAt;
static int32_t focusEpoch;

static constexpr uint8_t TimerButtonPin = 27;
static constexpr uint16_t ScreenBackground = 0x10a3;
static constexpr uint16_t ScreenInk = TFT_WHITE;
static constexpr uint16_t FocusRed = 0xfb8c;
static constexpr uint16_t BreakTeal = 0x5eb8;
static constexpr uint16_t TimerTrack = 0x31c8;
static constexpr uint16_t ControlBackground = 0x2986;
static constexpr uint16_t ProgressGrey = 0x6b6d;
static constexpr int ScreenWidth = 320;
static constexpr int ScreenHeight = 240;
static constexpr int TimerX = ScreenWidth / 2;
static constexpr int RingY = 113;
static constexpr int RingRadius = 78;
static constexpr int RingInnerRadius = 70;
static constexpr int BreakLabelY = RingY - RingRadius - 19;
static constexpr int DigitsY = RingY - 21;
static constexpr int ProgressY = RingY + 17;
static constexpr int QrTextX = 172;
static constexpr int HeaderHeight = 42;

struct ScreenRect {
    int x, y, width, height;

    bool contains(int px, int py) const {
        return px >= x && px < x + width && py >= y && py < y + height;
    }

    int centerX() const { return x + width / 2; }
    int centerY() const { return y + height / 2; }
};

static constexpr ScreenRect Footer{8, 204, ScreenWidth - 16, 32};
static constexpr ScreenRect FooterLeft{8, Footer.y, 96, Footer.height};
static constexpr ScreenRect FooterMiddle{112, Footer.y, 96, Footer.height};
static constexpr ScreenRect FooterRight{216, Footer.y, 96, Footer.height};
static constexpr ScreenRect FooterKeep{8, Footer.y, 148, Footer.height};
static constexpr ScreenRect FooterDiscard{164, Footer.y, 148, Footer.height};
static constexpr ScreenRect SettingsButton{268, 4, 44, 32};
static constexpr ScreenRect SettingsBack{236, 0, 84, HeaderHeight};
static constexpr ScreenRect SettingsWifi{172, 128, 140, 48};
static constexpr ScreenRect SettingsApp{172, 176, 140, 48};
static constexpr ScreenRect PreviousArrow{34, RingY - 24, 44, 48};
static constexpr ScreenRect NextArrow{242, RingY - 24, 44, 48};

enum class View { Home, Settings, Hotspot, App, Browser, DiscardSession };

static bool fail(const char *reason) {
    failure = reason;
    return false;
}

static void drawCode(esp_qrcode_handle_t qr) {
    const int modules = esp_qrcode_get_size(qr);
    constexpr int BoxSize = 156;
    // Reserve four modules of white space on all sides of the code.
    const int scale = BoxSize / (modules + 8);
    const int inset = (BoxSize - modules * scale) / 2;
    const int left = 8 + inset;
    const int top = 43 + inset;
    tft.fillRect(8, 43, BoxSize, BoxSize, TFT_WHITE);
    for (int y = 0; y < modules; ++y) {
        for (int x = 0; x < modules; ++x) {
            if (esp_qrcode_get_module(qr, x, y)) {
                tft.fillRect(left + x * scale, top + y * scale, scale, scale, TFT_BLACK);
            }
        }
    }
}

static bool drawQr(const char *value) {
    esp_qrcode_config_t config = ESP_QRCODE_CONFIG_DEFAULT();
    config.display_func = drawCode;
    return esp_qrcode_generate(&config, value) == ESP_OK;
}

static void drawButton(const char *label, const ScreenRect &rect = Footer,
                       uint16_t border = ControlBackground) {
    tft.fillRoundRect(rect.x, rect.y, rect.width, rect.height, 6, ControlBackground);
    if (border != ControlBackground) tft.drawRoundRect(rect.x, rect.y, rect.width, rect.height, 6, border);
    tft.setTextColor(ScreenInk, ControlBackground);
    tft.drawCentreString(label, rect.centerX(), rect.centerY() - 8, 2);
}

static void drawScreenTitle(const char *title, bool headerBar = false) {
    tft.fillScreen(ScreenBackground);
    const uint16_t titleBackground = headerBar ? ControlBackground : ScreenBackground;
    if (headerBar) tft.fillRect(0, 0, ScreenWidth, HeaderHeight, titleBackground);
    tft.setTextColor(ScreenInk, titleBackground);
    tft.setTextSize(2);
    tft.drawString(title, 12, 8, 2);
    tft.setTextSize(1);
}

static void drawSetup() {
    drawScreenTitle("Sauce Mode setup");
    tft.drawString("Join Wi-Fi, then pair this device.", 12, 80, 2);
    drawButton("Wi-Fi setup", FooterLeft, BreakTeal);
    drawButton("Pair device", FooterMiddle, FocusRed);
    drawButton("App setup", FooterRight);
}

static void drawAppQrStatus(bool verified) {
    tft.fillRect(QrTextX, 91, ScreenWidth - QrTextX, 52, ScreenBackground);
    tft.setTextColor(ScreenInk, ScreenBackground);
    tft.drawString(verified ? "Secure connection" : "Scan the QR code", QrTextX, 96, 2);
    tft.drawString(verified ? "verified." : "in Sauce Mode.", QrTextX, 120, 2);
}

static void drawAppSetup(AppSetup app, bool verified) {
    drawScreenTitle("Sauce Mode app");
    const char *label = nullptr;
    if (app == AppSetup::Open) {
        if (drawQr(pairing.qr)) {
            drawAppQrStatus(verified);
        } else {
            tft.drawString("Could not generate the setup QR", 8, 89, 2);
        }
    } else {
        if (app == AppSetup::Starting) label = "Starting Bluetooth...";
        else if (app == AppSetup::Closing) label = "Closing Bluetooth...";
        else label = "Bluetooth setup unavailable.";
        tft.drawString(label, 8, 89, 2);
    }
    if (app == AppSetup::Open || app == AppSetup::Failed) drawButton("Back");
}

static bool startDiscovery() {
    uint8_t id[6], proof[16];
    if (esp_efuse_mac_get_default(id) != ESP_OK) return fail("Cannot read factory ID");
    char address[13];
    tomato::hex(id, address);
    Serial.printf("Device: Tomato-%s\n", address);
    // Use the ESP32 SAR entropy source until the BLE controller takes over.
    bootloader_random_enable();
    const bool identityOk = loadIdentity();
    esp_fill_random(proof, sizeof(proof));
    if (!identityOk) {
        bootloader_random_disable();
        return fail("Cannot load device key");
    }
    pairing = tomato::label(id, proof);
    snprintf(hotspotName, sizeof(hotspotName), "Sauce Mode-Setup-%s", address + 6);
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
    if (!startWifiWorker(hotspotName)) return fail("Wi-Fi worker unavailable");
    return true;
}

static void drawHotspot(Hotspot status) {
    drawScreenTitle("Wi-Fi setup");
    if (status == Hotspot::Failed) {
        tft.drawString("Could not open hotspot.", 8, 66, 2);
        drawButton("Back");
        return;
    }
    if (status == Hotspot::Starting || status == Hotspot::Closing) {
        tft.drawString(status == Hotspot::Starting ? "Opening hotspot..." : "Closing hotspot...", 8, 66, 2);
        return;
    }
    const String ip = WiFi.softAPIP().toString();
    const String url = "http://" + ip + "/";
    if (drawQr(url.c_str())) {
        tft.drawString("Join the open hotspot", QrTextX, 60, 1);
        tft.drawString(hotspotName, QrTextX, 78, 1);
        tft.drawString("Then scan this QR", QrTextX, 108, 1);
        tft.drawString("to open setup.", QrTextX, 126, 1);
        tft.drawString(ip, QrTextX, 156, 1);
    } else {
        tft.drawString("Could not generate the setup QR", 8, 89, 2);
    }
    drawButton("Close hotspot");
}

static void drawBrowserPairing(BrowserPairing status, const char *url) {
    drawScreenTitle("Pair with Google");
    switch (status) {
    case BrowserPairing::CodeReady: {
        if (drawQr(url)) {
            tft.drawString("Scan with your", QrTextX, 88, 2);
            tft.drawString("phone camera.", QrTextX, 112, 2);
            tft.drawString("Sign in with Google.", QrTextX, 144, 2);
        } else {
            tft.drawString("Could not generate the setup QR", 8, 89, 2);
        }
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
    drawButton("Back");
}

static bool readyToRecord(time_t now, int32_t epoch) {
    return now >= 1704067200 && epoch >= 0;
}

static bool timerButtonDown(uint32_t now) {
    constexpr uint32_t DebounceMs = 30;
    const bool pressed = digitalRead(TimerButtonPin) == LOW;
    static bool lastReading = pressed;
    static bool stablePressed = pressed;
    static uint32_t changedAt = now;
    if (pressed != lastReading) {
        lastReading = pressed;
        changedAt = now;
    }
    if (now - changedAt >= DebounceMs) stablePressed = pressed;
    return stablePressed;
}

enum class TimerAction { None, Toggle, Stop };

class TimerPress {
public:
    TimerAction read(bool down, bool enabled, tomato::FocusTimer::State phase, uint32_t now) {
        if (down && !down_) {
            pressedAt_ = now;
            phase_ = phase;
            pending_ = enabled;
        }
        down_ = down;
        if (!enabled || phase != phase_) pending_ = false;
        if (!pending_) return TimerAction::None;
        if (now - pressedAt_ >= 1000) {
            pending_ = false;
            return TimerAction::Stop;
        }
        if (down) return TimerAction::None;
        pending_ = false;
        return TimerAction::Toggle;
    }

private:
    bool down_ = false, pending_ = false;
    uint32_t pressedAt_ = 0;
    tomato::FocusTimer::State phase_ = tomato::FocusTimer::State::Ready;
};

static void saveFinishedFocus(tomato::FocusTimer::State before) {
    using State = tomato::FocusTimer::State;
    if (before == State::Focus && focusTimer.state() != State::Focus) {
        FocusSessions::save(focusTimer.activity(), focusStartedAt, focusTimer.actualSeconds(), focusEpoch);
        FocusSessions::timerStopped(focusEpoch);
    }
}

static void drawDiscardSession() {
    tft.fillScreen(ScreenBackground);
    tft.setTextColor(ScreenInk, ScreenBackground);
    tft.drawCentreString("Discard old pairing sessions?", TimerX, 78, 2);
    tft.drawCentreString("This removes them from the CYD.", TimerX, 108, 2);
    drawButton("Keep", FooterKeep);
    drawButton("Discard", FooterDiscard, FocusRed);
}

static void drawActivityName(String name, const ScreenRect &rect) {
    const int maxWidth = rect.width - 12;
    const int font = tft.textWidth(name, 2) <= maxWidth ? 2 : 1;
    if (tft.textWidth(name, font) > maxWidth) {
        const int available = maxWidth - tft.textWidth("...", font);
        do {
            size_t end = name.length() - 1;
            while (end > 0 && (static_cast<uint8_t>(name[end]) & 0xc0) == 0x80) --end;
            name.remove(end);
        } while (tft.textWidth(name, font) > available);
        name += "...";
    }
    tft.drawCentreString(name, rect.centerX(), rect.centerY() - tft.fontHeight(font) / 2, font);
}

static void drawSettingsButton() {
    const int x = SettingsButton.centerX();
    const int y = SettingsButton.centerY();
    constexpr int toothOffsets[][2] = {{0, 9}, {6, 6}, {9, 0}, {6, -6}};
    for (const auto &offset : toothOffsets) {
        const int dx = offset[0], dy = offset[1];
        tft.drawWideLine(x - dx, y - dy, x + dx, y + dy, 4, ScreenInk, ScreenBackground);
    }
    tft.fillCircle(x, y, 7, ScreenInk);
    tft.fillSmoothCircle(x, y, 3, ScreenBackground, ScreenInk);
}

static void drawActivityArrow(bool forward) {
    const auto &rect = forward ? NextArrow : PreviousArrow;
    const int x = rect.centerX();
    const int tip = x + (forward ? 7 : -7);
    const int tail = x + (forward ? -7 : 7);
    tft.drawWideLine(tail, RingY - 12, tip, RingY, 4, ScreenInk, ScreenBackground);
    tft.drawWideLine(tip, RingY, tail, RingY + 12, 4, ScreenInk, ScreenBackground);
}

static void drawCycleProgress() {
    const int total = focusTimer.activity().allGold;
    const int completed = focusTimer.completedTomatoes();
    const int spacing = total <= 9 ? 12 : total <= 52 ? 8 : 5;
    const int perRow = (total <= 9 ? 100 : 92) / spacing + 1;
    const int radius = std::min(4, spacing / 2 - 1);
    for (int start = 0; start < total; start += perRow) {
        const int count = std::min(perRow, total - start);
        const int left = TimerX - (count - 1) * spacing / 2;
        const int y = ProgressY + (start / perRow) * spacing;
        for (int dot = 0; dot < count; ++dot) {
            tft.fillCircle(left + dot * spacing, y, radius, start + dot < completed ? FocusRed : ProgressGrey);
        }
    }
}

static void drawTimerFrame(bool justPaired, bool storageFull, bool hasStale, bool timeAndLinkReady) {
    using State = tomato::FocusTimer::State;
    const auto state = focusTimer.state();
    tft.fillScreen(ScreenBackground);
    tft.setTextColor(ScreenInk, ScreenBackground);
    drawSettingsButton();
    const bool canDiscard = !focusTimer.active() && storageFull && hasStale;
    const String &name = focusTimer.activity().name;
    if (name.isEmpty()) {
        tft.drawCentreString("No recipes", TimerX, RingY - 8, 2);
    } else {
        if (focusTimer.onBreak()) {
            const char *label = state == State::LongBreak ? "All Gold! - Long break" : "Short break";
            tft.drawCentreString(focusTimer.paused() ? "Break paused" : label, TimerX, BreakLabelY, 2);
        } else {
            if (state == State::Focus) {
                tft.drawCentreString(focusTimer.paused() ? "Paused" : "Cooking", TimerX, BreakLabelY, 2);
            }
            drawActivityName(name, canDiscard ? FooterKeep : Footer);
        }
        drawCycleProgress();
    }
    const char *message = "";
    if (!focusTimer.active()) {
        if (storageFull) message = "Session storage full";
        else if (state == State::BreakComplete) message = "Break complete";
        else if (name.isEmpty()) message = "Add one in Settings";
        else if (!timeAndLinkReady) message = "Waiting for internet time and link";
        else if (justPaired) message = "Device paired";
    }
    tft.drawString(message, 12, 12, 2);
    if (focusTimer.onBreak()) {
        drawButton("Skip break");
    } else if (!focusTimer.active()) {
        if (!name.isEmpty()) {
            drawActivityArrow(false);
            drawActivityArrow(true);
        }
        if (canDiscard) {
            drawButton("Discard old sessions", FooterDiscard, FocusRed);
        }
    }
}

static void drawRingArc(uint32_t start, uint32_t end, uint16_t color) {
    tft.drawArc(TimerX, RingY, RingRadius, RingInnerRadius, start, end, color, ScreenBackground);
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
        tft.fillRect(TimerX - 60, DigitsY, 120, 32, ScreenBackground);
    }
    char time[12];
    snprintf(time, sizeof(time), "%02lu:%02lu", static_cast<unsigned long>(seconds / 60),
             static_cast<unsigned long>(seconds % 60));
    tft.setTextColor(ScreenInk, ScreenBackground);
    tft.setTextSize(wideTime ? 2 : 3);
    tft.drawCentreString(time, TimerX, DigitsY + (wideTime ? 4 : 0), 1);
    tft.setTextSize(1);
    tft.endWrite();
}

static void drawSettingsMenuItem(const char *label, const ScreenRect &item) {
    const int textY = item.centerY() - 8;
    tft.drawFastHLine(item.x, item.y, item.width, TimerTrack);
    tft.drawString(label, item.x + 4, textY, 2);
    tft.drawRightString(">", item.x + item.width - 4, textY, 2);
}

static void drawSettings(const IPAddress &address) {
    drawScreenTitle("Settings", true);
    tft.drawCentreString("Back", SettingsBack.centerX(), SettingsBack.centerY() - 8, 2);
    tft.setTextColor(ScreenInk, ScreenBackground);
    if (address == IPAddress()) {
        tft.drawString("Connect to Wi-Fi to edit recipes.", 12, 68, 2);
    } else {
        const String ip = address.toString();
        const String url = "http://" + ip + "/";
        const bool qrDrawn = drawQr(url.c_str());
        tft.drawString(qrDrawn ? "Scan to edit recipes" : "Edit recipes", QrTextX, 52, 2);
        tft.drawString("IP address", QrTextX, 80, 2);
        tft.drawString(ip, QrTextX, 100, 2);
    }
    drawSettingsMenuItem("Go to Wi-Fi setup", SettingsWifi);
    drawSettingsMenuItem("Go to app setup", SettingsApp);
}

void setup() {
    Serial.begin(115200);
    pinMode(21, OUTPUT);
    digitalWrite(21, HIGH);
    pinMode(TimerButtonPin, INPUT_PULLUP);
    timerStrip.begin();
    resetTimerStrip();
    tft.init();
    tft.setRotation(3);
    tft.fillScreen(TFT_BLACK);
    touchSpi.begin(25, 39, 32, 33);
    touch.begin(touchSpi);
    touch.setRotation(0);  // Keep the raw axes that the touch calibration was measured in.
    ready = startDiscovery();
    if (!ready) {
        drawScreenTitle("Setup unavailable");
        tft.drawString(failure, 12, 63, 2);
        tft.drawString("Restart the CYD to try again.", 12, 89, 2);
        Serial.println(failure);
    }
}

void loop() {
    static View view = View::Home;
    static bool shownLinked = deviceLinked();
    static bool touchDown, dirty = true, justPaired;
    static bool timerTouch;
    static TimerPress physicalPress, touchPress;
    static Hotspot shownHotspot = Hotspot::Off;
    static AppSetup shownApp = AppSetup::Off;
    static bool shownPeer;
    static BrowserPairing shownBrowser = BrowserPairing::Idle;
    static uint32_t shownSeconds = UINT32_MAX;
    static uint32_t activityGeneration = Activities::generation();
    static IPAddress shownAddress;
    static bool shownStorageFull, shownHasStale, shownCanRecord;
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
    updateTimerStrip(now);
    if (focusTimer.state() != before) {
        saveFinishedFocus(before);
        dirty = true;
    }
    const bool storageFull = FocusSessions::full();
    const bool hasStale = storageFull && FocusSessions::hasStale();
    const auto wallTime = time(nullptr);
    const int32_t epoch = devicePairingEpoch();
    const bool timeAndLinkReady = readyToRecord(wallTime, epoch);
    if (shownStorageFull != storageFull || shownHasStale != hasStale || shownCanRecord != timeAndLinkReady) {
        shownStorageFull = storageFull;
        shownHasStale = hasStale;
        shownCanRecord = timeAndLinkReady;
        dirty = true;
    }
    if (view == View::DiscardSession && !hasStale) {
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
            if (dirty) drawTimerFrame(justPaired, storageFull, hasStale, timeAndLinkReady);
            if (dirty || seconds != shownSeconds) {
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
            drawAppQrStatus(verified);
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

    bool skipBreak = false;
    const bool touched = touch.touched();
    if (touched && !touchDown) {
        const TS_Point point = touch.getPoint();
        const int portraitY = constrain(map(point.y, 300, 3900, 0, ScreenWidth - 1), 0, ScreenWidth - 1);
        const int x = ScreenWidth - 1 - portraitY;
        const int y = constrain(map(point.x, 395, 3895, 0, ScreenHeight - 1), 0, ScreenHeight - 1);
        const int dx = x - TimerX, dy = y - RingY;
        const bool insideRing = dx * dx + dy * dy <= RingInnerRadius * RingInnerRadius;
        if (view == View::Settings) {
            if (SettingsBack.contains(x, y)) {
                view = View::Home;
            } else if (SettingsWifi.contains(x, y)) {
                setSetupHotspot(true);
                view = View::Hotspot;
            } else if (SettingsApp.contains(x, y)) {
                openAppSetup();
                view = View::App;
            }
            dirty = view != View::Settings;
        } else if (view == View::Home && linked && SettingsButton.contains(x, y)) {
            view = View::Settings;
            dirty = true;
        } else if (view == View::Home && linked && !focusTimer.active() &&
                   !focusTimer.activity().name.isEmpty() &&
                   (PreviousArrow.contains(x, y) || NextArrow.contains(x, y))) {
            focusTimer.setActivity(Activities::selectAdjacent(NextArrow.contains(x, y)));
            justPaired = false;
            dirty = true;
        } else if (view == View::Home && linked && insideRing) {
            timerTouch = true;
        } else if (Footer.contains(x, y)) {
            switch (view) {
            case View::Home:
                if (!linked) {
                    if (FooterLeft.contains(x, y)) {
                        setSetupHotspot(true);
                        view = View::Hotspot;
                    } else if (FooterMiddle.contains(x, y)) {
                        startBrowserPairing();
                        view = View::Browser;
                    } else if (FooterRight.contains(x, y)) {
                        openAppSetup();
                        view = View::App;
                    }
                } else if (focusTimer.onBreak()) {
                    skipBreak = true;
                } else if (!focusTimer.active() && hasStale && FooterDiscard.contains(x, y)) {
                    view = View::DiscardSession;
                }
                break;
            case View::DiscardSession:
                if (FooterDiscard.contains(x, y)) {
                    FocusSessions::discardStale();
                    view = View::Home;
                } else if (FooterKeep.contains(x, y)) {
                    view = View::Home;
                }
                break;
            case View::Settings:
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
    if (!touched) timerTouch = false;
    const bool timerEnabled = view == View::Home && linked;
    const auto beforeAction = focusTimer.state();
    const auto actionNow = millis();
    const auto buttonAction = physicalPress.read(timerButtonDown(actionNow), timerEnabled, beforeAction, actionNow);
    const auto touchAction = touchPress.read(timerTouch, timerEnabled, beforeAction, actionNow);
    const bool stop = skipBreak || buttonAction == TimerAction::Stop || touchAction == TimerAction::Stop;
    if (timerEnabled && (stop || buttonAction == TimerAction::Toggle || touchAction == TimerAction::Toggle)) {
        const bool active = focusTimer.active();
        const bool canStart = !storageFull && timeAndLinkReady && focusTimer.activity().tomatoTime > 0;
        if (active || (!stop && canStart)) {
            if (!active) {
                resetTimerStrip();
                focusStartedAt = time(nullptr);
                focusEpoch = epoch;
            }
            if (stop) focusTimer.stop(now);
            else focusTimer.startPauseOrResume(now);
            if (focusTimer.state() == tomato::FocusTimer::State::Focus) {
                if (focusTimer.paused()) {
                    FocusSessions::timerStopped(focusEpoch);
                } else {
                    const auto duration = focusTimer.phaseDuration();
                    const auto elapsed = duration - focusTimer.remaining(now);
                    // Keep the cloud deadline aligned with the remaining active time.
                    FocusSessions::timerStarted(wallTime - elapsed, duration, focusEpoch);
                }
            }
            updateTimerStrip(now); // clear on stop before writing to flash
            saveFinishedFocus(beforeAction);
            justPaired = false;
            dirty = true;
        }
    }
    delay(10);
}
