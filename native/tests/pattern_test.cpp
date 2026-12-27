#include "../transfer/send.hpp"
#include <cstring>
#include <cassert>
#include <iostream>
namespace t = ad::transfer;
#include "pattern_windows.hpp"
int main() {
    Share pattern;
    for (unsigned height : {720, 1080, 1440, 2160}) {
        const unsigned width = height * 16 / 9;
        pattern.resize(width, height);
        t::Bytes actual(size_t(width) * height * 3 / 2, 0);
        for (unsigned tick : {0u, 1u, 27u, 59u, 128u, 65530u, UINT32_MAX}) {
            assert(pattern.next(tick, false, actual));
            t::Bytes expected(actual.size(), 128);
            for (unsigned y = 0; y < height; y++) {
                auto *row = expected.data() + width * y;
                memset(row, 106, width);
                memset(row + 128 + (tick * 12) % (width - 400), 182, 210);
                if (y < 80)
                    memset(row, 48 + 16 * (tick % 10), 80);
                if (y >= 128 && y < height - 100)
                    for (unsigned x = 400; x < width - 128; x += 16)
                        memset(row + x, 46 + ((x >> 4) * 23 + (y >> 4) * 37 + tick * 7) % 157, 14);
            }
            assert(actual == expected);
        }
    }
    pattern.resize(1920, 1080);
    t::Bytes sample(1920 * 1080 * 3 / 2);
    for (unsigned display = 0; display < 3; ++display) {
        pattern.display = int(display);
        for (unsigned tick : {0u, 4095u, 4096u, 65535u}) {
            assert(pattern.next(tick, false, sample));
            auto row = sample.data() + 32 * 1920;
            assert(row[592] == 40 + 72 * display && row[96] == 225 && row[128] == 28);
            unsigned value = 0, inverse = 0;
            for (unsigned i = 0; i < 12; i++) {
                value |= unsigned(row[168 + i * 32] > 128) << i;
                inverse |= unsigned(row[184 + i * 32] > 128) << i;
            }
            assert((value ^ inverse) == 4095 && value == (tick & 4095));
        }
    }
    std::cout << "PASS identical NV12 source frames at all four sizes, including tick wrap\n";
}
