#pragma once
#include "display_dc.hpp"
#include "../session/ice_restart.hpp"
#include "../session/ice_gather.hpp"
#include "../session/pulse.hpp"

namespace ad::media {
// C API shared by Windows and the native transport tests. Retain the exact
// negotiated wire descriptions: libdatachannel's parsed representation may
// omit attributes or include the receiver's filtered codec list instead.
class DcIceRestart {
    using Clock = std::chrono::steady_clock;
    enum class Stage { idle, gathering, awaitingAnswer, probing } stage = Stage::idle;
    int pc;
    bool hosting, estimate, forceRelay;
    unsigned count;
    std::string mine, theirs, local, remote;
    Clock::time_point started{};

    void apply(const std::string &description) {
        bool vp8 = false;
        auto filtered = hosting ? description : receiveVideo(description, vp8, estimate, count);
        auth::require(rtcSetRemoteDescription(pc, filtered.c_str(), hosting ? "answer" : "offer") >= 0);
        remote = description;
    }
    void probe(control::Pulse &pulse) {
        stage = Stage::probing;
        if (pulse.supported())
            pulse.finishRestart(Clock::now());
    }

  public:
    DcIceRestart(int handle, bool host, unsigned screens, bool remb, bool relay,
                 std::string_view ourSdp, std::string_view theirSdp)
        : pc(handle), hosting(host), estimate(remb), forceRelay(relay), count(screens),
          mine(auth::scopedFingerprint(ourSdp, screens)), theirs(auth::scopedFingerprint(theirSdp, screens)),
          local(ourSdp), remote(theirSdp) {
        auth::require(pc >= 0 && screens && screens <= maxDisplays && mine != theirs);
    }
    bool busy() const { return stage != Stage::idle; }
    bool checking() const { return stage == Stage::probing; }
    void command(control::Pulse &pulse, const std::string &value, auto renew) {
        if (!pulse.suspended())
            return;
        if (stage == Stage::awaitingAnswer) {
            auth::require(hosting);
            control::ice::validate(remote, value, theirs, count, false);
            apply(value);
            probe(pulse);
            return;
        }
        auth::require(stage == Stage::idle && hosting == value.empty());
        if (!hosting)
            control::ice::validate(remote, value, theirs, count, true);
        pulse.beginRestart(Clock::now());
        const auto [originalPort, nextPort] = renew();
        auth::require(rtcRestartIce(pc, originalPort, nextPort) >= 0);
        if (!hosting)
            apply(value);
        auth::require(rtcSetLocalDescription(pc, hosting ? "offer" : "answer") >= 0);
        started = Clock::now();
        stage = Stage::gathering;
    }
    void tick(control::Pulse &pulse, bool complete, auto send) {
        // KMP may omit the desktop heartbeat. Do not resume on SDP alone;
        // libjuice must nominate a real replacement relay pair first.
        if (stage == Stage::probing && !pulse.supported() && pulse.suspended()) {
            if (selectedRelay().has_value())
                pulse.finishRestart(Clock::now());
            return;
        }
        if (stage != Stage::gathering || (!complete && Clock::now() - started < std::chrono::milliseconds(1400)))
            return;
        char sdp[65537]{};
        auth::require(rtcGetLocalDescription(pc, sdp, sizeof(sdp)) > 0);
        std::string value(sdp);
        if (value.find("a=candidate:") == value.npos || (forceRelay && value.find(" typ relay") == value.npos))
            return;
        if (!hosting && count > 1)
            value = localDisplayAnswer(value, control::DisplayTracks(count));
        control::ice::validate(local, value, mine, count, hosting);
        local = std::move(value);
        send(local);
        if (hosting)
            stage = Stage::awaitingAnswer;
        else
            probe(pulse);
    }
    std::optional<bool> selectedRelay() const {
        char a[4096]{}, b[4096]{};
        if (rtcGetSelectedCandidatePair(pc, a, sizeof(a), b, sizeof(b)) < 0)
            return {};
        const auto localType = control::ice::candidateType(a), remoteType = control::ice::candidateType(b);
        if (localType.empty() || remoteType.empty())
            return {};
        auth::require(!forceRelay || localType == "relay");
        return localType == "relay" || remoteType == "relay";
    }
    bool confirm() {
        auth::require(checking());
        auto result = selectedRelay();
        auth::require(result.has_value());
        stage = Stage::idle;
        return *result;
    }
};
} // namespace ad::media
