#pragma once

#include "cloud_pairing.h"

enum class BrowserPairing { Idle, Starting, CodeReady, Linked, Unavailable, NeedsWifi, Expired, LowMemory, BackendMissing, DeviceRejected, Failed };

void startBrowserPairing();
bool browserPairingInProgress();
BrowserPairing browserPairingStatus(char (&url)[BrowserPairingUrlSize]);
void serviceBrowserPairing(bool networkReady);
