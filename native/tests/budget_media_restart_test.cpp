#include "../media/ice_restart_dc.hpp"
#include <cassert>
#include <cstring>
#include <iostream>

// Exercise the Windows restart state machine and C API boundary without
// creating a platform window or linking the shared build's live DLL.
static std::string descriptions[2];
static unsigned restarts[2]{};
static bool nominated[2]{};
extern "C" int rtcRestartIce(int pc, int previousPort, int nextPort) {
    assert(previousPort == 0 && nextPort == 0);
    ++restarts[pc];
    nominated[pc] = false;
    return 0;
}
extern "C" int rtcSetRemoteDescription(int, const char *sdp, const char *) {
    assert(std::strstr(sdp, "a=ice-ufrag:"));
    return 0;
}
extern "C" int rtcSetLocalDescription(int, const char *) { return 0; }
extern "C" int rtcGetLocalDescription(int pc, char *buffer, int size) {
    assert(descriptions[pc].size() + 1 < unsigned(size));
    std::strcpy(buffer, descriptions[pc].c_str());
    return int(descriptions[pc].size()) + 1;
}
extern "C" int rtcGetSelectedCandidatePair(int pc, char *local, int, char *remote, int) {
    if (!nominated[pc]) return -1;
    std::strcpy(local, "candidate:1 1 UDP 1 127.0.0.1 1234 typ relay");
    std::strcpy(remote, "candidate:2 1 UDP 1 127.0.0.1 1235 typ relay");
    return 0;
}

static std::string sdp(bool host, char generation) {
    std::string fingerprint = host ? "00" : "11";
    for (unsigned i = 1; i < 32; ++i) fingerprint += host ? ":11" : ":22";
    auto ice = "a=ice-ufrag:" + std::string(4, generation) + "\r\na=ice-pwd:" +
               std::string(24, generation) + "\r\n";
    return "v=0\r\na=fingerprint:sha-256 " + fingerprint + "\r\na=group:BUNDLE 0 1\r\n"
           "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\na=mid:0\r\n" + ice +
           "m=video 9 UDP/TLS/RTP/SAVPF 96\r\na=mid:1\r\na=msid:screen desktop\r\n" +
           (host ? "a=sendonly\r\n" : "a=recvonly\r\n") +
           "a=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1\r\n" + ice +
           "a=candidate:1 1 UDP 1 127.0.0.1 1234 typ relay\r\n";
}

int main() {
    assert(sodium_init() >= 0);
    const auto local = sdp(true, 'A'), remote = sdp(false, 'A');
    ad::media::DcIceRestart host(0, true, 1, false, true, local, remote);
    ad::media::DcIceRestart viewer(1, false, 1, false, true, remote, local);
    ad::control::Pulse hp, vp;
    auto now = std::chrono::steady_clock::now();
    hp.start(false, true, now);
    vp.start(false, false, now);
    auto renew = [] { return std::pair<unsigned, unsigned>{0, 0}; };
    // Two rotations on the same authenticated media connection.
    for (char generation : {'B', 'C'}) {
        now = std::chrono::steady_clock::now();
        hp.requestRestart(now); vp.requestRestart(now);
        descriptions[0] = sdp(true, generation);
        descriptions[1] = sdp(false, generation);
        host.command(hp, "", renew);
        std::string offer, answer;
        host.tick(hp, true, [&](const auto &value) { offer = value; });
        assert(!offer.empty() && host.busy());
        viewer.command(vp, offer, renew);
        viewer.tick(vp, true, [&](const auto &value) { answer = value; });
        assert(!answer.empty() && viewer.checking() && vp.suspended());
        host.command(hp, answer, renew);
        assert(host.checking() && hp.suspended());
        host.tick(hp, true, [](auto) { assert(false); });
        viewer.tick(vp, true, [](auto) { assert(false); });
        assert(hp.suspended() && vp.suspended());
        nominated[0] = nominated[1] = true;
        host.tick(hp, true, [](auto) { assert(false); });
        viewer.tick(vp, true, [](auto) { assert(false); });
        assert(!hp.suspended() && !vp.suspended());
        assert(host.confirm() && viewer.confirm() && !host.busy() && !viewer.busy());
    }
    assert(restarts[0] == 2 && restarts[1] == 2);
    std::cout << "PASS Windows C API restart boundary: two in-band rotations, stable media identity, relay confirmation\n";
}
