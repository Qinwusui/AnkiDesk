#pragma once
#include "ice_path.hpp"
#include <chrono>
#include <string_view>

namespace ad::control::ice {
// Local candidate attributes have a fixed type field. Neither extension
// strings nor non-candidate SDP attributes count as relay evidence.
inline std::string_view candidateType(std::string_view line) {
    if (line.starts_with("a="))
        line.remove_prefix(2);
    if (!line.starts_with("candidate:") || line.find_first_of("\r\n") != line.npos)
        return {};
    auto next = [&]() {
        const auto end = line.find_first_of(" \t");
        auto token = line.substr(0, end);
        const auto i = line.find_first_not_of(" \t", token.size());
        line = i == line.npos ? std::string_view{} : line.substr(i);
        return token;
    };
    if (next().size() <= std::string_view("candidate:").size() || next() != "1")
        return {};
    auto protocol = next();
    if (protocol != "udp" && protocol != "UDP" && protocol != "tcp" && protocol != "TCP")
        return {};
    for (int i = 0; i < 3; ++i)
        if (next().empty())
            return {};
    if (next() != "typ")
        return {};
    auto type = next();
    return PathObservation::known(type) ? type : std::string_view{};
}

// Files negotiate a specific route for each authenticated attempt. A mixed
// pair is valid for desktops but cannot satisfy a direct or relay-only file grant.
inline std::string_view filePair(std::string_view local, std::string_view remote, bool relayOnly) {
    if (!PathObservation::known(local) || !PathObservation::known(remote))
        return {};
    if (relayOnly)
        return local == "relay" && remote == "relay" ? "relay" : "";
    if (local == "relay" || remote == "relay")
        return {};
    return local == "host" && remote == "host" ? "host" : "direct";
}

// Initial descriptions are sent once, not trickled. A TURN server that
// never answers must not suppress a working allocation on another transport.
// These are gathering budgets only. ICE, DTLS and CPace still have to succeed.
struct Gathering {
    bool desktop, relayOnly;
    bool ready(std::string_view sdp, bool complete, std::chrono::milliseconds elapsed) const {
        bool direct = false, relay = false;
        while (!sdp.empty()) {
            auto end = sdp.find('\n');
            auto line = sdp.substr(0, end);
            if (line.ends_with('\r'))
                line.remove_suffix(1);
            if (line.starts_with("a=candidate:")) {
                auto type = candidateType(line);
                relay |= type == "relay";
                direct |= !type.empty() && type != "relay";
            }
            if (end == sdp.npos)
                break;
            sdp.remove_prefix(end + 1);
        }
        if (relayOnly)
            return relay && !direct;
        if (!desktop)
            return !relay && direct && (complete || elapsed >= std::chrono::milliseconds(1400));
        if (complete)
            return direct || relay;
        // Allow direct and reflexive options to gather alongside a relay.
        // Give a slow TURN allocation more time if none has succeeded yet.
        return (relay && elapsed >= std::chrono::milliseconds(1400)) ||
               (direct && elapsed >= std::chrono::seconds(6));
    }
};
} // namespace ad::control::ice
