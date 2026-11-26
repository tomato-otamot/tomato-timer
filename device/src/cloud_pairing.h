#pragma once

#include <stddef.h>
#include <stdint.h>
#include <time.h>

constexpr int PairingLowMemory = -1;
// Network worker only. Returns the HTTP status, 0 on transport failure,
// or PairingLowMemory when TLS cannot allocate the record buffer.
int completeCloudPairing(const char *sessionId, const char *ticket);

constexpr size_t BrowserPairingUrlSize = 110;
struct BrowserPairingRequest {
    char id[20], hash[65], signature[129];
    time_t expiresAt;
};

bool createBrowserPairing(BrowserPairingRequest &request, char (&url)[BrowserPairingUrlSize]);
int postBrowserPairing(const BrowserPairingRequest &request);

int readCloudDeviceLink(int32_t &epoch);
int uploadCloudActivities(int32_t epoch, const char *body);

int uploadCloudFocusSession(int32_t epoch, const char *body);
int uploadCloudTimerState(int32_t epoch, const char *body);
