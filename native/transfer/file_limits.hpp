#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ad::transfer {
// All limits use payload bytes/second. Zero means that this particular
// constraint is disabled, not that the task should stop. At five concurrent
// transfers the minimum share still allows a 12-frame ACK within 16 s.
struct FileLimits {
    uint64_t upload = 0, download = 0;
    static constexpr uint64_t minRate = 64 * 1024, maxRate = 1024ull * 1024 * 1024;
    static constexpr bool valid(uint64_t value) { return !value || (value >= minRate && value <= maxRate); }
    static constexpr uint64_t tighter(uint64_t a, uint64_t b) { return !a ? b : !b ? a : std::min(a, b); }
};
// Max-min fair allocation. A task with a smaller manual cap leaves its unused
// share for the others. Input order follows the Agent's stable per-peer slots.
inline std::vector<uint64_t> shares(uint64_t total, std::vector<uint64_t> caps) {
    if (!total || caps.empty())
        return caps;
    std::vector<size_t> ordered;
    for (size_t i = 0; i < caps.size(); ++i)
        ordered.push_back(i);
    std::stable_sort(ordered.begin(), ordered.end(),
                     [&](auto a, auto b) { return caps[a] && (!caps[b] || caps[a] < caps[b]); });
    size_t remaining = caps.size();
    for (auto i : ordered) {
        uint64_t fair = total / remaining--;
        caps[i] = caps[i] ? std::min(caps[i], fair) : fair;
        total -= caps[i];
    }
    return caps;
}
} // namespace ad::transfer
