#include "../agent/device_trust.hpp"
#include <cassert>
#include <iostream>
using namespace ad;
static void denied(auto fn) {
    try {
        fn();
        assert(false);
    } catch (const auth::Invalid &) {
    } catch (const wire::Invalid &) {
    }
}
int main() {
    assert(sodium_init() >= 0);
    trust::Key seed{}, pub{};
    auth::Secret<crypto_sign_SECRETKEYBYTES> secret;
    randombytes_buf(seed.data(), seed.size());
    assert(crypto_sign_seed_keypair(pub.data(), secret.data.data(), seed.data()) == 0);
    const std::string bytes(reinterpret_cast<const char *>(pub.data()), pub.size());
    auto field = wire::data(3, bytes);
    assert(trust::publicKey(field) == pub && !trust::present(trust::publicKey("")));
    denied([&] { trust::publicKey(field + field); });
    denied([&] { trust::publicKey(wire::number(3, 1)); });
    denied([&] { trust::publicKey(wire::data(3, bytes.substr(1))); });
    denied([&] { trust::publicKey(wire::data(3, std::string(32, 0))); });
    const std::string u = "00000000-0000-4000-8000-000000000001", v = "00000000-0000-4000-8000-000000000002",
                      h = "00000000-0000-4000-8000-000000000003", s = "00000000-0000-4000-8000-000000000004";
    std::string fp = "FA";
    for (int i = 1; i < 32; i++)
        fp += ":BC";
    auto sdp =
        "v=0\r\na=fingerprint:sha-256 " + fp + "\r\nm=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n";
    auto nonce = trust::challenge();
    auto message = trust::transcript(u, v, h, s, nonce, sdp);
    auto signature = trust::sign(seed, message);
    trust::verify(pub, message, signature);
    denied([&] { trust::verify(pub, message, signature.substr(1)); });
    denied([&] { trust::verify({}, message, signature); });
    for (auto other :
         {trust::transcript(v, v, h, s, nonce, sdp), trust::transcript(u, h, v, s, nonce, sdp),
          trust::transcript(u, v, h, u, nonce, sdp), trust::transcript(u, v, h, s, trust::challenge(), sdp),
          trust::transcript(u, v, h, s, nonce, sdp + "a=mid:0\r\n"),
          trust::transcript(u, v, h, s, nonce, std::string(sdp).replace(sdp.find("FA"), 2, "00"))})
        denied([&] { trust::verify(pub, other, signature); });
    denied([&] { trust::transcript(u, v, v, s, nonce, sdp); });
    denied([&] { trust::transcript(u, v, h, s, std::string(32, 0), sdp); });
    std::cout << "PASS signed offers: account, direction, nonce, session, exact SDP and key validation\n";
}
