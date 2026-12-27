#include "../agent/inbox_policy.hpp"
#include <cassert>
#include <iostream>
using Policy = ad::InboxPolicy;
using Decision = Policy::Decision;
using ad::sessionSignal::newId;
using Json = nlohmann::json;
static void reject(auto fn) {
    try {
        fn();
        assert(false);
    } catch (const ad::auth::Invalid &) {
    }
}
int main() {
    assert(sodium_init() >= 0);
    Policy policy;
    auto owner = newId(), user = newId(), peer = newId(), other = newId();
    auto first = Policy::Batch{newId(), std::string(64, 'a'), Policy::gib * 9};
    auto small = Policy::Batch{newId(), std::string(64, 'b'), Policy::gib};
    auto mismatched = first;
    mismatched.manifest[0] = 'b';
    assert(policy.decide(peer, first, 100) == Decision::manual);
    reject([&] { policy.allow(peer, "/tmp", "3:1", 0, 100); });
    reject([&] { policy.allow(peer, "/tmp", "", Policy::gib, 100); });
    policy.allow(peer, "/private/fixtures/授权目录", "5:2:1:0", 10 * Policy::gib, 100);
    auto ticket = policy.find(peer)->token;
    assert(policy.summary(100).dump().find("/private/") == std::string::npos);
    assert(policy.decide(other, small, 100) == Decision::manual);
    assert(!policy.reserve(peer, newId(), first, 100));
    assert(policy.reserve(peer, ticket, first, 100) && policy.find(peer)->used == 9 * Policy::gib);
    assert(policy.decide(peer, mismatched, 100) == Decision::manual);
    auto saved = Json::from_cbor(Json::to_cbor(policy.encode(user, owner)));
    Policy reopened;
    reject([&] { reopened.restore(saved, user, other); });
    reject([&] { reopened.restore(saved, other, owner); });
    auto tampered = saved;
    tampered[0]["used"] = UINT64_MAX;
    reject([&] { reopened.restore(tampered, user, owner); });
    reopened.restore(saved, user, owner);
    assert(reopened.decide(peer, first, 100) == Decision::resume);
    assert(reopened.reserve(peer, ticket, first, 100) && reopened.find(peer)->used == 9 * Policy::gib);
    assert(!reopened.settle(peer, mismatched) && reopened.settle(peer, first));
    assert(reopened.decide(peer, first, 100) == Decision::limit);
    assert(reopened.reserve(peer, ticket, small, 100) && reopened.find(peer)->used == 10 * Policy::gib);
    assert(reopened.reserve(peer, ticket, small, 101) && reopened.find(peer)->used == 0);
    assert(reopened.decide(peer, small, 100) == Decision::manual);
    assert(reopened.settle(peer, small) && reopened.reserve(peer, ticket, first, 101));
    reopened.allow(peer, "/other", "7:2", Policy::gib, 101);
    assert(reopened.decide(peer, small, 101) == Decision::limit && !reopened.revoke(peer, ticket));
    assert(reopened.revoke(peer, reopened.find(peer)->token) && !reopened.find(peer));
    assert(reopened.decide(peer, small, 102) == Decision::manual);
    std::cout << "PASS file-only grants, sealed profile roundtrip, peer/owner binding, UTC rollover, resume, "
                 "replay and revocation\n";
}
