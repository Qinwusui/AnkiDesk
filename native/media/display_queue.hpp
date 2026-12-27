#pragma once
#include <cstdint>
#include <cstddef>
#include <utility>
#include <deque>
#include <span>
#include <vector>

namespace ad::media {
// The H.264 depacketizer produces one Annex B access unit per callback. Once
// a reference was dropped, do not forward dependent pictures to the decoder.
inline bool containsIDR(std::span<const uint8_t> frame) {
    unsigned zeros = 0;
    for (size_t i = 0; i + 1 < frame.size(); ++i) {
        if (frame[i] == 1 && zeros >= 2 && (frame[i + 1] & 0x9f) == 5)
            return true;
        zeros = frame[i] == 0 ? zeros + 1 : 0;
    }
    return false;
}
class DisplayQueue {
    using Buffer = std::vector<uint8_t>;
    std::deque<Buffer> items;
    bool h264 = false, waitForIdr = false;

  public:
    enum Result { queued, dropped, reset };
    bool waiting() const { return waitForIdr; }
    void protectReferences() { h264 = true; }
    void resetForDisplay() {
        items.clear();
        protectReferences();
        waitForIdr = true;
    }
    Result push(std::span<const uint8_t> data) {
        const bool overflow = items.size() >= 6;
        if (overflow) {
            items.clear();
            waitForIdr = h264;
        }
        if (waitForIdr) {
            if (!containsIDR(data))
                return overflow ? reset : dropped;
            waitForIdr = false;
        }
        items.emplace_back(data.begin(), data.end());
        return overflow ? reset : queued;
    }
    Buffer pop() {
        if (items.empty())
            return {};
        auto next = std::move(items.front());
        items.pop_front();
        return next;
    }
};
} // namespace ad::media
