#pragma once
#include <array>
#include <cstdint>
#include <mutex>
#include <optional>

namespace ad::display {
// VideoToolbox returns a raw buffer; WebRTC normally restores the CVO metadata
// in its playout queue. The recovery preview needs the matching input angle
// before that queue drains. Never infer one from the last decoded picture.
class DecodedRotation {
    struct Entry {
        uint32_t stamp = 0;
        int degrees = 0;
        bool valid = false;
    };
    std::array<Entry, 64> pending{};
    std::size_t next = 0;
    std::optional<uint32_t> latest;
    std::mutex lock;

  public:
    void remember(uint32_t stamp, int degrees) {
        std::lock_guard guard(lock);
        for (auto &entry : pending)
            if (entry.valid && entry.stamp == stamp)
                entry.valid = false;
        bool known = degrees == 0 || degrees == 90 || degrees == 180 || degrees == 270;
        pending[next] = {stamp, degrees, known};
        next = (next + 1) % pending.size();
    }
    std::optional<int> take(uint32_t stamp) {
        std::lock_guard guard(lock);
        for (auto &entry : pending) {
            if (!entry.valid || entry.stamp != stamp)
                continue;
            entry.valid = false;
            // Only the side preview is latest-only. Pass every original
            // decoder callback to WebRTC, including a late or unmapped one.
            if (latest && (stamp == *latest || uint32_t(stamp - *latest) >= 0x80000000u))
                return {};
            latest = stamp;
            return entry.degrees;
        }
        return {};
    }
};
} // namespace ad::display
