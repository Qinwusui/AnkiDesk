#include "../session/demand.hpp"
#include "../media/receive_offer.hpp"
#include <cassert>
#include <iostream>
namespace a = ad::auth;
namespace c = ad::control;
namespace w = ad::wire;
static void deny(auto fn) {
    try {
        fn();
        assert(false);
    } catch (const a::Invalid &) {
    } catch (const w::Invalid &) {
    }
}
int main() {
    assert(sodium_init() >= 0);
    const auto permissions = [](w::Bytes extra, bool keyboard = true) {
        auto caps = w::number(1, 1) + w::number(2, 1) + w::number(5, 1) + extra;
        if (keyboard)
            caps += w::number(3, 1);
        return w::data(4, w::number(1, 1) + w::data(4, caps));
    };
    for (auto extra : {w::Bytes{}, w::number(6, 0), w::number(6, 1)}) {
        c::Grant viewer(false, false);
        assert(!viewer.navigationAllowed(true));
        assert(viewer.verifyServer(permissions(extra)));
        assert(!viewer.navigationAllowed(false));
        assert(viewer.navigationAllowed(true) == (extra == w::number(6, 1)));
    }
    c::Grant noKeyboard(false, false);
    assert(!noKeyboard.verifyServer(permissions(w::number(6, 1), false)) && !noKeyboard.navigationAllowed(true));
    for (auto extra : {w::number(6, 2), w::number(6, 1) + w::number(6, 0), w::data(6, "x")}) {
        c::Grant viewer(false, false);
        deny([&] { viewer.verifyServer(permissions(extra)); });
        assert(!viewer.verified() && !viewer.navigationAllowed(true));
        deny([&] { viewer.verifyServer(permissions(w::number(6, 1))); });
    }
    c::Grant desktop(true, false), viewer(false, false);
    assert(!desktop.navigationAllowed(true) && viewer.verifyServer(desktop.viewGrant(1920, 1080, true)) &&
           !viewer.navigationAllowed(true) && !viewer.secureAttentionAllowed());
    c::Grant sasViewer(false, false);
    assert(sasViewer.verifyServer(desktop.viewGrant(1920, 1080, true, {}, true)) &&
           sasViewer.secureAttentionAllowed() && !sasViewer.navigationAllowed(true));
    c::Grant sasNoInput(false, false);
    assert(!sasNoInput.verifyServer(desktop.viewGrant(1920, 1080, false, {}, true)) &&
           !sasNoInput.secureAttentionAllowed());
    c::Grant sasMulti(true, true), sasMultiViewer(false, true);
    ad::control::DisplayLayout two{{0, 0, 1920, 1080}, {1920, 0, 1920, 1080}};
    assert(sasMultiViewer.verifyServer(sasMulti.viewGrant(1920, 1080, true, two, true), 2) &&
           sasMultiViewer.secureAttentionAllowed());
    for (auto bad : {w::number(13, 2), w::number(13, 1) + w::number(13, 0), w::data(13, "x")}) {
        c::Grant g(false, false);
        deny([&] { g.verifyServer(permissions(bad)); });
        assert(!g.verified() && !g.secureAttentionAllowed());
    }
    using namespace std::chrono_literals;
    assert(c::explicitDisconnect(w::data(8, "")));
    assert(c::explicitDisconnect(w::data(8, w::data(1, "done"))));
    assert(!c::explicitDisconnect(w::data(8, w::data(1, "a") + w::data(1, "b"))));
    assert(!c::explicitDisconnect(w::data(8, w::data(1, std::string(513, 'x')))));
    assert(!c::explicitDisconnect(w::data(8, w::number(1, 1))));
    assert(!c::explicitDisconnect(w::data(10, w::number(1, 30))));
    assert(!c::explicitDisconnect("bad"));
    c::VideoDemand demand;
    auto now = std::chrono::steady_clock::time_point{} + 10s;
    unsigned rate = 30;
    auto send = [&](const auto &msg) { rate = c::readDemand(c::body(msg, 10)); };
    assert(!demand.update(false, false, false, now, send));
    assert(demand.update(true, false, false, now, send) && rate == 10);
    assert(!demand.update(true, true, false, now + 1ms, send));
    assert(demand.update(true, true, true, now + 100ms, send) && rate == 1);
    assert(demand.update(true, true, false, now + 200ms, send) && rate == 30);
    demand.background = 5;
    assert(demand.update(true, false, false, now + 300ms, send) && rate == 5);
    assert(!demand.update(true, false, false, now + 1s, send));
    deny([] { c::videoDemand(0); });
    // The negotiated maximum is independent of the UI's background choices.
    assert(c::readDemand(w::number(1, 60)) == 60 && !c::backgroundRate(60));
    assert(c::readDemand(w::number(1, 24)) == 24 && !c::backgroundRate(24));
    deny([] { c::readDemand(w::number(1, 61)); });
    deny([] { c::readDemand(w::number(1, 59)); });
    deny([] { c::readDemand(w::number(1, 10) + w::number(1, 1)); });
    deny([] { c::readDemand(w::number(2, 10)); });
    const std::string session = "10101010-0000-4000-8000-000000000001",
                      caller = "20101010-0000-4000-8000-000000000002",
                      target = "30101010-0000-4000-8000-000000000003";
    std::string fp = "00", remote = "ab";
    for (int i = 0; i < 31; i++) {
        fp += ":34";
        remote += ":9a";
    }
    a::Binding binding(a::Binding::Purpose::desktop, session, caller, target, fp, remote);
    auto sdp = "v=0\r\na=fingerprint:sha-256 " + fp +
               "\r\nm=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\nm=video 9 UDP/TLS/RTP/SAVPF 96\r\n";
    assert(c::readDescription(c::description(true, sdp), true, fp) == sdp);
    deny([&] { a::dataFingerprint(sdp); });
    deny([&] { c::readDescription(c::description(true, sdp), true, remote); });
    deny([&] { c::readDescription(c::description(true, sdp + "m=audio 9 UDP 97\r\n"), true, fp); });
    deny([&] { c::readDescription(c::description(false, sdp), true, fp); });
    auto mobile = sdp.substr(0, sdp.size() - 2) +
                  " 120 121\r\na=mid:video\r\na=sendrecv\r\na=rtpmap:96 VP8/90000\r\na=rtpmap:120 "
                  "H264/90000\r\na=fmtp:120 packetization-mode=1\r\na=rtpmap:121 rtx/90000\r\na=fmtp:121 "
                  "apt=120\r\na=rtcp-fb:* nack\r\na=ice-ufrag:keep\r\n";
    bool vp8 = false;
    auto limited = ad::media::receiveVideo(mobile, vp8);
    assert(!vp8);
    assert(limited.find("m=video 9 UDP/TLS/RTP/SAVPF 120\r\n") != limited.npos &&
           limited.find("a=sendonly") != limited.npos);
    for (auto keep :
         {"a=ice-ufrag:keep", "a=mid:video", "a=rtcp-fb:* nack", "a=fmtp:120 packetization-mode=1"})
        assert(limited.find(keep) != limited.npos);
    for (auto drop : {"VP8/", "a=fmtp:121", "rtx/", "a=sendrecv"})
        assert(limited.find(drop) == limited.npos);
    auto feedback = ad::media::receiveVideo(
        mobile + "a=rtcp-fb:120 transport-cc\r\na=rtcp-fb:120 goog-remb\r\na=extmap:3 "
                 "http://example.invalid/transport-wide-cc-02\r\n",
        vp8, true);
    assert(feedback.find(" goog-remb") != feedback.npos && feedback.find("transport-cc") == feedback.npos &&
           feedback.find("transport-wide-cc") == feedback.npos);
    auto soft = ad::media::receiveVideo(sdp + "a=sendrecv\r\na=rtpmap:96 VP8/90000\r\n", vp8);
    assert(vp8 && soft.find("a=sendonly") != soft.npos);
    deny([&] { ad::media::receiveVideo(sdp + "a=sendonly\r\na=rtpmap:96 VP9/90000\r\n", vp8); });
    deny([&] { ad::media::receiveVideo(mobile + "a=recvonly\r\n", vp8); });
    deny([&] { ad::media::receiveVideo(mobile + "a=rtpmap:120 VP8/90000\r\n", vp8); });
    for (int fault = 0; fault <= 11; fault++) {
        a::Secret<32> k1, k2;
        randombytes_buf(k1.data.data(), 32);
        k2.data = k1.data;
        if (fault == 1)
            k2.data[0] ^= 1;
        c::Handshake viewer(a::Role::initiator, binding, k1), host(a::Role::responder, binding, k2);
        assert(sodium_is_zero(k1.data.data(), 32) && sodium_is_zero(k2.data.data(), 32));
        deny([&] { host.viewGrant(1920, 1080); });
        auto hello = viewer.clientHello(fault == 9);
        if (fault == 2) {
            deny([&] { viewer.verifyServer(w::data(4, w::number(1, 1))); });
            assert(!viewer.verified());
            continue;
        }
        if (fault == 3) {
            deny([&] { host.serverHello(w::data(1, w::number(3, 1))); });
            assert(!host.verified());
            continue;
        }
        if (fault == 4) {
            deny([&] { host.serverHello(w::data(1, std::string(c::body(hello, 1)) + w::number(3, 2))); });
            continue;
        }
        auto response = host.serverHello(hello);
        if (fault == 5)
            response.back() ^= 1;
        if (fault == 1 || fault == 5) {
            deny([&] { viewer.clientProof(response); });
            assert(!viewer.verified());
            continue;
        }
        auto proof = viewer.clientProof(response);
        assert(!viewer.verified() && !host.verified());
        if (fault == 6) {
            auto bad = proof;
            bad.back() ^= 1;
            deny([&] { host.verifyClient(bad); });
            deny([&] { host.verifyClient(proof); });
            assert(!host.verified());
            continue;
        }
        host.verifyClient(proof);
        auto result = host.viewGrant(1920, 1080);
        if (fault == 7) {
            deny([&] { viewer.verifyServer(w::data(4, std::string(c::body(result, 4)) + w::number(2, 3))); });
            continue;
        }
        if (fault == 8) {
            auto caps =
                w::number(1, 1) + w::number(2, 0) + w::number(2, 1) + w::number(3, 1) + w::number(5, 1);
            deny([&] { viewer.verifyServer(w::data(4, w::number(1, 1) + w::data(4, caps))); });
            assert(!viewer.verified());
            continue;
        }
        if (fault == 10) {
            auto caps = w::number(1, 1) + w::number(10, 1) + w::number(10, 1);
            deny([&] { viewer.verifyServer(w::data(4, w::number(1, 1) + w::data(4, caps))); });
            assert(!viewer.demandSupported());
            continue;
        }
        if (fault == 11) {
            assert(!viewer.verifyServer(w::data(4, w::number(1, 1) + w::data(4, w::number(1, 1)))));
            assert(!viewer.demandSupported());
            continue;
        }
        if (fault == 9)
            assert(viewer.verifyServer(host.viewGrant(1920, 1080, true)));
        else
            assert(!viewer.verifyServer(result));
        assert(host.verified() && viewer.verified() && viewer.demandSupported());
        assert(host.pulseSupported() == (fault == 9) && viewer.pulseSupported() == (fault == 9));
        deny([&] { viewer.verifyServer(result); });
        deny([&] { host.verifyClient(proof); });
    }
    std::cout
        << "PASS desktop CPace: mutual proof, purpose, replay, denial, SDP scope and fingerprint pinning\n";
}
