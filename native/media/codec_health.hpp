#pragma once
#include <array>
#include <atomic>
#include <cstdint>
namespace ad::media {
// One owner per worker. A framework may recreate its codec wrapper after an
// error; starting a replacement is not evidence of a successful decode.
class CodecFailures {
    std::array<std::atomic_uint, 4> strikes{};
    std::atomic_uint pending{0};

  public:
    void observe(unsigned codec, bool encoder, int64_t result, bool starting, bool fatal) {
        if (!codec || codec > strikes.size())
            return;
        auto &count = strikes[codec - 1];
        if (result >= 0) {
            if (!starting && result == 0)
                count = 0;
            return;
        }
        // An encoder error may be the last callback ever received. Isolated
        // decode errors, in contrast, can be caused by a damaged packet.
        if (encoder || starting || fatal || count.fetch_add(1) >= 2)
            pending.fetch_or(1u << (codec - 1));
    }
    bool take(unsigned codec) {
        if (!codec || codec > strikes.size())
            return false;
        const unsigned bit = 1u << (codec - 1);
        return pending.fetch_and(~bit) & bit;
    }
};
} // namespace ad::media
