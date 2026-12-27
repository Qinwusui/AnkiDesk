#pragma once
#ifndef AD_PATTERN_ONLY
#error Readback is for isolated synthetic frames only
#endif
#include <chrono>
#include <cstdint>
#include <optional>

namespace fixture {
// Exactly one outstanding probe copy per decoder. Never present or attribute
// a late marker to a different frame. Map is nonblocking and returns false
// only for GPU backpressure. API errors propagate to the decoder as before.
class MarkerReadback {
    bool pending = false;

  public:
    std::optional<uint32_t> read(auto now, auto copy, auto tryMap, auto unmap, auto inspect, auto wait) {
        // Keep the measurement bounded independently of the 350 ms flight
        // guard. A 4K surface copy may itself span most of a 30 Hz interval.
        const auto end = now() + std::chrono::milliseconds(65);
        if (pending) {
            if (!tryMap())
                return {};
            unmap(); // a previous frame missed its measurement deadline
            pending = false;
        }
        copy();
        pending = true;
        for (;;) {
            if (now() >= end)
                return {};
            if (tryMap()) {
                pending = false;
                struct Release {
                    decltype(unmap) &release;
                    ~Release() { release(); }
                } guard{unmap};
                if (now() >= end)
                    return {};
                return inspect();
            }
            wait();
        }
    }
};
} // namespace fixture
