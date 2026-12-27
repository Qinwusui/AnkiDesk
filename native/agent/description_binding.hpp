#pragma once
#include "signal.hpp"
#include "../session/cpace.hpp"
#include <array>
#include <string_view>

namespace ad::description {
// An explicitly approved desktop account grant may carry a fresh random
// session secret but no device-key challenge. Authenticate each initial SDP
// before handing it to a media process. This is NOT a device signature: the
// signaling service knows this secret. Never use it to confer trust, grant
// input, switch roles, restore leases, or authenticate a human password.
enum class Direction { offer, answer };
class Binding {
    static constexpr std::string_view marker = "a=x-ankidesk-account-binding:";
    static constexpr size_t hexSize = 2 * crypto_auth_BYTES;
    static constexpr size_t maxSize = 65536;
    const auth::Secret<32> &session;
    const std::string context;

    std::string tag(Direction direction, wire::View sdp) const {
        static_assert(crypto_kdf_KEYBYTES == 32 && crypto_kdf_CONTEXTBYTES == 8);
        auth::require(!sodium_is_zero(session.data.data(), session.data.size()) &&
                      sdp.size() <= maxSize - 4 - marker.size() - hexSize && sdp.find(marker) == sdp.npos);
        auth::dataFingerprint(sdp);
        auth::Secret<crypto_auth_KEYBYTES> key;
        auth::require(crypto_kdf_derive_from_key(key.data.data(), key.data.size(),
                                                direction == Direction::offer ? 1 : 2, "ADsdp001",
                                                session.data.data()) == 0);
        const auto input = context + wire::data(5, sdp);
        std::array<unsigned char, crypto_auth_BYTES> mac{};
        auth::require(crypto_auth(mac.data(), auth::view(input).data(), input.size(), key.data.data()) == 0);
        std::array<char, hexSize + 1> text{};
        sodium_bin2hex(text.data(), text.size(), mac.data(), mac.size());
        return {text.data(), hexSize};
    }

  public:
    Binding(const auth::Secret<32> &grant, wire::View user, wire::View viewer, wire::View host, wire::View sid)
        : session(grant), context("AnkiDesk/desktop/account-description/1:" + wire::data(1, user) +
                                  wire::data(2, viewer) + wire::data(3, host) + wire::data(4, sid)) {
        auth::require(auth::uuid(user) && auth::uuid(viewer) && auth::uuid(host) && viewer != host && auth::uuid(sid));
    }
    std::string seal(Direction direction, wire::View sdp) const {
        const auto proof = tag(direction, sdp);
        return std::string(sdp).append("\r\n").append(marker).append(proof).append("\r\n");
    }
    std::string open(Direction direction, wire::View sealed) const {
        auth::require(sealed.size() <= maxSize && sealed.ends_with("\r\n"));
        const auto pos = sealed.find(marker);
        auth::require(pos != sealed.npos && pos >= 2 && sealed.substr(pos-2, 2) == "\r\n" &&
                      sealed.size() - pos == marker.size() + hexSize + 2);
        const auto sdp = sealed.substr(0, pos-2);
        const auto proof = sealed.substr(pos + marker.size(), hexSize);
        const auto expected = tag(direction, sdp);
        auth::require(auth::equal(auth::view(proof), auth::view(expected)));
        return std::string(sdp);
    }
};
} // namespace ad::description
