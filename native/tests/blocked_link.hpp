#pragma once
#if !defined(__APPLE__) || !defined(AD_TEST_ORIGIN)
#error This fixture is restricted to local, isolated Mac test workers
#endif
#include <fstream>
#include <sstream>
#include <string>
#include <stdexcept>
#include <unistd.h>

// The local test harness owns an unresponsive loopback UDP socket per peer.
// Advertise it in place of this worker's host candidate, before signing.
// Where requested, the relay address goes through the lab's allocation-only
// link. It prevents local host-to-relay checks from revealing a direct path.
// Keep ICE credentials and DTLS proofs unchanged.
// This fixture never touches a received SDP or any system network settings.
inline std::string blockedLink(const std::string &sdp) {
    if (access("profile/blocked-port", F_OK))
        return sdp;
    std::ifstream source("profile/blocked-port");
    unsigned port = 0;
    std::string extra;
    if (access("fixture-only", F_OK) || access("profile/blocked-loopback", F_OK) ||
        !access("profile/route-port", F_OK) || !(source >> port) || port < 1024 || port > 65535 ||
        (source >> extra))
        throw std::runtime_error("invalid blocked loopback");
    unsigned relayPort = 0, allocation = 0;
    if (!access("profile/blocked-relay-port", F_OK)) {
        std::ifstream link("profile/blocked-relay-port");
        if (!(link >> relayPort) || relayPort < 1024 || relayPort > 65535 || (link >> extra))
            throw std::runtime_error("invalid relay link");
    }
    bool host = false, relay = false;
    std::istringstream input(sdp);
    std::string result;
    for (std::string line; std::getline(input, line);) {
        if (line.ends_with('\r'))
            line.pop_back();
        if (line.starts_with("a=candidate:")) {
            std::istringstream row(line);
            std::string foundation, component, protocol, priority, address, token, type;
            unsigned local = 0;
            if (!(row >> foundation >> component >> protocol >> priority >> address >> local >> token >> type) ||
                component != "1" || (protocol != "udp" && protocol != "UDP") || address != "127.0.0.1" ||
                local < 1024 || local > 65535 || token != "typ")
                continue;
            if (type == "relay") {
                if (relayPort) {
                    // Each end of the fixture represents one allocation.
                    if (allocation && local != allocation)
                        continue;
                    if (local < 50260 || local > 50300)
                        throw std::runtime_error("unexpected test allocation");
                    allocation = local;
                    line = foundation + " 1 " + protocol + " " + priority + " 127.0.0.1 " +
                           std::to_string(relayPort) + " typ relay raddr 0.0.0.0 rport 0";
                }
                relay = true;
            } else if (type == "host" && !host) {
                host = true;
                line = foundation + " 1 " + protocol + " " + priority + " 127.0.0.1 " +
                       std::to_string(port) + " typ host";
            } else
                continue;
        }
        result += line + "\r\n";
    }
    if (!host && !relay)
        throw std::runtime_error("no loopback candidates");
    if (relayPort) {
        if (!host || !allocation)
            throw std::runtime_error("missing mixed candidates");
        std::ofstream file("profile/blocked-relay-local");
        file << allocation << std::endl;
        if (!file)
            throw std::runtime_error("allocation link failed");
    }
    return result;
}
