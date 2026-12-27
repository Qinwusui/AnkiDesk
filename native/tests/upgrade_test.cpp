#include "../agent/upgrade.hpp"
#include <cassert>
#include <iostream>
using Json = nlohmann::json;
using namespace ad::upgrade;
static void refuse(auto fn) {
    try {
        fn();
        assert(false);
    } catch (const Refused &) {
    } catch (const Json::exception &) {
    }
}
int main() {
    assert(sodium_init() >= 0);
    const std::string device = "10101010-0000-4000-8000-000000000001";
    const std::string user = "20101010-0000-4000-8000-000000000002";
    const std::string origin = "https://127.0.0.1:18080";
    std::array<unsigned char, 32> key;
    randombytes_buf(key.data(), key.size());
    char encoded[45];
    sodium_bin2base64(encoded, sizeof(encoded), key.data(), key.size(), sodium_base64_VARIANT_ORIGINAL);
    Json source{{"userId", user}, {"currentDeviceId", device}, {"serverUrl", origin},
                {"userEmailVerified", true}, {"deviceSeedBase64", encoded}, {"accessToken", "ignore-me"},
                {"refreshToken", nullptr}, {"userLocale", "en"}, {"serverExplicitlySelected", false}};
    auto verify = [&](const auto &payload) {
        Record r;
        decode(payload, origin, r);
        assert(r.user == user && r.device == device && ad::auth::equal(key, r.seed.data));
    };
    verify(source.dump());
    auto text = source.dump();
    refuse([&] { verify(text + "{}"); });
    refuse([&] { verify(text + std::string(33000, ' ')); });
    refuse([&] { verify(text + std::string(1, '\0')); });
    refuse([&] { verify("{\"userId\":\"" + user + "\"," + text.substr(1)); });
    for (const auto &name : {"userId", "currentDeviceId", "serverUrl", "deviceSeedBase64", "userEmailVerified"}) {
        auto bad = source;
        bad.erase(name);
        refuse([&] { verify(bad.dump()); });
        bad[name] = nullptr;
        refuse([&] { verify(bad.dump()); });
    }
    const Json malformed{{"userId", device}, {"currentDeviceId", ""},
            {"deviceSeedBase64", std::string(43, 'A')+"="}, {"serverUrl", "http://127.0.0.1:18080"},
            {"userEmailVerified", false}, {"refreshToken", Json::array()}, {"grant", true}};
    for (const auto &[field, value] : malformed.items()) {
        auto bad = source;
        bad[field] = value;
        refuse([&] { verify(bad.dump()); });
    }
    Json row{{"id", device}, {"platform", "windows"}, {"online", false}};
    assert(eligible(Json::array({row}), device, "windows"));
    assert(!eligible(Json::array({row}), device, "macos"));
    assert(!eligible(Json::array({row, row}), device, "windows"));
    assert(!eligible(Json::array(), device, "windows"));
    row["online"] = true;
    assert(!eligible(Json::array({row}), device, "windows"));
    std::cout << "PASS upgrade source, duplicate fields, strict scope, ownership and offline gate\n";
}
