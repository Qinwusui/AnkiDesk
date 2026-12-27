#include "../session/codec_recovery.hpp"
#include "../media/codec_health.hpp"
#include <cassert>
#include <iostream>
using namespace std::chrono_literals;
namespace v = ad::control::video;
namespace w = ad::wire;
using R = v::Recovery;
using F = v::RecoveryFrame;
static void deny(auto action) {
    try {
        action();
        assert(false);
    } catch (const ad::auth::Invalid &) {
    } catch (const w::Invalid &) {
    }
}
int main() {
    // Callback health belongs to a codec in a worker, not to its replaceable wrapper.
    ad::media::CodecFailures health;
    auto decode = [&](int result, bool start = false, bool fatal = false) {
        health.observe(v::avc, false, result, start, fatal);
    };
    decode(-1);
    decode(0);
    decode(-1);
    decode(0, true); // successful reinitialization isn't a decoded frame
    decode(-1);
    decode(1); // no output
    assert(!health.take(v::avc));
    decode(-1);
    decode(0);
    assert(health.take(v::avc) && !health.take(v::avc));
    decode(-1, true);
    assert(health.take(v::avc));
    decode(-13, false, true);
    assert(health.take(v::avc));
    health.observe(v::hevc, true, -1, false, false);
    assert(!health.take(v::avc) && health.take(v::hevc));
    health.observe(v::hevc, true, -16, false, true);
    health.observe(v::avc, true, -1, false, false);
    assert(health.take(v::avc) && !health.take(v::vp8) && health.take(v::hevc));
    assert(!health.take(0) && !health.take(5));
    R::Time now{};
    const unsigned pair = v::bit(v::avc) | v::bit(v::vp8) | v::bit(v::hevc);
    R host(true, pair, v::hevc), viewer(false, pair, v::hevc);
    assert(!R(true, v::software, v::vp8).next());
    assert(!R(false, v::bit(v::avc), v::avc).next());
    assert(R(false, v::software, v::av1).next() == v::vp8);
    deny([&] { R(false, v::software, v::avc); });
    for (unsigned desired : {v::avc, v::vp8}) {
        auto request = F::parse(viewer.request(now).encode());
        assert(host.requestedByViewer(request) && request.codec == desired);
        deny([&] { viewer.request(now); });
        deny([&] { viewer.rendered(now); });
        auto offer = F::parse(host.start("test", now).encode());
        assert(!host.requestedByViewer(request));
        deny([&] { host.start("again", now); });
        auto wrong = offer;
        wrong.codec = v::av1;
        deny([&] { viewer.accept(wrong, now); });
        viewer.accept(offer, now);
        deny([&] { viewer.accept(offer, now); });
        auto reply = F::parse(viewer.respond("ok").encode());
        deny([&] { host.receipt(reply, now); });
        host.answered(reply, now);
        deny([&] { host.answered(reply, now); });
        deny([&] { host.requestedByViewer(request); });
        auto done = F::parse(viewer.rendered(now).encode());
        deny([&] { viewer.rendered(now); });
        deny([&] { viewer.committed(done, now); });
        host.receipt(done, now);
        deny([&] { host.receipt(done, now); });
        assert(host.pending() && viewer.pending() && viewer.current() != desired);
        deny([&] { host.commit(false, now); });
        deny([&] { host.commit(true, now + 12s); });
        auto confirmation = F::parse(host.commit(true, now).encode());
        deny([&] { viewer.committed(confirmation, now + 12s); });
        viewer.committed(confirmation, now);
        deny([&] { viewer.committed(confirmation, now); });
        deny([&] { viewer.accept(offer, now); });
        assert(host.current() == desired && viewer.current() == desired &&
               host.revision() == viewer.revision());
        assert(!host.pending() && !viewer.pending());
    }
    R racingHost(true, pair, v::avc), racingViewer(false, pair, v::avc);
    auto racingOffer = racingHost.start("offer", now);
    assert(!racingHost.requestedByViewer(racingViewer.request(now)));
    racingViewer.accept(racingOffer, now);
    racingHost.answered(racingViewer.respond("answer"), now);
    assert(racingHost.pending() && racingViewer.pending());
    deny([&] { racingViewer.rendered(now + 12s); });
    deny([&] { racingHost.receipt({F::decoded, 1, v::vp8, {}}, now + 12s); });
    assert(racingHost.current() == v::avc && racingViewer.revision() == 0);
    deny([&] { host.start("exhausted", now); });
    deny([&] { viewer.request(now); });
    R stalled(true, pair, v::avc);
    auto raw = stalled.start("offer", now).encode();
    assert(stalled.expired(now + 12s) && !stalled.expired(now + 11999ms));
    deny([&] { stalled.answered({F::answer, 1, v::vp8, "answer"}, now + 12s); });
    deny([&] { F::parse(raw + w::number(3, 1)); });
    deny([&] { F::parse(raw + w::number(5, 1)); });
    deny([&] { F{F::decoded, 1, v::avc, "unexpected"}.encode(); });
    deny([&] { F{F::offer, 1, v::avc, std::string(16001, 'a')}.encode(); });
    std::string fp = "00";
    for (unsigned i = 1; i < 32; ++i)
        fp += ":11";
    auto prefix = "v=0\r\na=fingerprint:sha-256 " + fp +
                  "\r\na=ice-ufrag:frozen\r\na=ice-pwd:fixture\r\nm=application 9 UDP/DTLS/SCTP "
                  "webrtc-datachannel\r\na=setup:actpass\r\na=mid:0\r\nm=video 9 UDP/TLS/RTP/SAVPF "
                  "96\r\na=mid:1\r\na=msid:screen desktop\r\na=sendonly\r\na=rtpmap:96 ";
    auto prior = prefix + "H264/90000\r\n", next = prefix + "VP8/90000\r\n";
    v::validateReplacement(prior, next, fp, v::vp8, true);
    for (auto value : {"frozen", "fixture", "webrtc-datachannel", "actpass", "mid:1", "desktop", "sendonly",
                       "VP8", "00:11"}) {
        auto bad = next;
        bad[bad.find(value)] = 'x';
        deny([&] { v::validateReplacement(prior, bad, fp, v::vp8, true); });
    }
    deny([&] {
        v::validateReplacement(prior, next + "m=video 9 UDP/TLS/RTP/SAVPF 97\r\n", fp, v::vp8, true);
    });
    std::cout << "PASS ordered codec fallback, bound MID, track, ICE and fingerprint; timeout, replay and "
                 "privilege changes rejected\n";
}
