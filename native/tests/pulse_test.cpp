#include "../session/pulse.hpp"
#include <cassert>
#include <iostream>
using namespace std::chrono_literals;
namespace c = ad::control;
namespace w = ad::wire;
int main() {
    assert(sodium_init() >= 0);
    c::Pulse host, viewer;
    auto now = std::chrono::steady_clock::time_point{} + 100s;
    host.start(true, true, now);
    viewer.start(true, false, now);
    std::string request, reply, stale;
    auto send = [&](auto msg) { request = msg; };
    auto respond = [&](auto msg) { reply = msg; };
    auto noop = [] {};
    auto test = [&] { return host.tick(now, false, send); };
    assert(test());
    viewer.read(c::body(request, 11), now, respond, noop);
    host.read(c::body(reply, 11), now + 17ms, send, noop);
    assert(host.rttMs() == 17);
    now += 17ms;
    stale = reply;
    auto old = viewer.wrap("test");
    assert(host.unwrap(old) == "test");
    now += 3s;
    assert(test() && host.suspended() && host.unwrap(old).empty());
    host.read(c::body(stale, 11), now, send, noop);
    assert(host.suspended());
    bool reset = false;
    viewer.read(c::body(request, 11), now, respond, [&] { reset = true; });
    assert(reset);
    host.read(c::body(reply, 11), now, send, noop);
    assert(!host.suspended() && host.unwrap(old).empty());
    // Each side has to prove its own round trip, including when the peer's
    // challenge was delivered before tick() after sleeping for three seconds.
    assert(viewer.suspended() && viewer.wrap("test").empty());
    assert(viewer.tick(now, false, send));
    host.read(c::body(request, 11), now, respond, noop);
    viewer.read(c::body(reply, 11), now, send, noop);
    assert(!viewer.suspended());
    auto fresh = viewer.wrap("test");
    assert(host.unwrap(fresh) == "test");
    host.rotateInput();
    assert(!host.epochConfirmed() && host.unwrap(fresh).empty());
    host.read(c::body(reply, 11), now, send, noop);
    assert(!host.epochConfirmed());
    now += 100ms;
    assert(test());
    reset = false;
    viewer.read(c::body(request, 11), now, respond, [&] { reset = true; });
    assert(reset && host.unwrap(viewer.wrap("next")) == "next");
    assert(!host.epochConfirmed());
    host.read(c::body(reply, 11), now, send, noop);
    assert(host.epochConfirmed());
    try {
        viewer.rotateInput();
        assert(false);
    } catch (const ad::auth::Invalid &) {
    }
    now += 1s;
    assert(host.tick(now, true, send) && host.suspended());
    now += 13999ms;
    assert(test() && host.suspended());
    viewer.read(c::body(request, 11), now, respond, noop);
    now += 1ms;
    host.read(c::body(reply, 11), now, send, noop);
    assert(!test() && host.expired());
    c::Pulse unsupported;
    unsupported.start(false, true, now);
    assert(!unsupported.tick(now, true, send));
    std::cout << "PASS 15-second data deadline, stale response, input epoch, no permission escalation\n";
}
