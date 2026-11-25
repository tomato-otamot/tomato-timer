#include "browser_pairing.h"
#include "device_link.h"

#include <Arduino.h>

namespace {
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
BrowserPairing status = BrowserPairing::Idle;
char activeUrl[BrowserPairingUrlSize]{};

void publish(BrowserPairing next, const char *url = "") {
    portENTER_CRITICAL(&lock);
    status = next;
    memset(activeUrl, 0, sizeof(activeUrl));
    strlcpy(activeUrl, url, sizeof(activeUrl));
    portEXIT_CRITICAL(&lock);
}
}

void startBrowserPairing() {
    portENTER_CRITICAL(&lock);
    if (status != BrowserPairing::Starting && status != BrowserPairing::CodeReady) {
        status = BrowserPairing::Starting;
    }
    portEXIT_CRITICAL(&lock);
}

bool browserPairingInProgress() {
    portENTER_CRITICAL(&lock);
    const bool waiting = status == BrowserPairing::Starting || status == BrowserPairing::CodeReady;
    portEXIT_CRITICAL(&lock);
    return waiting;
}

BrowserPairing browserPairingStatus(char (&url)[BrowserPairingUrlSize]) {
    portENTER_CRITICAL(&lock);
    const auto result = status;
    memcpy(url, activeUrl, sizeof(activeUrl));
    portEXIT_CRITICAL(&lock);
    return result;
}

void serviceBrowserPairing(bool networkReady) {
    static BrowserPairingRequest request{};
    static uint32_t nextPoll = 0;
    static unsigned initialFailures = 0;
    static char pendingUrl[BrowserPairingUrlSize]{};
    char url[BrowserPairingUrlSize];
    const auto current = browserPairingStatus(url);
    if (current != BrowserPairing::Starting && current != BrowserPairing::CodeReady) return;
    if (request.expiresAt && time(nullptr) >= request.expiresAt) {
        request = {};
        memset(pendingUrl, 0, sizeof(pendingUrl));
        publish(BrowserPairing::Expired);
        return;
    }
    if (!networkReady) {
        if (!request.expiresAt) publish(BrowserPairing::NeedsWifi);
        return;
    }
    if (request.expiresAt && static_cast<int32_t>(millis() - nextPoll) < 0) return;
    if (!request.expiresAt) {
        initialFailures = 0;
        if (!createBrowserPairing(request, pendingUrl)) {
            request = {};
            memset(pendingUrl, 0, sizeof(pendingUrl));
            publish(BrowserPairing::Failed);
            return;
        }
    }
    const int reply = postBrowserPairing(request);
    nextPoll = millis() + 5000;
    if (reply == 202) {
        if (current == BrowserPairing::Starting) publish(BrowserPairing::CodeReady, pendingUrl);
        return;
    }
    // Reuse the proof on temporary errors. Once displayed, keep the QR usable
    // until it expires. Limit retries before a QR has been opened.
    if ((reply == 0 || reply >= 500 || reply == 429) &&
        (current == BrowserPairing::CodeReady || ++initialFailures < 3)) return;
    request = {};
    memset(pendingUrl, 0, sizeof(pendingUrl));
    if (reply == 200) {
        confirmDeviceLink();
        publish(BrowserPairing::Linked);
    }
    else if (reply == 409) publish(BrowserPairing::Unavailable);
    else if (reply == 410) publish(BrowserPairing::Expired);
    else if (reply == PairingLowMemory) publish(BrowserPairing::LowMemory);
    else if (reply == 404) publish(BrowserPairing::BackendMissing);
    else if (reply == 401 || reply == 403) publish(BrowserPairing::DeviceRejected);
    else publish(BrowserPairing::Failed);
}
