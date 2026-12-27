#pragma once
#include "transport.hpp"
#include <sodium.h>
#include <array>
#include <algorithm>
#include <set>

namespace ad {
// Agent-only, per-party bearer proofs. Never persisted, copied into a worker,
// logged or accepted as an account credential. A grant is useful only while
// the original authenticated data worker is still alive.
struct LeaseProof {
    std::array<unsigned char, 32> bytes{};
    LeaseProof() = default;
    LeaseProof(const LeaseProof &) = delete;
    ~LeaseProof() { clear(); }
    void clear() { sodium_memzero(bytes.data(), bytes.size()); }
    bool present() const { return !sodium_is_zero(bytes.data(), bytes.size()); }
    void read(wire::View grant) {
        clear();
        wire::Reader fields(grant);
        while (auto f = fields.next())
            if (f->tag == 5) {
                if (present() || f->type != 2 || f->bytes.size() != bytes.size())
                    throw wire::Invalid{};
                std::copy(f->bytes.begin(), f->bytes.end(), bytes.begin());
                if (!present())
                    throw wire::Invalid{};
            }
    }
};
struct Claims {
    std::set<std::string> sessions;
    std::string fields;
    Claims() = default;
    Claims(const Claims &) = delete;
    ~Claims() { sodium_memzero(fields.data(), fields.size()); }
    // 74 bytes per canonical claim; reserve space for the signed hello.
    static constexpr auto claimLimit = (wire::limit - 4096) / 74;
    void add(const std::string &id, const LeaseProof &proof) {
        if (!proof.present() || id.size() != 36 || sessions.size() >= claimLimit ||
            !sessions.insert(id).second)
            throw wire::Invalid{};
        auto part = wire::data(1, id) +
                    wire::data(2, {reinterpret_cast<const char *>(proof.bytes.data()), proof.bytes.size()});
        fields += wire::data(5, part);
        sodium_memzero(part.data(), part.size());
    }
    std::set<std::string> accepted(wire::View ack) const {
        std::set<std::string> keep;
        auto envelope = wire::single(ack, 2);
        if (envelope.tag != 2)
            throw wire::Invalid{};
        wire::Reader fields(envelope.bytes);
        while (auto f = fields.next())
            if (f->tag == 2) {
                if (f->type != 2 || f->bytes.size() != 36 || !sessions.contains(std::string(f->bytes)) ||
                    !keep.emplace(f->bytes).second)
                    throw wire::Invalid{};
            }
        return keep;
    }
};
// This stable reference outlives transport attempts. Never replay an invitation,
// SDP, credential, or new permission from a failed signaling connection.
struct SessionLink {
    Socket *current = nullptr;
    bool online() const { return current != nullptr; }
    void send(wire::View msg) {
        if (current)
            current->send(msg);
        else if (wire::single(msg, 2).tag != 7)
            throw Failure("no active signal");
    }
};
} // namespace ad
