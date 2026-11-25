#include "cyd_ui.h"

#include <SPI.h>
#include <TFT_eSPI.h>
#include <WiFi.h>
#include <XPT2046_Touchscreen.h>
#include <qrcode.h>

#include "activities.h"
#include "device_auth.h"
#include "firebase_client.h"
#include "focus_sessions.h"

namespace CydUi {
namespace {
constexpr int TouchClock = 25, TouchMiso = 39, TouchMosi = 32, TouchSelect = 33, TouchIrq = 36;
constexpr int FocusButtonPin = 22, ActivityButtonPin = 27;
constexpr int RedLed = 4, GreenLed = 16, BlueLed = 17;
constexpr uint16_t PanelBackground = 0xEF7B;
constexpr uint16_t PanelInk = 0x1146;
constexpr uint16_t ButtonFill = 0x234D;

TFT_eSPI display;
SPIClass touchBus(VSPI);
XPT2046_Touchscreen touch(TouchSelect, TouchIrq);
bool touchDown = false;
String screenMessage;
String drawnScreen;
bool activitySettings = false;

struct Button {
  int pin;
  bool rawDown = false;
  bool stableDown = false;
  uint32_t changedAt = 0;

  explicit Button(int inputPin) : pin(inputPin) {}

  bool pressed() {
    const bool down = digitalRead(pin) == LOW;
    if (rawDown != down) {
      rawDown = down;
      changedAt = millis();
    }
    if (stableDown != rawDown && millis() - changedAt >= 35) {
      stableDown = rawDown;
      return stableDown;
    }
    return false;
  }
};

Button focusButton(FocusButtonPin);
Button activityButton(ActivityButtonPin);

void drawHeader(const char *title) {
  display.fillScreen(PanelBackground);
  display.fillRect(0, 0, 320, 38, PanelInk);
  display.setTextColor(TFT_WHITE, PanelInk);
  display.drawString(title, 14, 10, 2);
  display.setTextColor(PanelInk, PanelBackground);
}

void drawCentered(const String &label, int32_t y, uint8_t font = 2) {
  display.drawCentreString(label, 160, y, font);
}

void drawButton(const char *label, int32_t x, int32_t y, int32_t width) {
  display.fillRoundRect(x, y, width, 54, 7, ButtonFill);
  display.setTextColor(TFT_WHITE, ButtonFill);
  display.drawCentreString(label, x + width / 2, y + 18, 2);
  display.setTextColor(PanelInk, PanelBackground);
}

bool drawPairingCode() {
  // Version 8 leaves space for the UID, code, and default Firebase Hosting origin.
  constexpr uint8_t version = 8;
  uint8_t pixels[512];
  QRCode qr;
  if (qrcode_getBufferSize(version) > sizeof(pixels) ||
      qrcode_initText(&qr, pixels, version, ECC_LOW, DeviceAuth::pairingUrl().c_str()) != 0) return false;
  constexpr int32_t scale = 3;
  const int32_t area = (qr.size + 8) * scale;
  const int32_t left = (320 - area) / 2;
  constexpr int32_t top = 60;
  display.fillRect(left, top, area, area, TFT_WHITE);
  display.startWrite();
  for (int32_t y = 0; y < qr.size; ++y) {
    for (int32_t x = 0; x < qr.size; ++x) {
      if (qrcode_getModule(&qr, x, y)) {
        display.fillRect(left + (x + 4) * scale, top + (y + 4) * scale, scale, scale, TFT_BLACK);
      }
    }
  }
  display.endWrite();
  return true;
}

void focusAction() {
  if (activitySettings) return;
  const auto &focus = FocusSessions::status();
  if (focus.active) {
    FocusSessions::finish();
  } else if (focus.pending) {
    if (FocusSessions::requestRetry()) drawScreen();
  } else if (!DeviceAuth::ownerUid().isEmpty() && Firebase::clockReady()) {
    if (const auto *activity = Activities::selected()) {
      FocusSessions::start(activity->id, activity->name, activity->seconds);
    }
  }
}

void nextActivity() {
  const auto &focus = FocusSessions::status();
  if (DeviceAuth::ownerUid().isEmpty() || focus.active || focus.pending || activitySettings ||
      !Firebase::clockReady() || !Activities::selected()) return;
  Activities::selectNext();
  screenMessage = "";
}

void handleTouch() {
  const auto &focus = FocusSessions::status();
  if (!touch.touched()) {
    touchDown = false;
    return;
  }
  if (touchDown) return;
  touchDown = true;
  const TS_Point point = touch.getPoint();
  const int32_t x = constrain(map(point.x, 300, 3900, 0, 319), 0, 319);
  const int32_t y = constrain(map(point.y, 200, 3700, 0, 239), 0, 239);
  if (focus.pending) {
    // Give the full-width retry button extra tolerance for resistive panel calibration.
    if (y >= 151 && y <= 231) focusAction();
    else Serial.printf("Touch outside Retry now (x=%ld, y=%ld).\n",
                       static_cast<long>(x), static_cast<long>(y));
    return;
  }
  if (!DeviceAuth::ownerUid().isEmpty() && !focus.active && !activitySettings && x >= 227 && y < 38) {
    activitySettings = true;
    return;
  }
  if (x < 18 || x >= 302 || y < 163 || y >= 217 || !DeviceAuth::pairingUrl().isEmpty()) return;
  if (activitySettings) {
    activitySettings = false;
  } else if (DeviceAuth::ownerUid().isEmpty()) {
    if (WiFi.status() == WL_CONNECTED && Firebase::clockReady()) DeviceAuth::startPairing();
  } else if (focus.active || x >= 162) {
    focusAction();
  } else if (x < 150) {
    nextActivity();
  }
}

void updateLed() {
  const auto &focus = FocusSessions::status();
  const bool pending = focus.pending;
  const bool ready = !DeviceAuth::ownerUid().isEmpty() && Firebase::clockReady() && !focus.active && !pending;
  const bool busy = focus.active || DeviceAuth::ownerUid().isEmpty();
  digitalWrite(RedLed, pending ? LOW : HIGH);
  digitalWrite(GreenLed, ready ? LOW : HIGH);
  digitalWrite(BlueLed, busy ? LOW : HIGH);
}
}

void drawScreen() {
  const auto &focus = FocusSessions::status();
  if (focus.active) {
    const uint32_t remaining = FocusSessions::remainingSeconds();
    const String screen = "active:" + String(remaining);
    if (drawnScreen == screen) return;
    if (!drawnScreen.startsWith("active:")) {
      drawHeader("Focus in progress");
      drawCentered(FocusSessions::activeLabel(), 56);
      drawButton("Finish early", 18, 163, 284);
    } else {
      display.fillRect(0, 85, 320, 62, PanelBackground);
    }
    char countdown[12];
    snprintf(countdown, sizeof(countdown), "%02lu:%02lu",
             static_cast<unsigned long>(remaining / 60), static_cast<unsigned long>(remaining % 60));
    drawCentered(countdown, 87, 6);
    drawnScreen = screen;
    return;
  }

  const bool wifiConnected = WiFi.status() == WL_CONNECTED;
  const bool networkReady = wifiConnected && Firebase::clockReady();
  const String localAddress = wifiConnected ? WiFi.localIP().toString() : String();
  const auto *activity = Activities::selected();
  const String &pairingMessage = DeviceAuth::pairingMessage();
  const String screen = DeviceAuth::pairingUrl() + "|" + screenMessage + "|" + pairingMessage + "|" + focus.uploadError +
                        "|" + String(focus.pending) + "|" + String(networkReady) + "|" +
                        DeviceAuth::ownerUid() + "|" + (activity ? activity->id : String()) + "|" +
                        Activities::listRevision() + "|" + String(activitySettings) + "|" +
                        localAddress + "|" + String(Activities::synced()) + "|" +
                        String(focus.retryRequested) + "|" + String(focus.uploading) + "|" +
                        String(focus.uploadResult);
  if (drawnScreen == screen) return;
  drawnScreen = screen;
  drawHeader(activitySettings ? "Settings" : "Pomodoro");
  if (!DeviceAuth::pairingUrl().isEmpty()) {
    drawCentered("Scan once to pair your Google account", 42);
    if (!drawPairingCode()) drawCentered("Pairing link is in Serial Monitor.", 116);
  } else if (DeviceAuth::ownerUid().isEmpty()) {
    drawCentered(pairingMessage.isEmpty() ? "Pair your Google account" : pairingMessage, 73);
    drawCentered(networkReady ? "Keep this screen open during setup" : "Waiting for Wi-Fi and internet time", 108);
    if (networkReady) drawButton("Pair device", 18, 163, 284);
  } else if (activitySettings) {
    drawCentered("Activity editor", 55, 4);
    drawCentered(localAddress.isEmpty() ? "Connect this board to Wi-Fi" : "http://" + localAddress, 95, 4);
    drawCentered(Activities::synced() ? "Activity list synced to Firestore" : "Firestore sync pending", 131);
    drawButton("Back", 18, 164, 284);
  } else if (focus.pending) {
    if (focus.uploading) {
      drawCentered("Uploading session", 64, 4);
      drawCentered("Waiting for Firestore", 110);
    } else {
      const char *title = focus.uploadResult == 403 ? "Firestore denied upload" :
                          focus.uploadResult ? "Upload failed" : "Session waiting to upload";
      drawCentered(title, 64, 4);
      const char *next = !wifiConnected ? "Waiting for Wi-Fi" :
                         !networkReady ? "Waiting for internet time" :
                         focus.retryRequested ? "Retry queued" : "The device will retry automatically";
      drawCentered(next, 110);
      if (!focus.uploadError.isEmpty()) drawCentered(focus.uploadError.substring(0, 43), 133);
      drawButton(focus.retryRequested ? "Retry queued" : "Retry now", 18, 163, 284);
    }
  } else {
    display.setTextColor(TFT_WHITE, PanelInk);
    display.drawString("Settings", 239, 10, 2);
    display.setTextColor(PanelInk, PanelBackground);
    drawCentered(screenMessage.isEmpty() ? "Choose an activity" : screenMessage, 56);
    if (!activity) {
      drawCentered("No activities", 93, 4);
      drawCentered("Add one using the activity editor", 149);
    } else {
      const String &name = activity->name;
      drawCentered(name, 93, display.textWidth(name, 4) <= 300 ? 4 : 2);
    }
    if (activity && Firebase::clockReady()) {
      drawButton("Next activity", 18, 163, 132);
      drawButton("Start focus", 162, 163, 140);
    } else if (activity) {
      drawCentered("Waiting for internet time", 172);
    }
  }
}

void begin() {
  pinMode(FocusButtonPin, INPUT_PULLUP);
  pinMode(ActivityButtonPin, INPUT_PULLUP);
  for (const int pin : {RedLed, GreenLed, BlueLed}) {
    pinMode(pin, OUTPUT);
    digitalWrite(pin, HIGH);
  }
  updateLed();
  display.init();
  display.setRotation(1);
  touchBus.begin(TouchClock, TouchMiso, TouchMosi, TouchSelect);
  touch.begin(touchBus);
  touch.setRotation(1);
  drawHeader("Pomodoro");
  drawCentered("Connecting to Wi-Fi", 104, 4);
  Serial.printf("CYD display initialized (TFT driver 0x%04X).\n", static_cast<unsigned>(TFT_DRIVER));
}

void showWifiSetup(const String &ssid, const IPAddress &address) {
  drawHeader("Wi-Fi setup");
  drawCentered("Join this hotspot from your phone or laptop", 62);
  drawCentered(ssid, 96, 4);
  drawCentered("Open http://" + address.toString(), 147);
}

void showMessage(const String &message) {
  screenMessage = message;
}

void pollControls() {
  updateLed();
  handleTouch();
  if (focusButton.pressed()) focusAction();
  if (activityButton.pressed()) nextActivity();
}
}
