#define AD_PATTERN_ONLY 1
#include "marker_readback.hpp"
#include <cassert>
#include <iostream>
#include <stdexcept>
using namespace std::chrono_literals;

int main() {
    fixture::MarkerReadback readback;
    auto now = std::chrono::steady_clock::time_point{};
    unsigned copies = 0, reads = 0, releases = 0, busy = 0;
    bool mapped = false, fault = false, late = false;
    auto sample = [&](uint32_t marker) {
        return readback.read(
            [&] { return now; },
            [&] { assert(!mapped && releases == copies); ++copies; },
            [&] {
                assert(!mapped && copies == releases + 1);
                if (busy) {
                    --busy;
                    return false;
                }
                if (late)
                    now += 65ms;
                return mapped = true;
            },
            [&] { assert(mapped); ++releases; mapped = false; },
            [&] {
                assert(mapped);
                ++reads;
                if (fault)
                    throw std::runtime_error("invalid row");
                return marker;
            },
            [&] { now += 1ms; });
    };
    busy = 4;
    assert(sample(5) == 5 && reads == 1 && !mapped);
    busy = 67;
    assert(!sample(6) && busy == 2 && copies == 2 && reads == 1);
    assert(!sample(7) && !sample(8) && copies == 2 && reads == 1);
    assert(sample(9) == 9 && reads == 2 && releases == 3); // late 6 never attributed to 9
    late = true;
    assert(!sample(10) && reads == 2 && releases == 4 && !mapped);
    late = false;
    assert(sample(0) == 0 && reads == 3); // bad marker != unsubmitted frame
    fault = true;
    try {
        sample(11);
        assert(false);
    } catch (const std::runtime_error &) {
        assert(!mapped && releases == copies);
    }
    std::cout << "PASS bounded marker readback: busy, stale, late, zero marker and exceptional unmap\n";
}
