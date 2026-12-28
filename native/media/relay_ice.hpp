#pragma once
#include "../agent/proxy_wire.hpp"
#include <nlohmann/json.hpp>
#include <vector>

namespace ad::media {
// The worker only accepts rotations on an already budget-authorized relay.
// Endpoint authorization remains in the agent; never emit these credentials.
struct RelayIce {
    std::string url, username, credential;
    ~RelayIce() { proxy::wipeString(credential); }
};
inline std::vector<RelayIce> relayIce(const nlohmann::json &entries) {
    if (!entries.is_array() || entries.empty() || entries.size() > 8)
        throw std::invalid_argument("invalid relay ICE array");
    std::vector<RelayIce> result;
    bool turn = false;
    for (const auto &entry : entries) {
        RelayIce item{entry.at("url").get<std::string>(), entry.at("username").get<std::string>(),
                      entry.at("credential").get<std::string>()};
        const bool relay = item.url.starts_with("turn:") || item.url.starts_with("turns:");
        if ((!relay && !item.url.starts_with("stun:")) || item.url.size() > 512 ||
            item.url.find_first_of("\r\n\0", 0, 3) != std::string::npos ||
            !proxy::validCredChars(item.username) || !proxy::validCredChars(item.credential) ||
            (relay && (item.username.empty() || item.credential.empty())))
            throw std::invalid_argument("invalid relay ICE entry");
        turn |= relay;
        result.push_back(std::move(item));
    }
    if (!turn)
        throw std::invalid_argument("missing relay ICE server");
    return result;
}
inline void wipeRelayIce(nlohmann::json &message) {
    for (auto &entry : message.at("ice"))
        proxy::wipeString(entry.at("credential").get_ref<std::string &>());
}
} // namespace ad::media
