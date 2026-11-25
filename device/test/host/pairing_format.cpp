#include "../../src/pairing_format.h"
#include <cassert>
#include <cstring>

int main() {
    const uint8_t id[6] = {0, 0x12, 0x30, 0xab, 0xcd, 0xef};
    uint8_t proof[16] = {0xff};
    const auto first = tomato::label(id, proof);
    assert(strcmp(first.name, "Tomato-001230ABCDEF") == 0);
    assert(strcmp(first.qr, "tomato:v1:Tomato-001230ABCDEF:FF000000000000000000000000000000") == 0);
    proof[15] = 1;
    const auto reboot = tomato::label(id, proof);
    assert(strcmp(first.name, reboot.name) == 0);
    assert(strcmp(first.qr, reboot.qr) != 0);
    const uint8_t other[6] = {0, 0x12, 0x30, 0xab, 0xcd, 0xee};
    assert(strcmp(first.name, tomato::label(other, proof).name) != 0);
}
