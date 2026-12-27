#pragma once
#include <stdexcept>

namespace video {
// The rate supplied at construction is part of the output media type, not a
// live change. A zero rate selects the fixed-profile ceiling for this source.
class EncoderRate {
    unsigned requested;
    static unsigned validate(unsigned kbps) {
        if (!valid(kbps))
            throw std::invalid_argument("invalid encoder bitrate");
        return kbps;
    }

  public:
    static bool valid(unsigned kbps) { return kbps == 0 || (kbps >= 500 && kbps <= 40000); }
    explicit EncoderRate(unsigned kbps = 0) : requested(validate(kbps)) {}
    unsigned bits(unsigned width, unsigned height, unsigned fps) const {
        if (requested)
            return requested * 1000;
        if (width * height <= 1920 * 1080)
            return 5000000;
        return fps > 30 ? 30000000 : 18000000;
    }
    // Rebuild the *selected* backend if a live change is unsupported. An
    // asynchronous transform may still be waiting for its first output.
    // Never reactivate hardware after a real fallback to software.
    void change(unsigned kbps, bool asynchronous, auto apply, auto rebuild) {
        if (requested == kbps)
            return;
        requested = validate(kbps);
        if (!requested || !apply(requested * 1000))
            rebuild(asynchronous);
    }
};
} // namespace video
