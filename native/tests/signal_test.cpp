#include "signal.hpp"
#include <cassert>
#include <iostream>
#include <string>
using namespace ad::wire;

static void rejects(auto callback) {
    try {
        callback();
        assert(false && "message should have failed");
    } catch (const Invalid &) {
    }
}
int main() {
    // Wire tags from proto/ankidesk/signal/v1/signal.proto. Binary examples are
    // deliberately not built with the encoder under test.
    const std::string nonce(32, '\0');
    assert(challenge(std::string("\x0a\x22\x0a\x20") + nonce) == nonce);
    assert(interval("\x12\x02\x08\x0f") == 15);
    assert(ping(150) == "\x12\x03\x08\x96\x01");
    const std::string sig(64, '\0');
    assert(hello("a", "b", sig) == std::string("\x0a\x48\x0a\x01"
                                               "a"
                                               "\x12\x01"
                                               "b"
                                               "\x1a\x40") +
                                       sig);
    assert(decline("a") == "\x22\x05\x0a\x01"
                           "a"
                           "\x18\x03");
    rejects([] { challenge("\x0a\x01\x80"); });
    rejects([] { interval("\x12\x02\x08\x00"); });
    rejects([] { interval("\x12\x02\x08\x0f\x12\x02\x08\x10"); });
    rejects([] { interval("\x12\x06\x08\xff\xff\xff\xff\x0f"); });
    rejects([] { challenge(data(1, data(1, "abc"))); });
    rejects([] { single(std::string(10, '\xff'), 2); });
    rejects([] { single("\x0a\x7f", 2); });
    rejects([] { single(std::string(limit + 1, 'x'), 2); });
    rejects([] { single("\x0f", 2); });
    rejects([] { single("\x09\x0a", 1); });
    rejects([] { single("\x0d\x01", 5); });
    rejects([] { hello("token", "device", "invalid"); });
    for (const auto value : {uint64_t(0), uint64_t(127), uint64_t(128), uint64_t(129), UINT64_MAX})
        assert(single(number(1, value), 0).value == value);
    std::cout << "signal encode/decode, malformed input and bounds passed\n";
}
