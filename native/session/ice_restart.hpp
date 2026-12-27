#pragma once
#include "control.hpp"
#include <chrono>
#include <optional>
#include <vector>

namespace ad::control::ice {
// A restart changes the ICE transport, never the DTLS party, the capture grant,
// an m-line, its media direction, or the selected track/codec. Compare with the
// description on this very connection, not with a layout proposed by the peer.
inline void validate(View before, View after, View fingerprint, unsigned screens, bool offer) {
    require(screens >= 1 && screens <= 3 && auth::scopedFingerprint(before, screens) == fingerprint &&
            auth::scopedFingerprint(after, screens) == fingerprint);
    struct Shape {
        std::vector<View> identity;
        View ufrag, password;
        unsigned mids = 0, directions = 0, users = 0, passwords = 0;
        bool media = false, explicitDataDirection = false;
    };
    auto parse = [&](View sdp) {
        Shape shape;
        bool video = false, direction = false, mid = false, user = false, password = false;
        auto credential = [](View &known, View value, bool &seen, unsigned min) {
            require(!seen && value.size() >= min && value.size() <= 256 &&
                    value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+/") ==
                        value.npos && (known.empty() || known == value));
            known = value;
            seen = true;
        };
        while (!sdp.empty()) {
            auto end = sdp.find('\n');
            auto line = sdp.substr(0, end);
            sdp.remove_prefix(end == sdp.npos ? sdp.size() : end + 1);
            if (line.ends_with('\r'))
                line.remove_suffix(1);
            if (line.starts_with("m=")) {
                if (shape.media)
                    require(mid && user && password && (direction == video));
                shape.media = true;
                video = line.starts_with("m=video ");
                auto rest = line.substr(video ? 8 : 14);
                auto port = rest.find(' ');
                require(port && port <= 5 && rest.front() != '0' &&
                        rest.substr(0, port).find_first_not_of("0123456789") == rest.npos);
                rest.remove_prefix(port);
                require(video ? rest.starts_with(" UDP/TLS/RTP/SAVPF ")
                              : rest == " UDP/DTLS/SCTP webrtc-datachannel");
                shape.identity.push_back(rest);
                direction = mid = user = password = false;
            } else if (line.starts_with("a=ice-ufrag:")) {
                require(shape.media);
                credential(shape.ufrag, line.substr(12), user, 4);
                ++shape.users;
            } else if (line.starts_with("a=ice-pwd:")) {
                require(shape.media);
                credential(shape.password, line.substr(10), password, 22);
                ++shape.passwords;
            } else if (line == "a=sendonly" || line == "a=recvonly" || line == "a=inactive" ||
                       line == "a=sendrecv") {
                // libdatachannel explicitly marks the SCTP section bidirectional.
                // WebRTC may omit this default. Neither can change it on restart.
                if (!video) {
                    require(shape.media && !shape.explicitDataDirection && line == "a=sendrecv");
                    shape.explicitDataDirection = true;
                    shape.identity.push_back(line);
                    continue;
                }
                require(!direction && line == (offer ? "a=sendonly" : "a=recvonly"));
                direction = true;
                ++shape.directions;
            } else if (line.starts_with("a=mid:") || line.starts_with("a=msid:") ||
                       line.starts_with("a=group:") || line.starts_with("a=setup:") ||
                       line.starts_with("a=sctp-port:") || line.starts_with("a=max-message-size:") ||
                       line.starts_with("a=rtpmap:") ||
                       line.starts_with("a=fmtp:") || line.starts_with("a=ssrc:") ||
                       line.starts_with("a=ssrc-group:") || line.starts_with("a=rid:") ||
                       line.starts_with("a=simulcast:") || line.starts_with("a=extmap:")) {
                if (line.starts_with("a=mid:")) {
                    require(shape.media && !mid && line.size() > 6);
                    mid = true;
                    ++shape.mids;
                }
                shape.identity.push_back(line);
            }
            require(shape.identity.size() <= 512);
        }
        require(mid && user && password && direction == video &&
                shape.mids == screens + 1 && shape.directions == screens &&
                shape.users == screens + 1 && shape.passwords == screens + 1);
        return shape;
    };
    auto prior = parse(before), next = parse(after);
    require(prior.identity == next.identity && prior.ufrag != next.ufrag && prior.password != next.password);
}

// Only the existing, verified Agent pair has this single-session key. Never
// send media descriptions or TURN credentials in the clear through the hub.
class Envelope {
    static constexpr View prefix = "AnkiDesk/ice/1:";
    static constexpr size_t nonceSize = crypto_aead_xchacha20poly1305_ietf_NPUBBYTES;
    static constexpr size_t overhead = nonceSize + crypto_aead_xchacha20poly1305_ietf_ABYTES;
    static constexpr int encoding = sodium_base64_VARIANT_URLSAFE_NO_PADDING;
    static Bytes associated(View sid, bool offer) {
        require(auth::uuid(sid));
        return Bytes(prefix) + data(1, sid) + number(2, offer ? 1 : 2);
    }

