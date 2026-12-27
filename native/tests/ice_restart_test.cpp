#include "../session/ice_restart.hpp"
#include "../session/ice_path.hpp"
#include "../session/pulse.hpp"
#include "../session/video_profile.hpp"
#include <cassert>
#include <iostream>
using namespace std::chrono_literals;
namespace a = ad::auth;
namespace c = ad::control;
namespace w = ad::wire;
using Clock = std::chrono::steady_clock;
static void reject(auto action) {
    try {
        action();
        assert(false);
    } catch (const a::Invalid &) {
    } catch (const w::Invalid &) {
    }
}
static void restartPulse() {
    auto now = Clock::time_point{} + 100s;
    std::string request, answer;
    auto send = [&](auto frame) { request = frame; };
    auto reply = [&](auto frame) { answer = frame; };
    auto none = [] {};
    c::Pulse host, viewer;
    host.start(true, true, now);
    viewer.start(true, false, now);
    reject([&] { host.beginRestart(now); });
    assert(host.tick(now, false, send));
    viewer.read(c::body(request, 11), now, reply, none);
    auto original = viewer.wrap("key");
    now += 4s;
    // OS sleep: a delayed response arriving before tick must not reopen input.
    host.read(c::body(answer, 11), now, send, none);
    assert(host.suspended() && host.unwrap(original).empty());
    assert(host.tick(now, false, send));
    viewer.read(c::body(request, 11), now, reply, none);
    auto delayed = answer;
    for (auto *p : {&host, &viewer}) {
        assert(p->suspended());
        p->beginRestart(now);
        reject([&] { p->beginRestart(now); });
        assert(p->tick(now + 1s, false, [](auto) { assert(false); }));
        p->finishRestart(now + 2s);
        assert(p->suspended());
    }
    now += 3s;
    assert(host.tick(now, false, send));
    host.read(c::body(delayed, 11), now, send, none);
    assert(host.suspended() && viewer.wrap("click").empty());
    bool reset = false;
    viewer.read(c::body(request, 11), now, reply, [&] { reset = true; });
    host.read(c::body(answer, 11), now, send, none);
    assert(reset && host.epochConfirmed() && host.unwrap(original).empty());
    assert(viewer.tick(now, false, send));
    host.read(c::body(request, 11), now, reply, none);
    viewer.read(c::body(answer, 11), now, send, none);
    assert(host.unwrap(viewer.wrap("new")) == "new");
    now += 4s;
    assert(host.tick(now, false, send));
    host.beginRestart(now);
    reject([&] { host.finishRestart(now + 11s); });
    assert(!host.tick(now + 11s, false, send) && host.expired());
}
static void selectedPath() {
    using Path = c::ice::PathObservation;
    using Route = Path::Route;
    Path sample{"host", "srflx", true, false, false, true, true};
    assert(sample.selected(false, false) == Route::pending);
    assert(sample.selected(false, false, true) == Route::direct);
    assert(sample.selected(false, true, true) == Route::pending);
    assert(sample.selected(true, false) == Route::pending);
    assert(sample.selected(false, true) == Route::pending);
    sample.remote = "relay";
    assert(sample.selected(false, false) == Route::pending);
    sample.currentRemote = true;
    assert(sample.selected(false, false) == Route::relay);
    sample.currentRemote = false;
    sample.currentLocal = true;
    sample.local = "relay";
    sample.remote = "prflx";
    assert(sample.selected(true, false) == Route::relay);
    assert(sample.selected(true, false, true, true) == Route::pending);
    sample.currentRemote = true;
    assert(sample.selected(true, false, false, true) == Route::relay);
    sample.currentRemote = false;
    sample.local = "host";
    assert(sample.selected(false, true) == Route::direct);
    for (auto field : {&Path::currentTransport, &Path::nominated, &Path::succeeded}) {
        auto invalid = sample;
        invalid.*field = false;
        assert(invalid.selected(false, true) == Route::pending);
    }
    sample.local = "unknown";
    assert(sample.selected(false, false) == Route::pending);
}
int main() {
    selectedPath();
    assert(sodium_init() >= 0);
    const std::string sid = "10101010-0000-4000-8000-000000000001",
                      viewer = "20101010-0000-4000-8000-000000000002",
                      host = "30101010-0000-4000-8000-000000000003";
    std::string fp = "00", other = "11";
    for (int i = 1; i < 32; ++i) {
        fp += ":11";
        other += ":22";
    }
    auto sdp = [&](char id) {
        auto ice = "a=ice-ufrag:" + std::string(4, id) + "\r\na=ice-pwd:" + std::string(24, id) + "\r\n";
        return "v=0\r\na=fingerprint:sha-256 " + fp + "\r\na=group:BUNDLE 0 1\r\n"
               "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\na=mid:0\r\n" + ice +
               "m=video 9 UDP/TLS/RTP/SAVPF 96\r\na=mid:1\r\na=msid:screen desktop\r\n"
               "a=sendonly\r\na=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1\r\n" + ice;
    };
    const auto prior = sdp('A'), next = sdp('B');
    auto validate = [&](const auto &value) { c::ice::validate(prior, value, fp, 1, true); };
    validate(next);
    auto explicitData = [](std::string description) {
        description.insert(description.find("a=mid:0"), "a=sendrecv\r\na=max-message-size:65536\r\n");
        return description;
    };
    c::ice::validate(explicitData(prior), explicitData(next), fp, 1, true);
    reject([&] { validate(explicitData(next)); });
    reject([&] { validate(next + "a=sendrecv\r\n"); });
    reject([&] { c::ice::validate(explicitData(prior), next, fp, 1, true); });
    reject([&] { c::ice::validate(explicitData(prior), explicitData(explicitData(next)), fp, 1, true); });
    reject([&] { validate(prior); });
    reject([&] { c::ice::validate(prior, next, fp, 2, true); });
    reject([&] { c::ice::validate(prior, next, fp, 1, false); });
    for (auto field : {"00:11:", "desktop", "mid:1", "sendonly", "H264", "mode=1", "BBBB", "pwd:B",
                       "webrtc-datachannel", "BUNDLE", "SAVPF"}) {
        auto bad = next;
        bad.at(bad.find(field)) = 'x';
        reject([&] { validate(bad); });
    }
    reject([&] { validate(next + "m=audio 9 UDP 0\r\n"); });
    c::VideoProfile profile;
    assert(profile.encode().empty());
    profile.restartIce = true;
    auto option = profile.encode();
    assert(c::VideoProfile::parse(option).restartIce);
    reject([&] { c::VideoProfile::parse(option + w::number(8, 1)); });
    a::Binding binding(a::Binding::Purpose::desktop, sid, viewer, host, fp, other);
    a::Secret<32> left, right;
    randombytes_buf(left.data.data(), left.data.size());
    right.data = left.data;
    c::Handshake client(a::Role::initiator, binding, left), server(a::Role::responder, binding, right);
    c::ice::Restart v, h;
    auto hello = client.clientHello(true, option);
    auto challenge = server.serverHello(hello, w::number(8, 1));
    reject([&] { server.takePathKey(h.envelope.key); });
    reject([&] { client.takePathKey(v.envelope.key); });
    auto proof = client.clientProof(challenge);
    client.takePathKey(v.envelope.key);
    server.verifyClient(proof);
    server.takePathKey(h.envelope.key);
    reject([&] { server.takePathKey(h.envelope.key); });
    assert(a::equal(v.envelope.key.data, h.envelope.key.data));
    auto now = Clock::time_point{} + 100s;
    std::string stale;
    for (int i = 0; i < 2; ++i) {
        v.resetHold(now);
        h.resetHold(now);
        assert(!h.begin(now + 3599ms) && h.begin(now + 3600ms) && !h.begin(now + 4s));
        h.publish(sid, true, next);
        reject([&] { h.publish(sid, true, next); });
        auto offer = std::string(h.pending(now + 4s));
        assert(!offer.empty() && offer.find("screen") == offer.npos && h.pending(now + 4900ms).empty());
        assert(offer == h.pending(now + 5s));
        if (!stale.empty())
            assert(!v.receive(sid, false, stale));
        auto bad = offer;
        bad[bad.size() / 2] = bad[bad.size() / 2] == 'F' ? 'K' : 'F';
        reject([&] { v.receive(sid, false, bad); });
        reject([&] { v.receive(host, false, offer); });
        reject([&] { v.receive(sid, true, offer); });
        reject([&] { v.receive(sid, false, next); });
        reject([&] { v.receive(sid, false, h.envelope.seal(sid, true, 42, next)); });
        assert(v.receive(sid, false, offer) == next && !v.receive(sid, false, offer));
        v.publish(sid, false, "answer");
        auto answer = v.pending(now + 5s);
        assert(h.receive(sid, true, answer) == "answer" && !h.receive(sid, true, answer));
        assert(h.pending(now + 7s).empty());
        now += 12s;
        stale = offer;
    }
    h.envelope.key.clear();
    reject([&] { h.envelope.open(sid, true, stale); });
    restartPulse();
    std::cout << "PASS CPace path exporter, encrypted ICE replay and scope, fixed media, stale input and timeout\n";
}
