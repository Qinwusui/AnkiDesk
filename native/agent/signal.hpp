#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

// Deliberately small subset of proto/ankidesk/signal/v1/signal.proto. Explicit
// dispatch is important: TransferInvite must never take the screen-control path.
namespace ad::wire {
using Bytes = std::string;
using View = std::string_view;
constexpr size_t limit = 1 << 20;
struct Invalid : std::runtime_error {
    Invalid() : std::runtime_error("invalid signal") {}
};
inline Bytes varint(uint64_t v) {
    Bytes out;
    while (v >= 128) {
        out.push_back(char((v & 127) | 128));
        v >>= 7;
    }
    out.push_back(char(v));
    return out;
}
inline Bytes data(unsigned field, View bytes) {
    if (bytes.size() > limit)
        throw Invalid{};
    return varint((field << 3) | 2) + varint(bytes.size()) + Bytes(bytes);
}
inline Bytes number(unsigned field, uint64_t value) { return varint(field << 3) + varint(value); }
inline Bytes hello(View token, View id, View signature) {
    if (token.empty() || id.empty() || signature.size() != 64)
        throw Invalid{};
    return data(1, data(1, token) + data(2, id) + data(3, signature));
}
inline Bytes ping(uint64_t nonce) { return data(2, number(1, nonce)); }
inline Bytes decline(View id) { return data(4, data(1, id) + number(3, 3)); }
inline Bytes busy(View id) { return data(4, data(1, id) + number(3, 2)); }
inline std::optional<std::string> normalizeConnectCode(View raw) {
    std::string out;
    out.reserve(9);
    for (char c : raw) {
        if (c == ' ' || c == '-')
            continue;
        if (c < '0' || c > '9' || out.size() >= 9)
            return std::nullopt;
        out.push_back(c);
    }
    if (out.size() != 9 || out[0] < '1' || out[0] > '9')
        return std::nullopt;
    return out;
}

struct Field {
    unsigned tag;
    unsigned type;
    uint64_t value{};
    View bytes{};
};
class Reader {
    View rest;
    uint64_t readInt() {
        uint64_t value = 0;
        for (unsigned bit = 0; bit < 64; bit += 7) {
            if (rest.empty())
                throw Invalid{};
            auto b = static_cast<uint8_t>(rest.front());
            rest.remove_prefix(1);
            if (bit == 63 && b > 1)
                throw Invalid{};
            value |= uint64_t(b & 127) << bit;
            if (!(b & 128))
                return value;
        }
        throw Invalid{};
    }

  public:
    explicit Reader(View v) : rest(v) {
        if (rest.size() > limit)
            throw Invalid{};
    }
    std::optional<Field> next() {
        if (rest.empty())
            return std::nullopt;
        auto key = readInt();
        if (key < 8 || key > UINT32_MAX)
            throw Invalid{};
        Field field{unsigned(key >> 3), unsigned(key & 7)};
        if (field.type == 0)
            field.value = readInt();
        else {
            uint64_t len;
            switch (field.type) {
            case 1:
                len = 8;
                break;
            case 2:
                len = readInt();
                break;
            case 5:
                len = 4;
                break;
            default:
                throw Invalid{};
            }
            if (len > rest.size())
                throw Invalid{};
            field.bytes = rest.substr(0, size_t(len));
            rest.remove_prefix(size_t(len));
        }
        return field;
    }
};
inline Field single(View bytes, unsigned type, unsigned tag = 0) {
    Reader r(bytes);
    std::optional<Field> result;
    while (auto f = r.next()) {
        if (tag && f->tag != tag)
            continue;
        if (f->type != type || result)
            throw Invalid{};
        result = f;
    }
    if (!result)
        throw Invalid{};
    return *result;
}
inline View challenge(View msg) {
    auto outer = single(msg, 2);
    if (outer.tag != 1)
        throw Invalid{};
    auto nonce = single(outer.bytes, 2, 1).bytes;
    if (nonce.size() != 32)
        throw Invalid{};
    return nonce;
}
inline unsigned interval(View msg) {
    auto outer = single(msg, 2);
    if (outer.tag != 2)
        throw Invalid{};
    auto seconds = single(outer.bytes, 0, 1).value;
    if (seconds < 1 || seconds > 300)
        throw Invalid{};
    return unsigned(seconds);
}
} // namespace ad::wire