  public:
    auth::Secret<32> key;
    bool enabled() const { return !sodium_is_zero(key.data.data(), key.data.size()); }
    Bytes seal(View sid, bool offer, uint64_t revision, View sdp) const {
        require(enabled() && revision && !sdp.empty() && sdp.size() <= 65536);
        auto aad = associated(sid, offer), plain = number(1, revision) + data(2, sdp);
        auth::Bytes bytes(plain.size() + overhead);
        randombytes_buf(bytes.data(), nonceSize);
        require(crypto_aead_xchacha20poly1305_ietf_encrypt(bytes.data() + nonceSize, nullptr,
                    auth::view(plain).data(), plain.size(), auth::view(aad).data(), aad.size(), nullptr,
                    bytes.data(), key.data.data()) == 0);
        Bytes text(sodium_base64_encoded_len(bytes.size(), encoding), '\0');
        require(sodium_bin2base64(text.data(), text.size(), bytes.data(), bytes.size(), encoding));
        text.pop_back();
        return Bytes(prefix) + text;
    }
    std::pair<uint64_t, Bytes> open(View sid, bool offer, View text) const {
        require(enabled() && text.starts_with(prefix) && text.size() <= 90000);
        auto aad = associated(sid, offer);
        text.remove_prefix(prefix.size());
        auth::Bytes bytes(text.size());
        size_t size = 0;
        require(sodium_base642bin(bytes.data(), bytes.size(), text.data(), text.size(), nullptr, &size,
                                  nullptr, encoding) == 0 && size > overhead);
        Bytes plain(size - overhead, '\0');
        require(crypto_aead_xchacha20poly1305_ietf_decrypt(reinterpret_cast<unsigned char *>(plain.data()),
                    nullptr, nullptr, bytes.data() + nonceSize, size - nonceSize, auth::view(aad).data(),
                    aad.size(), bytes.data(), key.data.data()) == 0);
        auto revision = single(plain, 0, 1).value;
        auto sdp = single(plain, 2, 2).bytes;
        require(revision && !sdp.empty() && sdp.size() <= 65536 && plain == number(1, revision) + data(2, sdp));
        return {revision, Bytes(sdp)};
    }
};

// Only the Host (the existing video offerer) initiates. Keep one bounded
// exchange per outage. A retry is the same sealed packet, not a second SDP
// operation. This matters while either signed WSS connection is rejoining.
class Restart {
    using Time = std::chrono::steady_clock::time_point;
    Time earliest{}, retry{};
    uint64_t revision = 0;
    bool started = false, gotRemote = false, published = false;
    Bytes outgoing, incoming;

  public:
    Envelope envelope;
    void resetHold(Time now) {
        earliest = now + std::chrono::milliseconds(3600);
        retry = Time{};
        started = gotRemote = published = false;
        outgoing.clear();
        incoming.clear();
    }
    bool begin(Time now) {
        if (!envelope.enabled() || now < earliest || started || revision == UINT64_MAX)
            return false;
        started = true;
        return true;
    }
    void publish(View sid, bool host, View sdp) {
        require(started && !published && host != gotRemote && (!host || revision != UINT64_MAX));
        if (host)
            ++revision;
        outgoing = envelope.seal(sid, host, revision, sdp);
        published = true;
    }
    View pending(Time now) {
        if (outgoing.empty() || now < retry)
            return {};
        retry = now + std::chrono::seconds(1);
        return outgoing;
    }
    std::optional<Bytes> receive(View sid, bool host, View text) {
        if (gotRemote && incoming == text)
            return {};
        auto [seq, sdp] = envelope.open(sid, !host, text);
        if (seq < revision || (seq == revision && (!host || !started || gotRemote)))
            return {};
        if (host) {
            require(started && !outgoing.empty() && seq == revision);
            outgoing.clear();
        } else {
            require(!started && seq == revision + 1);
            revision = seq;
            started = true;
        }
        gotRemote = true;
        incoming = text;
        return sdp;
    }
};
} // namespace ad::control::ice
