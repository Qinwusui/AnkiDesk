#define AD_VECTOR_TEST
#include "../session/cpace.hpp"
#include <nlohmann/json.hpp>
#include <cassert>
#include <fstream>
#include <iostream>
using namespace ad::auth;
static Bytes unhex(const std::string &s) {
    Bytes b(s.size() / 2);
    size_t n = 0;
    assert(sodium_hex2bin(b.data(), b.size(), s.data(), s.size(), nullptr, &n, nullptr) == 0 &&
           n == b.size());
    return b;
}
static void rejects(auto f) {
    try {
        f();
        assert(false);
    } catch (const Invalid &) {
    }
}
int main(int argc, char **argv) {
    assert((argc == 2 || argc == 3) && sodium_init() >= 0);
    if (argc == 3) {
        auto vectors = nlohmann::json::parse(std::cin);
        assert(vectors.size() == 70);
        std::string first = "aa", second = "bb";
        for (int i = 0; i < 31; i++) {
            first += ":18";
            second += ":24";
        }
        Binding binding(Binding::Purpose::file, "e09c3386-eb60-44dd-aa17-fad875207c5b",
                        "20d579a4-0eca-406f-981a-720f60bf046b", "7c137a8f-1f92-4674-9495-bc870b80fe47", first,
                        second);
        for (auto &v : vectors) {
            Exchange local(unhex(v.at("Prs")), binding.ci, view(binding.session), unhex(v.at("Scalar")));
            Key key, send, receive;
            local.finish(key, Role::initiator, unhex(v.at("Share")));
            confirmation(send, Role::initiator, key, binding.ci);
            confirmation(receive, Role::responder, key, binding.ci);
            assert(equal(send.data, unhex(v.at("Send"))) && equal(receive.data, unhex(v.at("Receive"))));
        }
        std::cout << "PASS 70 independent Go/C++ CPace exchanges and bidirectional proofs\n";
    }
    std::ifstream f(argv[1]);
    auto obj = nlohmann::json::parse(f);
    auto get = [&](const char *name) { return unhex(obj.at(name).get<std::string>()); };
    auto prs = get("prs"), ci = get("ci"), sid = get("sid");
    Exchange a(prs, ci, sid, get("scalar_a")), b(prs, ci, sid, get("scalar_b"));
    assert(equal(a.share(), get("share_a")) && equal(b.share(), get("share_b")));
    Key left, right;
    a.finish(left, Role::initiator, b.share(), get("ad_a"), get("ad_b"));
    b.finish(right, Role::responder, a.share(), get("ad_b"), get("ad_a"));
    assert(equal(left.data, right.data) && equal(left.data, get("isk_ir")));
    rejects([&] { a.finish(left, Role::initiator, b.share()); });
    for (auto &bad : obj.at("invalid_shares"))
        rejects([&] {
            Exchange x(prs, ci, sid);
            x.finish(left, Role::initiator, unhex(bad.get<std::string>()));
        });
    rejects([&] {
        Exchange x(prs, ci, sid);
        x.finish(left, Role::initiator, x.share());
    });
    const std::string id = "10000000-0000-4000-8000-000000000001", c = "20000000-0000-4000-8000-000000000002",
                      h = "30000000-0000-4000-8000-000000000003";
    std::string one = "AA", two = "Bb";
    for (int i = 1; i < 32; i++) {
        one += ":12";
        two += ":34";
    }
    auto sdp =
        "v=0\r\na=fingerprint:sha-256 " + one + "\r\nm=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n";
    assert(dataFingerprint(sdp) == fingerprint(one));
    rejects([&] { dataFingerprint(sdp + "m=video 9 UDP\r\n"); });
    rejects([&] { dataFingerprint(sdp + "a=fingerprint:sha-256 " + two + "\n"); });
    rejects([&] { fingerprint("x" + one.substr(1)); });
    using P = Binding::Purpose;
    Binding good(P::file, id, c, h, one, two);
    auto check = [&](const Binding &other, View key, bool match) {
        Exchange first(prs, good.ci, view(good.session)), second(key, other.ci, view(other.session));
        Key k1, k2, m1, m2;
        first.finish(k1, Role::initiator, second.share());
        second.finish(k2, Role::responder, first.share());
        confirmation(m1, Role::initiator, k1, good.ci);
        confirmation(m2, Role::initiator, k2, other.ci);
        assert(equal(m1.data, m2.data) == match);
        confirmation(m2, Role::responder, k2, other.ci);
        assert(!equal(m1.data, m2.data));
    };
    check(good, prs, true);
    check(good, view("different"), false);
    check(Binding(P::file, id, h, c, one, two), prs, false);
    check(Binding(P::file, id, c, h, two, one), prs, false);
    check(Binding(P::file, h, c, id, one, two), prs, false);
    check(Binding(P::desktop, id, c, h, one, two), prs, false);
    std::cout
        << "PASS CPace vector, low-order shares, role, scope, credential, device order and DTLS binding\n";
}
