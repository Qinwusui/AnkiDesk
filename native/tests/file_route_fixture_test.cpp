#define AD_TEST_ORIGIN 1
#include "file_route_fixture.hpp"
#include <cassert>
#include <iostream>

int main() {
    using ad::fixture::loseDirect;
    const std::string origin = "https://192.0.2.123:4567";
    const std::string attributes = "v=0\r\na=ice-ufrag:test\r\na=fingerprint:sha-256 fixture\r\n";
    const std::string first = "a=candidate:11 1 UDP 123 127.0.0.1 31415 typ host\r\n";
    const std::string second = "a=candidate:12 1 udp 124 127.0.0.1 31416 typ srflx\r\n";
    const auto filtered = loseDirect(attributes + first + second, origin, 23456);
    assert(filtered == attributes + "a=candidate:11 1 UDP 123 192.0.2.123 23456 typ host\r\n");
    auto reject = [&](const std::string &sdp, const std::string &endpoint, unsigned port) {
        try {
            loseDirect(sdp, endpoint, port);
            assert(false);
        } catch (const std::runtime_error &) {
        }
    };
    for (const auto &bad : {"http://192.0.2.1:12345", "https://198.51.100.2:12345", "https://192.0.2.0:12345",
                            "https://192.0.2.255:12345", "https://192.0.2.005:12345", "https://example.invalid:443"})
        reject(first, bad, 23123);
    reject(first, origin, 1023);
    reject(first, origin, 65536);
    reject(attributes + second, origin, 23456);
    reject(first + "a=candidate:11 1 UDP 123 127.0.0.1 31415 typ relay\r\n", origin, 23456);
    std::cout << "PASS private file loss fixture: address scope, direct-only, no change to fingerprint or ICE credentials\n";
}
