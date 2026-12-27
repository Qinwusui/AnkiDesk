#include "../agent/continuity.hpp"
#include <cassert>
#include <iostream>
using namespace ad;
static void reject(auto run) {
    try {
        run();
        assert(false);
    } catch (const wire::Invalid &) {
    }
}
int main() {
    assert(sodium_init() >= 0);
    std::string id = "12345678-1111-4000-9000-123456789abc", other = "12345678-1111-4000-9000-123456789abd";
    LeaseProof key;
    Claims claims;
    reject([&] { claims.add(id, key); });
    reject([&] { key.read(wire::data(5, std::string(32, '\0'))); });
    reject([&] { key.read(wire::data(5, "bad")); });
    auto proof = wire::data(5, std::string(32, 'p'));
    reject([&] { key.read(proof + proof); });
    key.read(proof);
    claims.add(id, key);
    reject([&] { claims.add(id, key); });
    auto fields = wire::single(claims.fields, 2, 5).bytes;
    assert(wire::single(fields, 2, 1).bytes == id &&
           wire::single(fields, 2, 2).bytes == std::string(32, 'p'));
    auto ack = [](const std::string &body) { return wire::data(2, wire::number(1, 15) + body); };
    assert(claims.accepted(ack("")).empty());
    assert(claims.accepted(ack(wire::data(2, id))).contains(id));
    reject([&] { claims.accepted(ack(wire::data(2, other))); });
    reject([&] { claims.accepted(ack(wire::data(2, id) + wire::data(2, id))); });
    Claims many;
    std::string response;
    for (unsigned i = 0; i < 16; ++i) {
        auto next = id.substr(0, 35) + "0123456789abcdef"[i];
        many.add(next, key);
        response += wire::data(2, next);
    }
    assert(many.fields.size() == 16 * 74 && many.accepted(ack(response)).size() == 16);
    key.read(wire::data(1, other));
    assert(!key.present());
    std::cout
        << "PASS explicit per-side proof and retained session validation, duplicate/stale fields rejected\n";
}
