#pragma once
#include "../session/cpace.hpp"
#include <algorithm>
#include <charconv>
#include <sstream>
#include <map>
#include <set>

namespace ad::media {
// Examine only payloads that survived codec filtering. A feedback line on
// VP8, a different MID or the data channel is not permission to send REMB.
inline bool offersDisplayEstimate(std::string_view filtered, unsigned count) {
    if (count < 2 || count > 3 || filtered.size() > 16384)
        return false;
    bool video = false;
    unsigned offered = 0;
    std::set<std::string> pts, supported;
    constexpr std::string_view prefix = "a=rtcp-fb:", suffix = " goog-remb";
    auto finish = [&] {
        return !video || (!pts.empty() && (supported.contains("*") || std::includes(
            supported.begin(), supported.end(), pts.begin(), pts.end())));
    };
    std::istringstream input{std::string(filtered)};
    for (std::string line; std::getline(input, line);) {
        if (line.ends_with('\r'))
            line.pop_back();
        if (line.starts_with("m=")) {
            if (!finish())
                return false;
            video = line.starts_with("m=video ");
            pts.clear();
            supported.clear();
            if (video) {
                ++offered;
                std::istringstream m(line);
                std::string name, port, protocol;
                if (!(m >> name >> port >> protocol))
                    return false;
                for (std::string pt; m >> pt;)
                    pts.insert(pt);
            }
        } else if (video && line.starts_with(prefix) && line.ends_with(suffix)) {
            supported.insert(line.substr(prefix.size(), line.size() - prefix.size() - suffix.size()));
        }
    }
    return offered == count && finish();
}
// Each SDP video m-line has an independent payload map, even in a BUNDLE.
inline std::string receiveSection(std::vector<std::string> &lines, bool &vp8, bool receiverEstimate) {
    using auth::require;
    const size_t start = 0, end = lines.size();
    require(end != 0);
    std::istringstream m(lines[start]);
    std::string type, port, transport;
    require(bool(m >> type >> port >> transport) && type == "m=video" && port != "0" &&
            transport == "UDP/TLS/RTP/SAVPF");
    std::vector<std::string> order;
    std::map<std::string, std::string> codec;
    for (std::string pt; m >> pt;) {
        unsigned value = 0;
        auto parsed = std::from_chars(pt.data(), pt.data() + pt.size(), value);
        require(parsed.ec == std::errc{} && parsed.ptr == pt.data() + pt.size() && value < 128 &&
                pt == std::to_string(value));
        require(std::find(order.begin(), order.end(), pt) == order.end());
        order.push_back(pt);
    }
    bool direction = false;
    for (size_t i = start + 1; i < end; i++) {
        auto &line = lines[i];
        if (line == "a=sendonly" || line == "a=sendrecv") {
            require(!direction);
            direction = true;
            line = "a=sendonly";
        } else if (line == "a=recvonly" || line == "a=inactive")
            throw auth::Invalid{};
        if (!line.starts_with("a=rtpmap:"))
            continue;
        auto pos = line.find(' ');
        require(pos != line.npos);
        auto pt = line.substr(9, pos - 9);
        require(codec.emplace(pt, line.substr(pos + 1)).second);
    }
    require(direction);
    lines[start] = type + " " + port + " " + transport;
    vp8 = std::none_of(order.begin(), order.end(), [&](auto &pt) { return codec[pt] == "H264/90000"; });
    std::set<std::string> accepted;
    for (const auto &pt : order)
        if (codec[pt] == (vp8 ? "VP8/90000" : "H264/90000")) {
            accepted.insert(pt);
            lines[start] += " " + pt;
        }
    require(!accepted.empty());
    std::string out;
    for (size_t i = 0; i < lines.size(); i++) {
        auto &line = lines[i];
        // Do not promise transport-wide sequence-number feedback when this
        // receiver supplies REMB instead. Preserve all ICE and DTLS fields.
        if (receiverEstimate && i > start && i < end &&
            ((line.starts_with("a=rtcp-fb:") && line.ends_with(" transport-cc")) ||
             (line.starts_with("a=extmap:") && line.find("transport-wide-cc") != line.npos)))
            continue;
        if (i > start && i < end &&
            (line.starts_with("a=rtpmap:") || line.starts_with("a=fmtp:") ||
             line.starts_with("a=rtcp-fb:"))) {
            auto a = line.find(':') + 1, b = line.find(' ');
            require(b != line.npos && a < b);
            auto pt = line.substr(a, b - a);
            if (pt != "*" && !accepted.contains(pt))
                continue;
        }
        out += line + "\r\n";
    }
    return out;
}
// Only the data section and exactly the number of video sections approved by
// the current session are permitted. Never edit DTLS fingerprints or ICE.
inline std::string receiveVideo(std::string_view offer, bool &vp8, bool receiverEstimate = false,
                                unsigned count = 1) {
    auth::require(count >= 1 && count <= 3);
    const auto fp = auth::scopedFingerprint(offer, count);
    std::vector<std::string> lines;
    std::string out;
    auto flush = [&] {
        if (lines.empty())
            return;
        out += receiveSection(lines, vp8, receiverEstimate);
        auth::require(count == 1 || !vp8);
        lines.clear();
    };
    std::istringstream stream{std::string(offer)};
    for (std::string line; std::getline(stream, line);) {
        if (line.ends_with('\r'))
            line.pop_back();
        if (line.starts_with("m="))
            flush();
        if (line.starts_with("m=video ") || !lines.empty())
            lines.push_back(std::move(line));
        else
            out += line + "\r\n";
    }
    flush();
    auth::require(auth::scopedFingerprint(out, count) == fp);
    return out;
}
} // namespace ad::media
