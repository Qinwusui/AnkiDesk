#pragma once
#include "../session/cpace.hpp"
#include "account.hpp"
#include <memory>
#include <nlohmann/json.hpp>
#include <set>

namespace ad::upgrade {
// A source is opened only on an explicit request from the local login window.
// It cannot supply an endpoint, an authenticated session or any access grants.
// The old application uses an exclusive FileChannel lock for its lifetime.
struct Refused {};
struct Busy {};
inline void check(bool value) {
    if (!value)
        throw Refused{};
}
struct Record {
    std::string device, user;
    auth::Secret<32> seed, digest;
};
// Fail closed on duplicate fields, nesting, unknown extensions, malformed or
// unverified identities. Never deserialize old tokens into the native profile.
inline void decode(std::string_view bytes, std::string_view origin, Record &record) {
    using Json = nlohmann::json;
    check(!bytes.empty() && bytes.size() <= 32768 && bytes.find('\0') == bytes.npos);
    std::set<std::string> seen;
    auto filter = [&](int depth, Json::parse_event_t event, Json &parsed) {
        using Event = Json::parse_event_t;
        check(depth <= 1 && event != Event::array_start && !(depth && event == Event::object_start));
        if (event != Event::key)
            return true;
        const auto &key = parsed.get_ref<const std::string &>();
        check(key.size() <= 32 && seen.insert(key).second);
        if (key == "accessToken" || key == "refreshToken" || key == "userEmail" || key == "userLocale" ||
            key == "serverExplicitlySelected")
            return false;
        check(key == "serverUrl" || key == "userId" || key == "currentDeviceId" ||
              key == "deviceSeedBase64" || key == "userEmailVerified");
        return true;
    };
    auto obj = Json::parse(bytes, filter, false);
    check(obj.is_object() && obj.contains("deviceSeedBase64") && obj["deviceSeedBase64"].is_string());
    auto &seed = obj["deviceSeedBase64"].get_ref<std::string &>();
    struct Wipe {
        std::string &text;
        ~Wipe() { sodium_memzero(text.data(), text.size()); }
    } wipe{seed};
    check(origin.starts_with("https://") && obj.size() == 5 && obj.at("serverUrl") == origin &&
          obj.at("userEmailVerified") == true && seed.size() == 44 && seed.back() == '=');
    record.user = obj.at("userId").get<std::string>();
    record.device = obj.at("currentDeviceId").get<std::string>();
    check(auth::uuid(record.user) && auth::uuid(record.device) && record.user != record.device);
    size_t count = 0;
    auto &data = record.seed.data;
    check(!sodium_base642bin(data.data(), data.size(), seed.data(), seed.size(), nullptr, &count, nullptr,
                             sodium_base64_VARIANT_ORIGINAL) && count == data.size() &&
          !sodium_is_zero(data.data(), data.size()));
    check(!crypto_hash_sha256(record.digest.data.data(), auth::view(bytes).data(), bytes.size()));
}
inline bool eligible(const nlohmann::json &list, const std::string &device, const std::string &platform) {
    if (!list.is_array() || list.size() > 16384 || !auth::uuid(device) ||
        (platform != "macos" && platform != "windows"))
        return false;
    unsigned matches = 0;
    for (auto &entry : list) {
        if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string())
            return false;
        if (entry.at("id") == device) {
            if (++matches != 1 || entry.at("platform") != platform || entry.at("online") != false)
                return false;
        }
    }
    return matches == 1;
}
class Source {
    struct Handles;
    std::unique_ptr<Handles> handles;

  public:
    Source();
    ~Source();
    Source(const Source &) = delete;
    void read(const std::string &origin, Record &record) const;
};
} // namespace ad::upgrade
