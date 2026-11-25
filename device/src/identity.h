#pragma once
#include <stdint.h>

// Initialize the board-local P-256 identity. Writes only the public enrollment
// key to USB serial. Requires an active RF entropy source.
bool loadIdentity();
// Wi-Fi/BLE must be active for the hardware RNG. Output: P1363 r||s.
bool signDeviceDigest(const uint8_t (&digest)[32], uint8_t (&signature)[64]);
