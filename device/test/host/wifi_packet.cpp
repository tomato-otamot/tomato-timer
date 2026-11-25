#include "../../src/wifi_packet.h"
#include <cassert>
#include <vector>

int main() {
    tomato::Network result{};
    // A two-byte UTF-8 SSID, a password that starts with a space.
    std::vector<uint8_t> packet{1,2,0xc3,0xa9,' ','1','2','3','4','5','6','7'};
    assert(tomato::decodeNetwork(packet.data(), packet.size(), result));
    assert(strcmp(result.ssid,"\xc3\xa9")==0 && strcmp(result.password," 1234567")==0);
    for (size_t n=0; n<packet.size(); ++n) assert(!tomato::decodeNetwork(packet.data(), n, result));
    packet.assign(2+32+63, 'a');
    packet[0]=1; packet[1]=32;
    assert(tomato::decodeNetwork(packet.data(), packet.size(), result));
    assert(strlen(result.ssid)==32 && strlen(result.password)==63);
    packet.push_back('a');
    assert(!tomato::decodeNetwork(packet.data(), packet.size(), result));
    packet.pop_back();
    packet[2]=0;
    assert(!tomato::decodeNetwork(packet.data(), packet.size(), result));
    packet[2]='x'; packet.back()='\n';
    assert(!tomato::decodeNetwork(packet.data(), packet.size(), result));
}
