#pragma once
#include <algorithm>
#include <cstdint>

namespace ad {
// Local admission, not a quota imposed on the account or a claim of measured
// performance. Never force an established route to close or change its profile.
struct ViewBudget {
    unsigned mib = 1024, limit = 0; // Zero leaves admission entirely to the memory budget.
    bool valid() const { return mib >= 250 && mib <= 65536 && limit <= 99999; }
};
struct ViewUsage {
    uint64_t measured = 0, reserved = 0;
    unsigned count = 0;
    static uint64_t roundMiB(uint64_t bytes) { return (bytes >> 20) + ((bytes & 0xfffff) != 0); }
    static unsigned reserve(unsigned height) {
        return height <= 720 ? 100 : height <= 1080 ? 150 : height <= 1440 ? 205 : 300;
    }
    explicit ViewUsage(uint64_t agentBytes)
        : measured(roundMiB(agentBytes)), reserved(std::max<uint64_t>(measured, 40)) {}
    void add(unsigned height, uint64_t bytes, unsigned screens = 1) {
        ++count;
        auto used = roundMiB(bytes);
        measured += used;
        // Negotiating and minimized workers must still have room to warm up.
        reserved += std::max<uint64_t>(uint64_t(reserve(height)) * screens, used);
    }
    // Use measured pressure, not warm-up reserves. Hysteresis prevents a
    // renderer hovering around the threshold from toggling the sender rate.
    bool pressure(ViewBudget budget, bool previouslyTight) const {
        return count && measured * 100 >= uint64_t(budget.mib) * (previouslyTight ? 80 : 90);
    }
    const char *denial(ViewBudget budget, unsigned height, unsigned screens = 1) const {
        if (budget.limit && count >= budget.limit)
            return "count";
        if (reserved + uint64_t(reserve(height)) * screens > budget.mib)
            return "memory";
        return "";
    }
};
} // namespace ad
