#pragma once
#if !defined(__APPLE__) || !defined(AD_PATTERN_ONLY) || !defined(AD_TEST_ORIGIN)
#error Only for isolated Mac loopback test workers
#endif
#include "blocked_link.hpp"
#include <fstream>
#include <sstream>
#include <unistd.h>

// Only the initial generation crosses the disposable local link. Both
// endpoints publish the loopback UDP port they gathered *themselves*; the
// harness never sees ICE credentials, DTLS fingerprints or media contents.
// Apply before the Agent signs the SDP. Never alter a remote description.
inline std::string testLink(std::string_view sdp) {
    const char *name = "profile/route-port";
    if (access(name, F_OK))
        return blockedLink(std::string(sdp));
    unsigned port = 0;
    std::ifstream source(name);
    std::string extra;
    if (access("fixture-only", F_OK) || access("profile/route-probe", F_OK) || !(source >> port) ||
        port < 1024 || port > 65535 || (source >> extra))
        throw std::runtime_error("invalid loopback link");
    std::istringstream input{std::string(sdp)};
    std::string result;
    unsigned original = 0;
    for (std::string line; std::getline(input, line);) {
        if (line.ends_with('\r'))
            line.pop_back();
        if (line.starts_with("a=candidate:")) {
            std::istringstream row(line);
            std::string foundation, component, protocol, priority, address, token, type;
            unsigned local = 0;
            if (!original &&
                row >> foundation >> component >> protocol >> priority >> address >> local >> token >> type &&
                component == "1" && (protocol == "udp" || protocol == "UDP") && address == "127.0.0.1" &&
                local >= 1024 && local <= 65535 && token == "typ" && type == "host") {
                original = local;
                result += foundation + " 1 " + protocol + " " + priority + " 127.0.0.1 " +
                          std::to_string(port) + " typ host\r\n";
            }
            continue;
        }
        result += line + "\r\n";
    }
    if (!original)
        throw std::runtime_error("no loopback UDP host");
    std::ofstream file("profile/route-local");
    file << original << std::endl;
    if (!file)
        throw std::runtime_error("loopback link failed");
    return result;
}
