#include "../agent/description_binding.hpp"
#include <cassert>
#include <iostream>
using namespace ad;
using namespace ad::description;
static void reject(auto fn) {
    try {
        fn();
        assert(false);
    } catch (const auth::Invalid &) {
    }
}
int main() {
    assert(sodium_init() >= 0);
    const std::string user = "00000000-0000-4000-8000-000000000001", a = "00000000-0000-4000-8000-000000000002",
                      b = "00000000-0000-4000-8000-000000000003", sid = "00000000-0000-4000-8000-000000000004";
    auth::Secret<32> key, wrong;
    randombytes_buf(key.data.data(), key.data.size());
    randombytes_buf(wrong.data.data(), wrong.data.size());
    std::string fp = "FA";
    for (int i = 1; i < 32; ++i)
        fp += ":BC";
    auto raw = "v=0\r\na=fingerprint:sha-256 " + fp + "\r\nm=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n";
    Binding context(key, user, a, b, sid);
    auto seal = [&](const std::string &s) { return context.seal(Direction::offer, s); };
    auto open = [&](const std::string &s) { return context.open(Direction::offer, s); };
    const auto offer = seal(raw);
    assert(open(offer) == raw && offer != raw && open(seal(raw + "a=mid:0\n")) == raw + "a=mid:0\n");
    const auto answer = context.seal(Direction::answer, raw);
    assert(answer != offer && context.open(Direction::answer, answer) == raw);
    reject([&] { open(answer); });
    reject([&] { open(raw); });
    reject([&] { open(offer.substr(0, offer.size()-1)); });
    reject([&] { open(offer + offer.substr(raw.size())); });
    reject([&] { open(offer + "a=extra\r\n"); });
    reject([&] { open(std::string(offer).replace(raw.find("FA"), 2, "FB")); });
    reject([&] { open(std::string(offer).insert(raw.size(), "a=mid:0\r\n")); });
    reject([&] { seal(offer); });
    reject([&] { seal(raw + std::string(65536, 'x')); });
    reject([&] { Binding(wrong, user, a, b, sid).open(Direction::offer, offer); });
    reject([&] { Binding(key, b, a, b, sid).open(Direction::offer, offer); });
    reject([&] { Binding(key, user, b, a, sid).open(Direction::offer, offer); });
    reject([&] { Binding(key, user, a, b, user).open(Direction::offer, offer); });
    reject([&] { Binding(key, user, a, a, sid); });
    key.clear();
    reject([&] { seal(raw); });
    std::cout << "PASS account offer and answer binding, direction, identity, replay scope, mutation and bounds\n";
}
