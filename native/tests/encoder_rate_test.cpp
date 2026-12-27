#include "../media/encoder_rate.hpp"
#include <cassert>
#include <iostream>

int main() {
    using video::EncoderRate;
    EncoderRate rate(7000);
    unsigned writes = 0, resets = 0;
    bool selected = false, supportsChange = false;
    auto set = [&](unsigned kbps, bool asynchronous) {
        rate.change(kbps, asynchronous,
                    [&](unsigned bits) {
                        ++writes;
                        assert(bits == kbps * 1000 && bits == rate.bits(1920, 1080, 30));
                        return supportsChange;
                    },
                    [&](bool hardware) {
                        ++resets;
                        selected = hardware;
                    });
    };
    set(7000, true); // initial negotiation must not call SetValue
    assert(!writes && !resets && rate.bits(1920, 1080, 30) == 7000000);
    set(4000, true); // first output not seen; still retry the selected hardware path
    assert(writes == 1 && resets == 1 && selected);
    set(2700, false); // software after real hardware failure
    assert(writes == 2 && resets == 2 && !selected);
    supportsChange = true;
    set(500, false);
    set(40000, false);
    assert(writes == 4 && resets == 2 && rate.bits(1920, 1080, 30) == 40000000);
    for (unsigned invalid : {1u, 499u, 40001u, ~0u}) {
        try {
            set(invalid, true);
            assert(false);
        } catch (const std::invalid_argument &) {
            assert(writes == 4 && resets == 2 && rate.bits(1920, 1080, 30) == 40000000);
        }
    }
    set(0, false);
    set(0, false);
    assert(writes == 4 && resets == 3 && !selected);
    assert(rate.bits(1920, 1080, 60) == 5000000);
    assert(rate.bits(3840, 2160, 30) == 18000000);
    assert(rate.bits(3840, 2160, 60) == 30000000);
    std::cout << "PASS encoder initial rate, fixed limits, live changes and backend selection before output\n";
}
