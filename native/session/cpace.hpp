#pragma once
// CPace255 / SHA-512, initiator-responder mode. Matches the Android client
// (CpaceExchange, CpaceSessionAuth) and server/internal/cpace. The scalar is
// freshly generated per attempt. This primitive does not authorize any action.
#include <sodium.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ad::auth {
using Bytes = std::vector<unsigned char>;
using View = std::span<const unsigned char>;
using Share = std::array<unsigned char, 32>;
struct Invalid : std::runtime_error {
    Invalid() : std::runtime_error("session authentication failed") {}
};
inline void require(bool condition) {
    if (!condition)
        throw Invalid{};
}
inline View view(std::string_view s) { return {reinterpret_cast<const unsigned char *>(s.data()), s.size()}; }
inline bool equal(View a, View b) {
    return a.size() == b.size() && !a.empty() && sodium_memcmp(a.data(), b.data(), a.size()) == 0;
}
template <size_t N> struct Secret {
    std::array<unsigned char, N> data{};
    Secret() = default;
    Secret(const Secret &) = delete;
    Secret &operator=(const Secret &) = delete;
    ~Secret() { clear(); }
    void clear() { sodium_memzero(data.data(), N); }
};
using Key = Secret<64>;
inline Bytes length(size_t size) {
    Bytes b;
    while (size >= 128) {
        b.push_back(uint8_t(size) | 128);
        size >>= 7;
    }
    b.push_back(uint8_t(size));
    return b;
}
inline void add(Bytes &dest, View data) {
    auto prefix = length(data.size());
    dest.insert(dest.end(), prefix.begin(), prefix.end());
    dest.insert(dest.end(), data.begin(), data.end());
}
class Hash {
    crypto_hash_sha512_state state{};

  public:
    Hash() { crypto_hash_sha512_init(&state); }
    Hash(const Hash &) = delete;
    ~Hash() { sodium_memzero(&state, sizeof state); }
    void raw(View bytes) {
        if (!bytes.empty())
            crypto_hash_sha512_update(&state, bytes.data(), bytes.size());
    }
    void part(View bytes) {
        raw(length(bytes.size()));
        raw(bytes);
    }
    void finish(Key &result) { crypto_hash_sha512_final(&state, result.data.data()); }
};
enum class Role { initiator, responder };
class Exchange {
    Secret<32> scalar;
    Share own{};
    Bytes sid;
    bool used = false;
    void start(View prs, View ci) {
        require(!prs.empty() && prs.size() <= 4096 && !ci.empty() && ci.size() <= 4096 && !sid.empty() &&
                sid.size() <= 256);
        auto label = view("CPace255");
        const size_t n = label.size() + length(label.size()).size() + prs.size() + length(prs.size()).size();
        Hash gen;
        gen.part(label);
        gen.part(prs);
        gen.part(Bytes(n < 127 ? 127 - n : 0));
        gen.part(ci);
        gen.part(sid);
        Key uniform;
        gen.finish(uniform);
        // from_uniform maps using Elligator2 and clears the cofactor. With
        // clamped X25519 scalar k, [k/8]([8]G) has exactly the required u
        // coordinate. The sign selected for Edwards x does not affect u.
        Secret<32> base, quotient, point;
        require(crypto_core_ed25519_from_uniform(base.data.data(), uniform.data.data()) == 0);
        scalar.data[0] &= 248;
        scalar.data[31] = (scalar.data[31] & 127) | 64;
        for (size_t i = 0; i < 32; ++i)
            quotient.data[i] = uint8_t((scalar.data[i] >> 3) | (i == 31 ? 0 : scalar.data[i + 1] << 5));
        require(crypto_scalarmult_ed25519_noclamp(point.data.data(), quotient.data.data(),
                                                  base.data.data()) == 0);
        require(crypto_sign_ed25519_pk_to_curve25519(own.data(), point.data.data()) == 0);
    }

