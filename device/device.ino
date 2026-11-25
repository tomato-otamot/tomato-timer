/* Tomato Timer firmware for the ESP32 CYD. */

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiManager.h>

#include "activities.h"
#include "activity_editor.h"
#include "config.h"
#include "cyd_ui.h"
#include "device_auth.h"
#include "firebase_client.h"
#include "focus_sessions.h"

namespace {
static_assert(sizeof(SETUP_WIFI_PASSWORD) >= 9 && sizeof(SETUP_WIFI_PASSWORD) <= 64,
              "The Wi-Fi setup password must be 8 to 63 bytes long.");

Preferences storage;
String setupSsid;
}

void setup() {
  Serial.begin(115200);
  WiFi.mode(WIFI_STA);
  const String &id = DeviceAuth::deviceId();
  setupSsid = "Pomodoro-Setup-" + id.substring(id.length() - 6);
  CydUi::begin();

  WiFiManager manager;
  manager.setDebugOutput(false);
  manager.setConnectTimeout(20);
  manager.setConfigPortalTimeout(0);
  manager.setAPCallback([](WiFiManager *) {
    const IPAddress portalIp = WiFi.softAPIP();
    if (portalIp == IPAddress(0, 0, 0, 0)) {
      Serial.println("The Wi-Fi setup hotspot has no IP address.");
      return;
    }
    Serial.println("Join setup hotspot: " + setupSsid);
    Serial.println("Setup hotspot password: see CYD_SETUP_WIFI_PASSWORD in config.local.h");
    Serial.println("Open http://" + portalIp.toString() + "/ to configure Wi-Fi.");
    CydUi::showWifiSetup(setupSsid, portalIp);
  });
  Serial.println("Trying saved Wi-Fi settings...");
  while (!manager.autoConnect(setupSsid.c_str(), SETUP_WIFI_PASSWORD)) {
    Serial.println("Wi-Fi setup ended before connecting. Trying again in 5 seconds.");
    delay(5000);
  }

  WiFi.setAutoReconnect(true);
  configTime(0, 0, "time.google.com", "pool.ntp.org");

  if (storage.begin("focus-cyd")) {
    Activities::restore(storage);
    DeviceAuth::restore(storage);
    Activities::setCloudOwner();
    FocusSessions::restore(storage);
  }
  Activities::begin();
  ActivityEditor::begin();
}

void loop() {
  const bool wasPaired = !DeviceAuth::ownerUid().isEmpty();
  CydUi::drawScreen();
  CydUi::pollControls();
  ActivityEditor::poll();
  Activities::finishSync();

  const uint32_t now = millis();
  const bool networkReady = WiFi.status() == WL_CONNECTED && Firebase::clockReady();
  DeviceAuth::pollPairing(now, networkReady);
  if (!wasPaired && !DeviceAuth::ownerUid().isEmpty()) {
    Activities::setCloudOwner();
    CydUi::showMessage("Device paired");
  }

  if (networkReady && !Activities::syncRunning()) {
    const auto &focus = FocusSessions::status();
    if (FocusSessions::uploadIfDue(now, CydUi::drawScreen)) {
      if (!focus.pending) CydUi::showMessage("Session saved");
      CydUi::drawScreen();
    } else if (!focus.active && !focus.pending) {
      Activities::sync();
    }
  }

  FocusSessions::tick();
  delay(2);
}
