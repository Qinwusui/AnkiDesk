#pragma once
#include "cpace.hpp"
#include "../agent/signal.hpp"

namespace ad::control::video {
// Bits describe usable WebRTC factories for this direction, not marketing
// specifications. Hardware bits are an OS capability hint, never a promise.
enum Codec : unsigned { automatic = 0, avc = 1, hevc = 2, vp8 = 3, av1 = 4 };
constexpr unsigned bit(unsigned codec) { return codec >= avc && codec <= av1 ? 1u << (codec - 1) : 0; }
constexpr unsigned all = 15, software = bit(vp8) | bit(av1);
inline const char *name(unsigned c) {
    switch (c) {
    case avc:
        return "H264";
    case hevc:
        return "HEVC";
    case vp8:
        return "VP8";
    case av1:
        return "AV1";
    default:
        return "";
    }
}
struct Capabilities {
    unsigned mask = 0, accelerated = 0;
    bool valid() const { return mask && !(mask & ~all) && !(accelerated & ~mask); }
    Capabilities restricted(bool softwareOnly) const {
        auth::require(valid());
        // The pinned macOS WebRTC library supplies libvpx and libaom/dav1d
        // for these formats. Do not silently re-enable VideoToolbox.
        if (softwareOnly)
            return {mask & software, 0};
        return *this;
    }
    unsigned pack() const {
        auth::require(valid());
        return mask | (accelerated << 4);
    }
    static Capabilities unpack(uint64_t value) {
        auth::require(value <= 255);
        Capabilities caps{unsigned(value & 15), unsigned(value >> 4)};
        auth::require(caps.valid());
        return caps;
    }
};
struct Request {
    Capabilities decoder;
    unsigned prefer = automatic;
    bool softwareOnly = false;
    unsigned pack() const {
        auth::require(prefer <= av1 &&
                      (!softwareOnly || (!(decoder.mask & ~software) && !decoder.accelerated &&
                                         (!prefer || (bit(prefer) & software)))));
        return decoder.pack() | (prefer << 8) | (unsigned(softwareOnly) << 11);
    }
    static Request unpack(uint64_t value) {
        auth::require(value < 4096);
        Request request{Capabilities::unpack(value & 255), unsigned(value >> 8) & 7, bool(value & 2048)};
        auth::require(request.pack() == value);
        return request;
    }
};
inline unsigned select(Request viewer, Capabilities host) {
    viewer.pack();
    auth::require(host.valid());
    unsigned common = host.mask & viewer.decoder.mask;
    auth::require(common != 0);
    if (common & bit(viewer.prefer))
        return viewer.prefer;
    // Prefer acceleration at both ends, then at the sender. Keep H.264
    // ahead at equal cost; choose VP8 before a software-only AV1 encoder.
    for (auto tier : {common & host.accelerated & viewer.decoder.accelerated, common & host.accelerated,
                      common & viewer.decoder.accelerated, common})
        for (auto option : {avc, hevc, vp8, av1})
            if (tier & bit(option))
                return option;
    throw auth::Invalid{};
}
inline wire::Bytes answer(Capabilities encoder) {
    return wire::data(1, "AnkiDesk/video-codecs/1") + wire::number(2, encoder.pack());
}
inline Capabilities readAnswer(wire::View input) {
    auth::require(input.size() <= 40);
    auto host = Capabilities::unpack(wire::single(input, 0, 2).value);
    auth::require(answer(host) == input);
    return host;
}
} // namespace ad::control::video
