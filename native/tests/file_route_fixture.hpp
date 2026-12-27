#pragma once
#ifndef AD_TEST_ORIGIN
#error The private file-route fixture is for lab Agents only
#endif
#include <charconv>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ad::fixture {
// A test-owned, unresponsive UDP socket on the same isolated machine as
// the authenticated lab origin. Never accept a hostname, a remote override,
// a TURN address or a marker from a network message. Only replace OUR OWN
// direct candidates before signaling, never the received SDP or the proof.
inline std::string loseDirect(const std::string &sdp, std::string_view origin, unsigned port) {
    constexpr std::string_view prefix = "https://192.0.2.";
    const auto colon = origin.find(':', prefix.size());
    if (!origin.starts_with(prefix) || colon == origin.npos || port < 1024 || port > 65535)
        throw std::runtime_error("not a file fallback fixture");
    unsigned octet = 0;
    auto number = origin.substr(prefix.size(), colon - prefix.size());
    auto [end, ec] = std::from_chars(number.data(), number.data()+number.size(), octet);
    if (ec != std::errc() || end != number.data()+number.size() || !octet || octet > 254 ||
        number != std::to_string(octet))
        throw std::runtime_error("bad test origin");
    bool replaced = false;
    std::string result;
    std::istringstream input(sdp);
    for (std::string line; std::getline(input, line);) {
        if (line.ends_with('\r'))
            line.pop_back();
        if (line.starts_with("a=candidate:")) {
            std::istringstream row(line);
            std::string foundation, component, protocol, priority, address, local, token, type;
            if (!(row >> foundation >> component >> protocol >> priority >> address >> local >> token >> type) ||
                token != "typ" || type == "relay")
                throw std::runtime_error("not a direct candidate");
            if (replaced || component != "1" || type != "host" || (protocol != "udp" && protocol != "UDP"))
                continue;
            line = foundation + " 1 " + protocol + " " + priority + " 192.0.2." + std::to_string(octet) +
                   " " + std::to_string(port) + " typ host";
            replaced = true;
        }
        result += line + "\r\n";
    }
    if (!replaced)
        throw std::runtime_error("no direct candidate");
    return result;
}
inline void directFixture(std::string &sdp, const std::string &origin, bool mobileSender = false) {
    const auto marker = mobileSender ? "file-fixture-drop-mobile-port" : "file-fixture-drop-port";
    if (!std::filesystem::exists(marker))
        return;
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(marker)) ||
        std::filesystem::file_size(marker) > 5)
        throw std::runtime_error("invalid file route marker");
    std::ifstream file(marker);
    unsigned port = 0;
    std::string extra;
    if (!(file >> port) || file >> extra)
        throw std::runtime_error("invalid test port");
    sdp = loseDirect(sdp, origin, port);
}
} // namespace ad::fixture
