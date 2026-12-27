#include "../agent/access_policy.hpp"
#include "../session/control.hpp"
#include <cassert>
#include <iostream>
using namespace std::chrono_literals;
namespace a = ad::auth;
namespace w = ad::wire;
namespace c = ad::control;
static void denied(auto fn) {
    try {
        fn();
        assert(false);
    } catch (const a::Invalid &) {
    } catch (const w::Invalid &) {
    }
}
int main() {
    assert(sodium_init() >= 0);
    ad::DesktopAccess access;
    const auto now = ad::DesktopAccess::Clock::time_point{} + 1h;
    assert(!access.force && access.control && !access.permanent.present());
    assert(!ad::AccessSecret::valid(std::string(8, ' '), true));
    assert(!ad::AccessSecret::valid("12345", true));
    assert(ad::AccessSecret::valid("123456", true));
    assert(!ad::AccessSecret::valid(std::string(513, 'x')));
    assert(!ad::AccessSecret::valid(std::string(18, '\0')));
    access.configure("原生-🔑1", true);
    assert(access.force && access.control && access.permanent.present());
    for (int i = 0; i < 9; i++) {
        access.charge(now);
        const auto wait = i < 2 ? 0 : (5 << (i - 2));
        assert(!access.locked(now + std::chrono::seconds(wait)));
        if (wait)
            assert(access.locked(now + std::chrono::seconds(wait) - 1ms));
    }
    access.passed();
    assert(!access.locked(now));
    const std::string sid = "10101010-0000-4000-8000-000000000001",
                      viewer = "20101010-0000-4000-8000-000000000002",
                      host = "30101010-0000-4000-8000-000000000003";
    std::string l = "01", r = "02";
    for (unsigned i = 1; i < 32; i++) {
        l += ":31";
        r += ":32";
    }
    a::Binding binding(a::Binding::Purpose::desktop, sid, viewer, host, l, r);
    auto value = access.permanent.get();
    c::Handshake one(a::Role::initiator, binding, value, 0),
        two(a::Role::responder, binding, value, 0);
    auto hello = one.clientHello(true);
    assert(c::credentialKind(hello) == 0);
    assert(hello.find(c::raw(value)) == hello.npos);
    auto response = two.serverHello(hello);
    auto finish = one.clientProof(response);
    two.verifyClient(finish);
    assert(two.verified() && two.pulseSupported() && !one.verified());
    assert(one.verifyServer(two.viewGrant(1920, 1080, true)) && one.pulseSupported());
    for (auto field : {w::number(3, 2), w::number(3, 3), w::data(4, sid), w::data(3, "0"),
                       w::number(3, 0) + w::number(3, 1)}) {
        c::Handshake invalid(a::Role::responder, binding, value, 0);
        denied([&] { invalid.serverHello(w::data(1, std::string(c::body(hello, 1)) + field)); });
        assert(!invalid.verified());
    }
    c::Handshake wrong(a::Role::initiator, binding, a::view("wrong phrase"), 0);
    c::Handshake expected(a::Role::responder, binding, value, 0);
    auto msg = wrong.clientHello();
    denied([&] { wrong.clientProof(expected.serverHello(msg)); });
    assert(!wrong.verified() && !expected.verified());
    denied([&] { two.verifyClient(finish); });
    access.configure("", true);
    assert(!access.force && !access.permanent.present());
    std::cout << "PASS simplified password policy (min 6 chars), CPace proofs, replay, cooldown and clearing\n";
}
