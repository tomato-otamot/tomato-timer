#pragma once
#include <cstdint>
#include <cstring>

namespace tomato {
// Protected personal networks; SSID is UTF-8 bytes, passphrase printable ASCII.
struct Network { char ssid[33]; char password[64]; };
inline bool makeNetwork(const uint8_t *ssid, size_t ssidLength,
                        const uint8_t *password, size_t passwordLength, Network &out) {
    if (!ssidLength || ssidLength > 32 || passwordLength < 8 || passwordLength > 63 ||
        memchr(ssid, 0, ssidLength)) return false;
    for (size_t i = 0; i < passwordLength; ++i) {
        if (password[i] < 32 || password[i] > 126) return false;
    }
    out = {};
    memcpy(out.ssid, ssid, ssidLength);
    memcpy(out.password, password, passwordLength);
    return true;
}

inline bool decodeNetwork(const uint8_t *p, size_t n, Network &out) {
    if (n < 3 || p[0] != 1 || p[1] > n - 2) return false;
    const size_t ssidLength = p[1];
    return makeNetwork(p + 2, ssidLength, p + 2 + ssidLength, n - 2 - ssidLength, out);
}
}
