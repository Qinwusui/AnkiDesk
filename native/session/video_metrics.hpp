#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

namespace ad::videoStats {
using Clock = std::chrono::steady_clock;
struct Counters {
    uint64_t frames = 0, bytes = 0;
    unsigned width = 0, height = 0;
    std::string codec, implementation;
    int rtt = -1;
    uint64_t packets = 0, lost = 0, codecMicros = 0;
    unsigned jitterMs = 0, availableKbps = 0;
    bool overloaded = false;
    int efficient = -1;
};
struct Rates {
    unsigned tenths, kbps;
    unsigned codecUs = 0, lossPermille = 0;
};
class Meter {
    Clock::time_point previous{};
    uint64_t frames = 0, bytes = 0, packets = 0, lost = 0, codecMicros = 0;
    bool started = false;

  public:
    void reset() { started = false; }
    std::optional<Rates> update(Clock::time_point now, const Counters &count) {
        if (!count.width || !count.height || count.width > 8192 || count.height > 8192 ||
            count.codec.empty()) {
            reset();
            return {};
        }
        const double dt = std::chrono::duration<double>(now - previous).count();
        if (started && dt >= 0 && dt < 0.95)
            return {};
        std::optional<Rates> result;
        if (started && dt >= 0.95 && dt <= 5 && count.frames >= frames && count.bytes >= bytes) {
            const double fps10 = double(count.frames - frames) * 10 / dt;
            const double kbps = double(count.bytes - bytes) * .008 / dt;
            if (fps10 <= 2400 && kbps <= 2000000)
                result = Rates{unsigned(std::lround(fps10)), unsigned(std::lround(kbps))};
        }
        if (result && count.frames > frames && count.codecMicros >= codecMicros)
            result->codecUs = unsigned(
                std::min<uint64_t>(1000000, (count.codecMicros - codecMicros) / (count.frames - frames)));
        if (result && count.packets >= packets && count.lost > lost) {
            const double missing = double(count.lost - lost);
            result->lossPermille =
                unsigned(std::lround(1000 * missing / (double(count.packets - packets) + missing)));
        }
        lost = count.lost;
        packets = count.packets;
        codecMicros = count.codecMicros;
        previous = now;
        frames = count.frames;
        bytes = count.bytes;
        started = true;
        return result;
    }
};
} // namespace ad::videoStats
