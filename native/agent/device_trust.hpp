#pragma once
#include "signal.hpp"
#include "../session/cpace.hpp"
#include <array>
#include <string>

namespace ad::trust {
using Key = std::array<unsigned char, crypto_sign_PUBLICKEYBYTES>;
struct Grant {
    Key key{};
    bool control = false;
};
inline std::string optionalField(wire::View data, unsigned tag, size_t length) {
    std::string value;
    wire::Reader fields(data);
    while (auto f = fields.next())
        if (f->tag == tag) {
            auth::require(value.empty() && f->type == 2 && f->bytes.size() == length);
            value = f->bytes;
        }
    return value;
}
inline Key publicKey(wire::View invitation) {
    Key result{};
    auto value = optionalField(invitation, 3, result.size());
    if (!value.empty()) {
        std::copy(value.begin(), value.end(), result.begin());
        auth::require(crypto_core_ed25519_is_valid_point(result.data()) == 1);
    }
    return result;
}
inline bool present(const Key &key) { return !sodium_is_zero(key.data(), key.size()); }
inline std::string challenge() {
    std::string n(32, '\0');
    randombytes_buf(n.data(), n.size());
    return n;
}
// Distinct from the 32-byte WSS signature. Bind *all* offer bytes, both
// identities, account, direction, lease and the fresh host contribution.
inline std::string transcript(wire::View user, wire::View viewer, wire::View host, wire::View sid,
                              wire::View nonce, wire::View sdp) {
    auth::require(auth::uuid(user) && auth::uuid(viewer) && auth::uuid(host) && viewer != host &&
                  auth::uuid(sid));
    auth::require(nonce.size() == 32 &&
                  !sodium_is_zero(reinterpret_cast<const unsigned char *>(nonce.data()), 32));
    auth::dataFingerprint(sdp);
    return "AnkiDesk/desktop/signed-offer/v1:" + wire::data(1, user) + wire::data(2, viewer) +
           wire::data(3, host) + wire::data(4, sid) + wire::data(5, nonce) + wire::data(6, sdp);
}
inline std::string sign(const Key &seed, wire::View message) {
    auth::Secret<crypto_sign_SECRETKEYBYTES> secret;
    Key pub{};
    auth::require(crypto_sign_seed_keypair(pub.data(), secret.data.data(), seed.data()) == 0);
    std::string sig(crypto_sign_BYTES, '\0');
    auth::require(crypto_sign_detached(reinterpret_cast<unsigned char *>(sig.data()), nullptr,
                                       reinterpret_cast<const unsigned char *>(message.data()),
                                       message.size(), secret.data.data()) == 0);
    return sig;
}
inline void verify(const Key &pub, wire::View message, wire::View sig) {
    auth::require(sig.size() == crypto_sign_BYTES && present(pub) &&
                  crypto_sign_verify_detached(reinterpret_cast<const unsigned char *>(sig.data()),
                                              reinterpret_cast<const unsigned char *>(message.data()),
                                              message.size(), pub.data()) == 0);
}
} // namespace ad::trust
