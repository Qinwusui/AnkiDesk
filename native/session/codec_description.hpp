#pragma once
#include "video_codecs.hpp"
#include <array>
#include <charconv>

namespace ad::control::video {
// Only used for the post-authenticated one-way desktop video track. In
// addition to the separate fingerprint check, every listed payload must map
// to the selected type or an auxiliary codec. The first payload is primary.
inline void validateDescription(wire::View sdp, unsigned selected, bool offer) {
    using auth::require;
    require(bit(selected) && !sdp.empty() && sdp.size() <= 65536);
    std::array<bool, 128> listed{}, mapped{};
    unsigned first = 128, remaining = 0;
    bool video = false, seen = false, direction = false;
    auto payload = [](wire::View field) {
        unsigned id = 0;
        auth::require(!field.empty() && field.size() <= 3 && (field.size() == 1 || field.front() != '0'));
        auto end = field.data() + field.size();
        auto [p, error] = std::from_chars(field.data(), end, id);
        auth::require(error == std::errc{} && p == end && id < 128);
        return id;
    };
    while (!sdp.empty()) {
        auto pos = sdp.find('\n');
        auto line = sdp.substr(0, pos);
        sdp.remove_prefix(pos == sdp.npos ? sdp.size() : pos + 1);
        if (line.ends_with('\r'))
            line.remove_suffix(1);
        require(line.find('\r') == line.npos);
        if (line.starts_with("m=")) {
            video = line.starts_with("m=video ");
            if (!video) {
                require(line.starts_with("m=application "));
                continue;
            }
            require(!seen);
            seen = true;
            auto body = line.substr(8);
            auto portEnd = body.find(' ');
            require(portEnd > 0 && portEnd <= 5 && body.front() != '0' &&
                    body.substr(0, portEnd).find_first_not_of("0123456789") == body.npos);
            body.remove_prefix(portEnd);
            constexpr wire::View protocol = " UDP/TLS/RTP/SAVPF ";
            require(body.starts_with(protocol));
            body.remove_prefix(protocol.size());
            while (!body.empty()) {
                auto space = body.find(' ');
                auto id = payload(body.substr(0, space));
                require(!listed[id]);
                listed[id] = true;
                if (!remaining++)
                    first = id;
                body.remove_prefix(space == body.npos ? body.size() : space + 1);
            }
            require(remaining > 0);
        } else if (video && (line == "a=sendonly" || line == "a=recvonly" || line == "a=inactive" ||
                             line == "a=sendrecv")) {
            require(!direction && line == (offer ? "a=sendonly" : "a=recvonly"));
            direction = true;
        } else if (video && line.starts_with("a=rtpmap:")) {
            line.remove_prefix(9);
            auto space = line.find(' ');
            require(space != line.npos);
            auto id = payload(line.substr(0, space));
            require(listed[id] && !mapped[id]);
            mapped[id] = true;
            --remaining;
            std::string codec(line.substr(space + 1));
            for (auto &ch : codec)
                if (ch >= 'a' && ch <= 'z')
                    ch = char(ch - 'a' + 'A');
            const bool auxiliary =
                codec == "RED/90000" || codec == "ULPFEC/90000" || (codec == "RTX/90000" && selected != hevc);
            if (auxiliary)
                require(id != first);
            else
                require(codec == std::string(selected == hevc ? "H265" : name(selected)) + "/90000");
        }
    }
    require(seen && direction && remaining == 0);
}
} // namespace ad::control::video
