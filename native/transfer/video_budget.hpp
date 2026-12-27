#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>

namespace ad::transfer {
// Aggregate, local-only ceiling across concurrent outbound transfers. Remote
// messages cannot change the user's limit or independently increase this cap.
struct VideoPressure {
    unsigned streams = 0;
    int worstRtt = -1;
    bool interrupted = false, relay = false, memoryTight = false;
};
class VideoBudget {
    using Time = std::chrono::steady_clock::time_point;
    static constexpr uint64_t MiB = 1024 * 1024;
    uint64_t current = 0;
    Time raiseAt{};

  public:
    uint64_t update(VideoPressure pressure, unsigned senders, Time now) {
        if (!pressure.streams || !senders) {
            current = 0;
            raiseAt = {};
            return 0;
        }
        uint64_t target = pressure.interrupted || pressure.memoryTight || pressure.worstRtt >= 250 ? MiB / 4
                          : pressure.worstRtt >= 140                                               ? MiB / 2
                          : pressure.worstRtt >= 80 || pressure.relay                              ? MiB
                          : pressure.worstRtt < 0 || pressure.worstRtt >= 40                       ? 2 * MiB
                                                                                                   : 4 * MiB;
        target = std::max<uint64_t>(MiB / 4, target / std::min(pressure.streams, 4u));
        if (!current || target < current) {
            current = target;
            raiseAt = now + std::chrono::seconds(6);
        } else if (target == current)
            raiseAt = now + std::chrono::seconds(6);
        else if (now >= raiseAt) {
            current = std::min(target, current * 2);
            raiseAt = now + std::chrono::seconds(6);
        }
        return std::max<uint64_t>(32768, current / senders);
    }
    static uint64_t effective(uint64_t manual, uint64_t cap) {
        return manual && cap ? std::min(manual, cap) : manual ? manual : cap;
    }
};
} // namespace ad::transfer
