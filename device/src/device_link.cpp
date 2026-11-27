#include "device_link.h"

#include <Arduino.h>
#include <Preferences.h>
#include <atomic>

#include "cloud_pairing.h"

namespace {
constexpr char Namespace[] = "tomato-link";
constexpr char LinkedKey[] = "paired";
constexpr uint32_t CheckInterval = 60000;
std::atomic<bool> linked{false};
std::atomic<int32_t> pairingEpoch{-1};
bool savedLink;
uint32_t nextCheck;

// The network worker owns updates. The main loop only reads the atomic flag.
void rememberLink(bool paired) {
    linked = paired;
    if (paired == savedLink) return;
    Preferences storage;
    if (storage.begin(Namespace) && storage.putBool(LinkedKey, paired) == sizeof(bool)) {
        savedLink = paired;
    } else {
        Serial.println("Sauce Mode: could not save the device link for reboot.");
    }
}
}

void restoreDeviceLink() {
    Preferences storage;
    savedLink = storage.begin(Namespace) && storage.isKey(LinkedKey) && storage.getBool(LinkedKey);
    linked = savedLink;
    nextCheck = millis();
}

bool deviceLinked() { return linked.load(); }
int32_t devicePairingEpoch() { return pairingEpoch.load(); }

void confirmDeviceLink() {
    pairingEpoch = -1;
    rememberLink(true);
    nextCheck = millis();
}

void refreshDeviceLink() {
    if (static_cast<int32_t>(millis() - nextCheck) < 0) return;
    int32_t epoch = -1;
    const int status = readCloudDeviceLink(epoch);
    if (status == 200 || status == 204) {
        pairingEpoch = epoch;
        rememberLink(status == 200);
    }
    nextCheck = millis() + CheckInterval;
}
