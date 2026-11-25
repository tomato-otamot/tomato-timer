#pragma once

#include <Arduino.h>
#include <IPAddress.h>

namespace CydUi {
void begin();
void showWifiSetup(const String &ssid, const IPAddress &address);
void showMessage(const String &message);
void drawScreen();
void pollControls();
}