  public:
    Exchange(View prs, View ci, View session) : sid(session.begin(), session.end()) {
        randombytes_buf(scalar.data.data(), scalar.data.size());
        start(prs, ci);
    }
#ifdef AD_VECTOR_TEST
    Exchange(View prs, View ci, View session, View seed) : sid(session.begin(), session.end()) {
        require(seed.size() == 32);
        std::copy(seed.begin(), seed.end(), scalar.data.begin());
        start(prs, ci);
    }
#endif
    const Share &share() const { return own; }
    void finish(Key &key, Role role, View peer, View localAd = {}, View peerAd = {}) {
        require(!used);
        used = true;
        require(peer.size() == 32 && localAd.size() <= 4096 && peerAd.size() <= 4096 && !equal(peer, own));
        Secret<32> shared;
        require(crypto_scalarmult_curve25519(shared.data.data(), scalar.data.data(), peer.data()) == 0);
        scalar.clear();
        Hash hash;
        hash.part(view("CPace255_ISK"));
        hash.part(sid);
        hash.part(shared.data);
        if (role == Role::initiator) {
            hash.part(own);
            hash.part(localAd);
            hash.part(peer);
            hash.part(peerAd);
        } else {
            hash.part(peer);
            hash.part(peerAd);
            hash.part(own);
            hash.part(localAd);
        }
        hash.finish(key);
    }
};
inline void confirmation(Key &result, Role speaker, const Key &key, View ci) {
    Hash hash;
    hash.raw(view(speaker == Role::initiator ? "ankidesk-cpace-initiator" : "ankidesk-cpace-responder"));
    hash.raw(key.data);
    hash.raw(ci);
    hash.finish(result);
}
inline bool uuid(std::string_view value) {
    if (value.size() != 36)
        return false;
    for (size_t i = 0; i < 36; ++i) {
        char c = value[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-')
                return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    }
    return true;
}
inline std::string fingerprint(std::string_view raw) {
    require(raw.size() == 95);
    std::string normalized(raw);
    for (size_t i = 0; i < raw.size(); i++) {
        char &c = normalized[i];
        if (i % 3 == 2) {
            require(c == ':');
            continue;
        }
        if (c >= 'A' && c <= 'F')
            c = char(c - 'A' + 'a');
        require((c >= 'a' && c <= 'f') || (c >= '0' && c <= '9'));
    }
    return normalized;
}
// Never derive the permitted count from an incoming offer. The ordinary data
// and single-video entry points below retain their exact original limits.
inline std::string scopedFingerprint(std::string_view sdp, unsigned permittedTracks) {
    require(permittedTracks <= 8);
    require(!sdp.empty() && sdp.size() <= 65536 && sdp.find('\0') == std::string_view::npos);
    std::string digest;
    unsigned media = 0, pictures = 0;
    constexpr std::string_view prefix = "a=fingerprint:sha-256 ";
    while (!sdp.empty()) {
        auto end = sdp.find('\n');
        auto line = sdp.substr(0, end);
        if (line.ends_with('\r'))
            line.remove_suffix(1);
        require(line.find('\r') == std::string_view::npos);
        if (line.starts_with("m=")) {
            if (line.starts_with("m=application "))
                ++media;
            else if (permittedTracks && line.starts_with("m=video "))
                ++pictures;
            else
                throw Invalid{};
        }
        if (line.starts_with("a=fingerprint:")) {
            require(line.starts_with(prefix));
            auto fp = fingerprint(line.substr(prefix.size()));
            require(digest.empty() || digest == fp);
            digest = fp;
        }
        if (end == std::string_view::npos)
            break;
        sdp.remove_prefix(end + 1);
    }
    require(media == 1 && pictures == permittedTracks && !digest.empty());
    return digest;
}
inline std::string descriptionFingerprint(std::string_view sdp, bool video) {
    return scopedFingerprint(sdp, video ? 1u : 0u);
}
inline std::string dataFingerprint(std::string_view sdp) { return descriptionFingerprint(sdp, false); }
struct Binding {
    std::string session;
    Bytes ci;
    enum class Purpose { desktop, file };
    Binding(Purpose scope, std::string_view id, std::string_view controller, std::string_view host,
            std::string_view initiatorFp, std::string_view responderFp) {
        require(uuid(id) && uuid(controller) && uuid(host) && controller != host);
        auto first = fingerprint(initiatorFp), second = fingerprint(responderFp);
        require(first != second);
        if (scope == Purpose::file)
            session = "file-stream:";
        session.append(id);
        add(ci, view(session));
        add(ci, view(controller));
        add(ci, view(host));
        add(ci, view(first));
        add(ci, view(second));
    }
};
// The account secret is single-use. Only a successful mutual proof permits a
// peer to submit an offer for a separate, explicit destination approval.
template <class Channel>
void authenticateFile(Channel &wire, Role role, const Binding &binding, Secret<32> &secret) {
    require(binding.session.starts_with("file-stream:") &&
            !sodium_is_zero(secret.data.data(), secret.data.size()));
    Exchange exchange(secret.data, binding.ci, view(binding.session));
    secret.clear();
    wire.send(exchange.share());
    auto peer = wire.receive();
    Key key;
    exchange.finish(key, role, peer);
    Key own, expected;
    confirmation(own, role, key, binding.ci);
    confirmation(expected, role == Role::initiator ? Role::responder : Role::initiator, key, binding.ci);
    key.clear();
    wire.send(own.data);
    auto proof = wire.receive();
    bool ok = equal(proof, expected.data);
    sodium_memzero(proof.data(), proof.size());
    require(ok);
}
} // namespace ad::auth
