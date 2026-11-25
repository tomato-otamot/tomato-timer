#pragma once
#include "wifi_packet.h"
enum class Hotspot { Off, Starting, Open, Closing, Failed };

bool startWifiWorker(const char *hotspotName, const char *hotspotPassword);
void setSetupHotspot(bool open);
Hotspot setupHotspot();
// Static, non-secret status codes. All I/O happens off the BLE callback.
const char *submitNetwork(const tomato::Network &network);
const char *wifiJoinFailure();
void wifiReport(char (&out)[48]);
size_t networkScan(bool start, uint8_t (&out)[180]);
const char *queuePairing(const uint8_t *payload, size_t length);
