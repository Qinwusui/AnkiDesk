#define AD_ENDPOINT_HOST "example.invalid"
#define AD_ENDPOINT_PORT "8443"
#include "../media/turn_tls.hpp"
#include <cassert>
#include <iostream>
using namespace ad::turn;
static void reject(auto f) {
    try {
        f();
        assert(false);
    } catch (const std::runtime_error &) {
    }
}
int main() {
    assert(origin("turns:example.invalid:8443?transport=tcp") == "https://example.invalid:8443");
    for (auto url :
         {"turns:127.0.0.1:8443?transport=tcp", "turns:a@example.invalid:8443?transport=tcp",
          "turns:example.invalid:443?transport=tcp", "turns:example.invalid:8443?transport=udp",
          "turn:example.invalid:8443?transport=tcp", "turns:example.invalid:65536?transport=tcp",
          "turns:example.invalid:8443/a?transport=tcp",
          "turns:example.invalid:8443?transport=tcp#bad"})
        reject([&] { origin(url); });
    Bytes packet = {0, 3, 0, 4, 0x21, 0x12, 0xa4, 0x42};
    packet.resize(24, 0);
    assert(allocate(packet.data(), packet.size()));
    assert(!allocate(packet.data(), packet.size() - 1));
    auto other = packet;
    other[1] = 1;
    assert(!allocate(other.data(), other.size()));
    other[5] = 0;
    reject([&] { length(other.data(), other.size()); });
    other = packet;
    other[3] = 3;
    reject([&] { length(other.data(), other.size()); });
    for (unsigned n : {1, 2, 3, 4, 5, 1100, 16383, 65503}) {
        Bytes channel = {0x40, 0x01, (unsigned char)(n >> 8), (unsigned char)n};
        channel.resize(n + 4, 0x55);
        Bytes wire = packet;
        wire.insert(wire.end(), channel.begin(), channel.end());
        wire.resize(padded(wire.size()));
        wire.insert(wire.end(), packet.begin(), packet.end());
        for (size_t block : {1, 2, 3, 4, 5, 17, 100, 32768, 65536}) {
            Stream s;
            unsigned count = 0;
            for (size_t i = 0; i < wire.size(); i += block)
                s.consume(wire.data() + i, std::min(block, wire.size() - i), [&](auto p, auto size) {
                    assert(Bytes(p, p + size) == (count == 1 ? channel : packet));
                    ++count;
                });
            assert(count == 3);
        }
    }
    std::cout << "PASS TURN/TLS origin allowlist, Allocate gate, fragmented stream, padding and bounds\n";
}
