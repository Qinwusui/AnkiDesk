#pragma once
#include "signal.hpp"
#include "proxy_json.hpp"
#include "../session/cpace.hpp"
#include <nlohmann/json.hpp>
namespace ad::sessionSignal {
using Json = nlohmann::json;
inline std::string newId() {
    unsigned char b[16];
    randombytes_buf(b, sizeof b);
    b[6] = (b[6] & 15) | 64;
    b[8] = (b[8] & 63) | 128;
    char chars[33];
    sodium_bin2hex(chars, sizeof(chars), b, sizeof b);
    std::string id = chars;
    for (unsigned i : {8, 13, 18, 23})
        id.insert(i, "-");
    return id;
}
inline std::string text(wire::View v, unsigned field) { return std::string(wire::single(v, 2, field).bytes); }
inline uint64_t integer(wire::View v, unsigned field) { return wire::single(v, 0, field).value; }
inline Json servers(wire::View grant, unsigned route, bool lab, unsigned iceField = 2) {
    Json out = Json::array();
    try {
        wire::Reader r(grant);
        while (auto f = r.next()) {
            if (f->tag != iceField)
                continue;
            auth::require(f->type == 2);
            wire::Reader item(f->bytes);
            while (auto u = item.next()) {
                if (u->tag != 1)
                    continue;
                auto url = u->bytes;
                auth::require(u->type == 2 && url.size() < 1024);
                if (route == 1 && (!url.starts_with("stun:") || lab))
                    continue;
                if (route == 2 && (!url.starts_with("turn:") || url.find("transport=tcp") != url.npos))
                    continue;
                if (route == 3 && !url.starts_with("turns:"))
                    continue;
                if (lab)
                    auth::require(route == 3
                                      ? url.starts_with("turns:127.0.0.1:") && url.ends_with("?transport=tcp")
                                      : url.starts_with("turn:127.0.0.1:") && url.ends_with("?transport=udp"));
                auth::require(out.size() < 12);
                out.push_back({{"url", url},
                               {"username", route == 1 ? "" : text(f->bytes, 2)},
                               {"credential", route == 1 ? "" : text(f->bytes, 3)}});
            }
        }
    } catch (...) {
        proxy::wipeWorkerJson(out);
        throw;
    }
    return out;
}
inline Json ice(wire::View body) {
    std::string mid;
    uint64_t index = 0;
    wire::Reader reader(body);
    while (auto field = reader.next()) {
        if (field->tag == 3) {
            auth::require(field->type == 2);
            mid = field->bytes;
        }
        if (field->tag == 4) {
            auth::require(field->type == 0);
            index = field->value;
        }
    }
    auto value = text(body, 2);
    auth::require(index == 0 && mid.size() <= 128 && value.size() <= 4096);
    return {{"op", "ice"}, {"mid", mid}, {"index", index}, {"value", value}};
}
} // namespace ad::sessionSignal
