#pragma once
#include <cstdio>
#include <cstdint>
#include <cstddef>

namespace tomato {
constexpr char serviceUuid[] = "809af100-851c-4f02-973b-cdcaf0000001";

template<size_t N>
void hex(const uint8_t (&bytes)[N], char (&out)[2*N+1]) {
    constexpr char digits[] = "0123456789ABCDEF";
    for (size_t i = 0; i < N; ++i) {
        out[2*i] = digits[bytes[i] >> 4];
        out[2*i+1] = digits[bytes[i] & 15];
    }
    out[2*N] = '\0';
}

struct PairingLabel {
    char name[20]; // Tomato- + 12 hex digits
    char qr[80];
};

inline PairingLabel label(const uint8_t (&id)[6], const uint8_t (&proof)[16]) {
    char suffix[13], password[33];
    hex(id, suffix);
    hex(proof, password);
    PairingLabel result{};
    snprintf(result.name, sizeof(result.name), "Tomato-%s", suffix);
    snprintf(result.qr, sizeof(result.qr), "tomato:v1:%s:%s", result.name, password);
    return result;
}
}
