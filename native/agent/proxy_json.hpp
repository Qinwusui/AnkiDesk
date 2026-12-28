#pragma once
#include "proxy_wire.hpp"
#include <nlohmann/json.hpp>

namespace ad::proxy {

// Worker init and relay rotation contain ephemeral TURN credentials as well
// as proxy passwords. Wipe every string before releasing these JSON buffers.
inline void wipeWorkerJson(nlohmann::json &value) {
    if (value.is_string())
        wipeString(value.get_ref<std::string &>());
    else if (value.is_structured())
        for (auto &child : value)
            wipeWorkerJson(child);
}
struct WipeWorkerJson {
    nlohmann::json &value;
    ~WipeWorkerJson() { wipeWorkerJson(value); }
};

inline nlohmann::json toJson(const WireProxy &p) {
    nlohmann::json j{{"mode", modeName(p.mode)},
                     {"host", p.host},
                     {"port", p.port},
                     {"username", p.username}};
    if (!p.password.empty())
        j["password"] = p.password;
    return j;
}

inline WireProxy fromJson(const nlohmann::json &j) {
    WireProxy out;
    if (!j.is_object())
        return out;
    const auto modeStr = j.value("mode", "direct");
    if (!isValidModeName(modeStr))
        return out;
    out.mode = parseMode(modeStr);
    if (out.mode != Mode::Http && out.mode != Mode::Socks5)
        return WireProxy{};
    const auto host = j.value("host", "");
    const int port = j.value("port", 0);
    const auto user = j.value("username", "");
    const auto pass = j.value("password", "");
    if (!validHostChars(host) || port <= 0 || port > 65535 || !validCredChars(user) || !validCredChars(pass))
        return WireProxy{};
    out.host = host;
    out.port = uint16_t(port);
    out.username = user;
    out.password = pass;
    return out;
}

inline void wipeJsonPassword(nlohmann::json &obj) {
    if (!obj.is_object() || !obj.contains("proxy") || !obj["proxy"].is_object())
        return;
    auto &p = obj["proxy"];
    if (p.contains("password") && p["password"].is_string()) {
        auto &pw = p["password"].get_ref<std::string &>();
        wipeString(pw);
        p.erase("password");
    }
}

} // namespace ad::proxy
