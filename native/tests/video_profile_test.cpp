#include "../session/control.hpp"
#include "../session/demand.hpp"
#include "../session/video_profile.hpp"
#include "../session/codec_description.hpp"
#include "../session/video_metrics.hpp"
#include <cassert>
#include <iostream>
using namespace std::chrono_literals;
namespace c = ad::control;
namespace w = ad::wire;
namespace a = ad::auth;
static void denied(auto action) {
    try {
        action();
        assert(false);
    } catch (const a::Invalid &) {
    } catch (const w::Invalid &) {
    }
}
int main() {
    assert(sodium_init() >= 0);
    auto now = ad::videoStats::Clock::time_point{} + 60s;
    ad::videoStats::Meter meter;
    ad::videoStats::Counters current{0, 0, 3840, 2160, "H264", "VideoToolbox", 4};
    assert(!meter.update(now, current));
    current.frames = 60;
    current.bytes = 500000;
    assert(!meter.update(now + 500ms, current));
    auto result = meter.update(now + 1s, current);
    assert(result && result->tenths == 600 && result->kbps == 4000);
    current.frames = 5;
    assert(!meter.update(now + 2s, current));
    assert(!meter.update(now + 8s, current));
    current.frames = 30;
    current.bytes += 125000;
    result = meter.update(now + 9s, current);
    assert(result && result->tenths == 250 && result->kbps == 1000);
    meter.reset();
    assert(!meter.update(now + 10s, current));
    auto defaults = c::VideoProfile::parse("");
    assert(defaults.width() == 1920 && defaults.fps == 30);
    for (unsigned height : {720, 1080, 1440, 2160})
        for (unsigned fps : {15, 24, 30, 60}) {
            c::VideoProfile v{height, fps};
            auto raw = v.encode();
            auto next = c::VideoProfile::parse(raw);
            assert(next.height == height && next.fps == fps);
            auto [x, y] = next.fit(7680, 4320);
            assert(x == next.width() && y == height);
            assert(next.fit(639, 481) == std::make_pair(638u, 480u));
            denied([&] { c::VideoProfile::parse(raw + w::number(3, fps)); });
            c::VideoDemand demand;
            demand.start(fps);
            assert(demand.rate(true, false) == fps && demand.rate(false, true) == 1);
            assert(demand.update(true, false, false, now,
                                 [&](auto out) { assert(c::readDemand(c::body(out, 10)) == 10); }));
            assert(demand.update(true, true, false, now + 1s,
                                 [&](auto out) { assert(c::readDemand(c::body(out, 10)) == fps); }));
        }
    denied([] { c::VideoProfile{4320, 120}.encode(); });
    {
        c::VideoProfile autoProf = c::VideoProfile::preset(c::VideoProfile::smart);
        autoProf.autoDisplays = true;
        auto encoded = autoProf.encode();
        auto parsed = c::VideoProfile::parse(encoded);
        assert(parsed.autoDisplays && parsed.height == 2160 && parsed.fps == 60 &&
               parsed.mode == c::VideoProfile::smart && parsed.displays == 1);
        c::VideoProfile invalidAuto{1080, 30, 0, 2, 0, 1, false, true};
        assert(!invalidAuto.valid());
        auto ansDesk = c::VideoProfile::autoDisplayAnswer(2, 2);
        assert(c::VideoProfile::parseDisplayAnswer(ansDesk) == std::make_pair(2u, 2u));
        auto ansMobile = c::VideoProfile::autoDisplayAnswer(3, 0);
        assert(c::VideoProfile::parseDisplayAnswer(ansMobile) == std::make_pair(3u, 0u));
        denied([&] { c::VideoProfile::autoDisplayAnswer(1, 0); });
        denied([&] { c::VideoProfile::autoDisplayAnswer(2, 5); });
    }
    std::string l = "01", r = "02";
    for (int i = 1; i < 32; i++) {
        l += ":31";
        r += ":32";
    }
    a::Binding binding(a::Binding::Purpose::desktop, "10101010-0000-4000-8000-000000000001",
                       "20101010-0000-4000-8000-000000000002", "30101010-0000-4000-8000-000000000003", l, r);
    namespace v = c::video;
    const auto avc = v::bit(v::avc), hevc = v::bit(v::hevc), vp8 = v::bit(v::vp8);
    const v::Capabilities full{v::all, avc | hevc};
    assert(v::select({full}, full) == v::avc);
    assert(v::select({full}, {v::all, hevc}) == v::hevc);
    assert(v::select({full, v::av1}, full) == v::av1);
    assert(v::select({full, v::hevc}, full.restricted(true)) == v::vp8);
    assert(v::select({full.restricted(true), v::automatic, true}, full) == v::vp8);
    denied([&] { v::select({{avc, 0}}, {vp8, 0}); });
    denied([&] { v::Request{full, v::avc, true}.pack(); });
    denied([&] { v::Request::unpack(0); });
    denied([&] { v::Request::unpack(4096); });
    denied([&] { v::Capabilities::unpack(0x21); });
    denied([&] { v::readAnswer(v::answer(full) + w::number(2, 1)); });
    const auto request = v::Request{full, v::hevc}.pack();
    denied([&] { c::VideoProfile{1080, 30, 0, 2, request}.encode(); });
    auto spec = c::VideoProfile{1080, 30, 0, 1, request}.encode();
    denied([&] { c::VideoProfile::parse(spec + w::number(6, request)); });
    assert(c::VideoProfile::parse(spec).codecs == request);
    const std::string stream =
        "m=video 9 UDP/TLS/RTP/SAVPF 96 97\r\na=sendonly\r\na=rtpmap:96 H264/90000\r\n";
    auto accepted = stream + "a=rtpmap:97 rtx/90000\r\n";
    v::validateDescription(accepted, v::avc, true);
    v::validateDescription("m=video 9 UDP/TLS/RTP/SAVPF 103\na=recvonly\na=rtpmap:103 H265/90000\n", v::hevc,
                           false);
    denied([&] { v::validateDescription(stream, v::avc, true); });
    denied([&] { v::validateDescription(accepted, v::avc, false); });
    denied([&] { v::validateDescription(accepted, v::hevc, true); });
    for (auto extra : {"a=rtpmap:97 AV1/90000\r\n", "a=rtpmap:97 VP8/90000\n", "a=rtpmap:97 H264/8000\n",
                       "a=rtpmap:96 H264/90000\n", "a=rtpmap:128 H264/90000\n"})
        denied([&] { v::validateDescription(stream + extra, v::avc, true); });
    denied([&] { v::validateDescription(accepted + "a=sendrecv\n", v::avc, true); });
    denied([&] { v::validateDescription(accepted + accepted, v::avc, true); });
    denied([&] {
        v::validateDescription("m=video 0 UDP/TLS/RTP/SAVPF 96\na=sendonly\na=rtpmap:96 H264/90000\n", v::avc,
                               true);
    });
    for (unsigned mask = 1; mask <= v::all; ++mask)
        for (unsigned peer = 1; peer <= v::all; ++peer) {
            if (!(mask & peer))
                continue;
            for (unsigned prefer = 0; prefer <= 4; ++prefer) {
                v::Request offer{{mask, mask & avc}, prefer};
                v::Capabilities supply{peer, peer & hevc};
                auto actual = v::select(v::Request::unpack(offer.pack()), v::readAnswer(v::answer(supply)));
                assert(mask & peer & v::bit(actual));
                if (mask & peer & v::bit(prefer))
                    assert(actual == prefer);
            }
        }
    // Per-screen policy and response must be bound independently, including
    // a valid-looking downgrade to fixed quality or a different screen count.
    for (int tamper : {0, 1, 2, 3}) {
        a::Secret<32> k1, k2;
        randombytes_buf(k1.data.data(), 32);
        k2.data = k1.data;
        c::Handshake viewer(a::Role::initiator, binding, k1), host(a::Role::responder, binding, k2);
        c::VideoProfile initial{1080, 30, 0, 3, 0, 2}, changed{1080, 30, 0, 3, 0, 1};
        auto offered = initial.encode(), answer = initial.displayAnswer();
        auto hello = viewer.clientHello(true, offered);
        if (tamper == 1)
            hello.replace(hello.find(offered), offered.size(), changed.encode());
        auto response = host.serverHello(hello, answer);
        if (tamper == 2 || tamper == 3) {
            if (tamper == 3) {
                changed.displays = 2;
                changed.displayPolicy = 2;
            }
            response.replace(response.find(answer), answer.size(), changed.displayAnswer());
        }
        if (tamper) {
            denied([&] { viewer.clientProof(response); });
            assert(!host.verified());
        } else {
            host.verifyClient(viewer.clientProof(response));
            assert(host.verified());
        }
    }
    std::cout << "PASS display count and per-track policy CPace binding in both directions\n";
    // Both independently reported capability masks, not only the initiator's
    // preference, are covered by CPace. A valid-looking downgrade also fails.
    for (int tamper : {0, 1, 2}) {
        a::Secret<32> k1, k2;
        randombytes_buf(k1.data.data(), 32);
        k2.data = k1.data;
        c::Handshake viewer(a::Role::initiator, binding, k1), host(a::Role::responder, binding, k2);
        auto hello = viewer.clientHello(true, spec);
        if (tamper == 1) {
            auto replaced = c::VideoProfile{1080, 30, 0, 1, v::Request{full, v::avc}.pack()}.encode();
            assert(replaced.size() == spec.size());
            hello.replace(hello.find(spec), spec.size(), replaced);
        }
        auto response = v::answer(full);
        auto reply = host.serverHello(hello, response);
        if (tamper == 2) {
            auto replaced = v::answer({v::all, avc});
            assert(replaced.size() == response.size());
            reply.replace(reply.find(response), response.size(), replaced);
        }
        if (tamper) {
            denied([&] { viewer.clientProof(reply); });
            assert(!host.verified());
        } else {
            auto mac = viewer.clientProof(reply);
            host.verifyClient(mac);
            assert(host.verified());
        }
    }
    std::cout << "PASS directional codec intersection, fallback, software limits and both CPace capability "
                 "downgrade checks\n";
    for (bool altered : {true, false}) {
        a::Secret<32> k1, k2;
        randombytes_buf(k1.data.data(), 32);
        k2.data = k1.data;
        c::Handshake viewer(a::Role::initiator, binding, k1), host(a::Role::responder, binding, k2);
        auto request = c::VideoProfile{2160, 60}.encode();
        auto hello = viewer.clientHello(true, request);
        if (altered) {
            auto pos = hello.find(request);
            assert(pos != hello.npos);
            hello[pos + request.size() - 1] = 30;
        }
        auto response = host.serverHello(hello);
        if (altered) {
            denied([&] { viewer.clientProof(response); });
            assert(!host.verified());
        } else {
            host.verifyClient(viewer.clientProof(response));
            assert(host.verified());
        }
    }
    {
        a::Secret<32> k1, k2;
        randombytes_buf(k1.data.data(), 32);
        k2.data = k1.data;
        c::Handshake viewer(a::Role::initiator, binding, k1), host(a::Role::responder, binding, k2);
        auto limits = c::VideoProfile{1080, 30, 0, 2}.encode();
        auto hello = viewer.clientHello(true, limits);
        auto offset = hello.find(limits);
        assert(offset != hello.npos);
        hello[offset + limits.size() - 1] = 3;
        auto reply = host.serverHello(hello);
        denied([&] { viewer.clientProof(reply); });
        assert(!host.verified() && !viewer.verified());
    }
    std::cout << "PASS 16 bounded profiles, no upscale, CPace policy tampering, dynamic demand, measured "
                 "rates and counter discontinuities\n";
}
