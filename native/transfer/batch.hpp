#pragma once
#include "receive.hpp"
namespace ad::transfer {
// A local per-batch capability derived by the Agent, never sent over WebRTC.
// Receipts describe only consecutive entries of the approved manifest. Store
// collision ordinals, not user-supplied paths. Reject replay across destinations.
struct BatchKey {
    Digest bytes{};
    BatchKey() = default;
    BatchKey(const BatchKey &) = delete;
    ~BatchKey() { sodium_memzero(bytes.data(), bytes.size()); }
};
inline std::u16string publishedName(const Entry &e, uint32_t ordinal) {
    require(ordinal <= 100000);
    auto name = e.name;
    if (ordinal) {
        auto dot = name.find_last_of(u'.');
        if (dot == 0 || dot == name.npos || name.size() - dot >= 32)
            dot = name.size();
        auto suffix = " (" + std::to_string(ordinal) + ")";
        name.insert(dot, std::u16string(suffix.begin(), suffix.end()));
    }
    return name;
}
class Receipts {
    Digest key{}, chain{};
    size_t count = 0;
    bool locked = false;
    Digest mac(View data) const {
        Digest value{};
        require(crypto_generichash(value.data(), value.size(), data.data(), data.size(), key.data(),
                                   key.size()) == 0);
        return value;
    }
    void advance(const Digest &tag) {
        chain = tag;
        count++;
    }

  public:
    static constexpr size_t recordSize = 4 + 8 + 32 + 32;
    Receipts() = default;
    Receipts(const Receipts &) = delete;
    ~Receipts() { sodium_memzero(key.data(), key.size()); }
    struct Record {
        uint32_t ordinal;
        uint64_t inode;
        Digest hash;
    };
    void bind(const BatchKey &master, const std::string &scope, uint64_t device, uint64_t inode) {
        require(!locked && !sodium_is_zero(master.bytes.data(), master.bytes.size()));
        Packet p(meta);
        p.integer(device, 8);
        p.integer(inode, 8);
        p.append(View(reinterpret_cast<const uint8_t *>(scope.data()), scope.size()));
        require(crypto_generichash(key.data(), key.size(), p.value.data(), p.value.size(),
                                   master.bytes.data(), master.bytes.size()) == 0);
        locked = true;
    }
    Bytes encode(size_t index, const Record &r) {
        require(locked && index == count && index < 100000 && r.ordinal <= 100000);
        Packet p(meta);
        p.append(chain);
        p.integer(index, 4);
        p.integer(r.ordinal, 4);
        p.integer(r.inode, 8);
        p.append(r.hash);
        auto tag = mac(p.value);
        p.append(tag);
        advance(tag);
        return Bytes(p.value.end() - recordSize, p.value.end());
    }
    Record decode(size_t index, View bytes) {
        require(locked && count == index && bytes.size() == recordSize);
        auto number = [&](size_t n) {
            uint64_t value = 0;
            for (auto b : bytes.first(n))
                value = value * 256 + b;
            bytes = bytes.subspan(n);
            return value;
        };
        Record record{uint32_t(number(4)), number(8), {}};
        std::copy_n(bytes.begin(), 32, record.hash.begin());
        auto expected = encode(index, record);
        require(sodium_memcmp(bytes.data() + 32, expected.data() + recordSize - 32, 32) == 0);
        return record;
    }
};
} // namespace ad::transfer
