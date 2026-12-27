#pragma once
#include "../session/display_tracks.hpp"
#include "../session/control.hpp"
#include "receive_offer.hpp"
#include <rtc/rtc.h>
#include <atomic>
#include <mutex>

namespace ad::media {
inline constexpr unsigned maxDisplays = 3;
// Also exercised with the same libdatachannel release in the loopback test.
// Callbacks only use worker-lifetime storage, never a stack-local encoder.
struct DisplayTrackSender {
    int id = -1;
    uint32_t base = 0;
    std::atomic_bool refresh{true};
    void add(int pc, const control::DisplayTracks &layout, unsigned slot, uint32_t ssrc) {
        using auth::require;
        require(id < 0 && ssrc);
        rtcTrackInit info{};
        info.direction = RTC_DIRECTION_SENDONLY;
        info.codec = RTC_CODEC_H264;
        info.payloadType = 96;
        info.ssrc = ssrc;
        info.name = "desktop";
        info.mid = layout.id(slot).c_str();
        info.msid = "screen";
        info.trackId = info.mid;
        info.profile = "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e028";
        id = rtcAddTrackEx(pc, &info);
        require(id >= 0);
        rtcSetUserPointer(id, this);
        rtcPacketizerInit cfg{};
        cfg.ssrc = ssrc;
        cfg.cname = info.name;
        cfg.payloadType = info.payloadType;
        cfg.clockRate = 90000;
        cfg.sequenceNumber = uint16_t(randombytes_random());
        base = cfg.timestamp = randombytes_random();
        cfg.maxFragmentSize = 1100;
        cfg.nalSeparator = RTC_NAL_SEPARATOR_START_SEQUENCE;
        require(rtcSetH264Packetizer(id, &cfg) >= 0 && rtcChainRtcpSrReporter(id) >= 0 &&
                rtcChainRtcpNackResponder(id, 512) >= 0 && rtcChainPliHandler(id, [](int, void *p) {
                                                               static_cast<DisplayTrackSender *>(p)->refresh =
                                                                   true;
                                                           }) >= 0);
    }
    void submit(const uint8_t *data, size_t size, uint64_t elapsedMicros) {
        auth::require(id >= 0 && data && size && size <= 4194304 && rtcIsOpen(id));
        auth::require(rtcSetTrackRtpTimestamp(id, base + uint32_t(elapsedMicros * 9 / 100)) >= 0 &&
                      rtcSendMessage(id, reinterpret_cast<const char *>(data), int(size)) >= 0);
    }
    void close() {
        if (id >= 0)
            rtcDeleteTrack(id);
        id = -1;
    }
};
struct DisplayTrackSet {
    std::array<DisplayTrackSender, maxDisplays> senders;
    void create(int pc, const control::DisplayTracks &layout) {
        auth::require(layout.count() <= maxDisplays);
        auto seed = randombytes_random() & 0xfffffffc;
        for (unsigned i = 0; i < layout.count(); i++)
            senders[i].add(pc, layout, i, seed + i + 1);
    }
    void close() {
        for (auto &s : senders)
            s.close();
    }
};
inline std::string displaySDP(std::string_view frame, bool offer) {
    auto bytes = control::body(frame, 5);
    auto sdp = wire::single(bytes, 2, 2).bytes;
    auth::require(sdp.size() <= 16384 && control::description(offer, sdp) == frame);
    return std::string(sdp);
}
inline std::string localSDP(int pc, bool offer) {
    char buf[16385]{};
    auth::require(rtcSetLocalDescription(pc, offer ? "offer" : "answer") >= 0 &&
                  rtcGetLocalDescription(pc, buf, sizeof(buf)) > 0);
    return buf;
}
// libdatachannel can copy the remote media-stream label into its own recvonly
// answer. Drop only exact echoes of the grant, never fix up a received answer.
inline std::string localDisplayAnswer(std::string_view sdp, const control::DisplayTracks &layout) {
    std::istringstream input{std::string(sdp)};
    std::string answer;
    unsigned slot = 0;
    bool echo = false;
    for (std::string line; std::getline(input, line);) {
        if (line.ends_with('\r'))
            line.pop_back();
        if (line.starts_with("m=video ")) {
            ++slot;
            echo = false;
        }
        if (line.starts_with("a=msid:")) {
            auth::require(slot && !echo && line == "a=msid:screen " + layout.id(slot - 1));
            echo = true;
            continue;
        }
        answer += line + "\r\n";
    }
    return answer;
}
inline void checkDisplayAnswer(std::string_view sdp, unsigned count) {
    std::istringstream input{std::string(sdp)};
    unsigned found = 0;
    bool video = false, codec = false;
    for (std::string line; std::getline(input, line);) {
        if (line.ends_with('\r'))
            line.pop_back();
        if (line.starts_with("m=")) {
            auth::require(!video || codec);
            codec = false;
            video = line.starts_with("m=video ");
            if (video) {
                auth::require(line.ends_with(" UDP/TLS/RTP/SAVPF 96"));
                ++found;
            }
        } else if (video && line.starts_with("a=rtpmap:")) {
            auth::require(!codec && line == "a=rtpmap:96 H264/90000");
            codec = true;
        }
    }
    auth::require(found == count && video && codec);
}
inline unsigned offeredSlot(int tr, const control::DisplayTracks &layout) {
    char mid[34]{};
    rtcDirection direction{};
    auth::require(rtcGetTrackMid(tr, mid, sizeof(mid)) > 0 && rtcGetTrackDirection(tr, &direction) >= 0 &&
                  direction == RTC_DIRECTION_RECVONLY);
    return layout.offeredSlot(mid);
}
} // namespace ad::media
