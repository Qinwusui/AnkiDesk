#pragma once
#include "cpace.hpp"
#include <array>
#include <string>
#include <string_view>
namespace ad::control {
// Immutable order for one authenticated multi-display grant. The number of
// slots MUST come from a local decision or a verified, bounded host grant,
// not SDP. No native screen handle, name or OS identifier crosses the wire.
class DisplayTracks {
    unsigned slots;
    std::array<std::string, 8> ids, mids;
    bool offered = false, answered = false;
    std::string controlMid;
    void check(std::string_view sdp, std::string_view fingerprint, bool offer) {
        using auth::require;
        require(sdp.size() <= 16384 && auth::scopedFingerprint(sdp, slots) == fingerprint);
        unsigned n = 0;
        bool applicationSeen = false;
        bool video = false, application = false, direction = false, haveMid = false, haveId = false;
        auto end = [&] {
            if (video)
                require(direction && haveMid && (haveId || !offer));
            if (application)
                require(haveMid);
        };
        while (!sdp.empty()) {
            auto pos = sdp.find('\n');
            auto line = sdp.substr(0, pos);
            sdp.remove_prefix(pos == sdp.npos ? sdp.size() : pos + 1);
            if (line.ends_with('\r'))
                line.remove_suffix(1);
            if (line.starts_with("m=")) {
                end();
                video = line.starts_with("m=video ");
                application = line.starts_with("m=application ");
                // The already-established SCTP channel must stay in slot 0.
                require(application ? n == 0 : n < slots && applicationSeen);
                if (application)
                    applicationSeen = true;
                auto section = line.substr(video ? std::string_view("m=video ").size()
                                                 : std::string_view("m=application ").size());
                auto space = section.find(' ');
                require(space > 0 && space <= 5 && section.front() != '0' &&
                        section.substr(0, space).find_first_not_of("0123456789") == section.npos);
                require(video ? section.substr(space).starts_with(" UDP/TLS/RTP/SAVPF ")
                              : section.substr(space) == " UDP/DTLS/SCTP webrtc-datachannel");
                if (video)
                    ++n;
                direction = haveMid = haveId = false;
            } else if (line.starts_with("a=mid:")) {
                auto mid = line.substr(6);
                require(!haveMid && !mid.empty() && mid.size() <= 32 &&
                        mid.find_first_not_of(
                            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") == mid.npos);
                require(application || video);
                if (application) {
                    if (offer)
                        controlMid = mid;
                    else
                        require(mid == controlMid);
                    haveMid = true;
                    continue;
                }
                require(mid != controlMid);
                for (unsigned i = 0; i + 1 < n; ++i)
                    require(mid != mids[i]);
                if (offer)
                    mids[n - 1] = mid;
                else
                    require(mid == mids[n - 1]);
                haveMid = true;
            } else if (video && line.starts_with("a=msid:")) {
                require(offer && !haveId && line == "a=msid:screen " + ids[n - 1]);
                haveId = true;
            } else if (video && (line == "a=sendonly" || line == "a=recvonly" || line == "a=sendrecv" ||
                                 line == "a=inactive")) {
                require(!direction && line == (offer ? "a=sendonly" : "a=recvonly"));
                direction = true;
            }
        }
        end();
        require(n == slots);
    }

  public:
    explicit DisplayTracks(unsigned count) : slots(count) {
        auth::require(count >= 2 && count <= ids.size());
        for (unsigned i = 0; i < count; ++i)
            ids[i] = "display-" + std::to_string(i + 1);
    }
    unsigned count() const { return slots; }
    // Registration happens while the receiver is applying the verified offer.
    // No packets are rendered until the answer is checked and ready() is true.
    unsigned offeredSlot(std::string_view incoming) const {
        auth::require(offered);
        for (unsigned i = 0; i < slots; ++i)
            if (mids[i] == incoming)
                return i;
        throw auth::Invalid{};
    }
    const std::string &mid(unsigned index) const {
        auth::require(ready() && index < slots);
        return mids[index];
    }
    const std::string &id(unsigned index) const {
        auth::require(index < slots);
        return ids[index];
    }
    void offer(std::string_view sdp, std::string_view fp) {
        auth::require(!offered);
        check(sdp, fp, true);
        offered = true;
    }
    void answer(std::string_view sdp, std::string_view fp) {
        auth::require(offered && !answered);
        check(sdp, fp, false);
        answered = true;
    }
    bool ready() const { return answered; }
};
} // namespace ad::control
