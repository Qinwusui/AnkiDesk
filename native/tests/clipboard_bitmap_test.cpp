#include "../media/clipboard_bitmap.hpp"
#include <cassert>
#include <iostream>

namespace bm = ad::exchange::bitmap;
namespace png = ad::exchange::png;
static void reject(auto action) {
    try {
        action();
        assert(false);
    } catch (const ad::transfer::Interrupted &) {
    }
}
int main() {
    assert(png::bounded(8192, 2048) && !png::bounded(8193, 1) && !png::bounded(4097, 4096));
    assert(png::fitsAndroid({4096, 2048, 0}) && png::fitsAndroid({3840, 2160, 0}));
    assert(!png::fitsAndroid({4097, 1, 0}) && !png::fitsAndroid({1, 4097, 0}));
    assert(!png::fitsAndroid({4096, 2049, 0}) && !png::fitsAndroid({0, 0, 0}));
    reject([] { bm::dibV5(0, 0); });
    reject([] { bm::dibV5(4096, 4097); });
    auto v5 = bm::dibV5(2, 1);
    bm::put(v5, 124, 0x00123456);
    bm::put(v5, 128, 0x80765432);
    auto alpha = bm::readDib(v5);
    assert(alpha.width == 2 && alpha.height == 1 && bm::word(alpha.pixels, 0) == 0x00123456 &&
           bm::word(alpha.pixels, 4) == 0x80765432);
    for (size_t n = 0; n < v5.size(); ++n)
        reject([&] { bm::readDib(bm::View(v5).first(n)); });
    reject([&] { bm::word(v5, SIZE_MAX); });
    reject([&] { bm::put(v5, SIZE_MAX, 0); });
    auto invalid = [&](size_t pos, uint32_t value) {
        auto dib = v5;
        bm::put(dib, pos, value);
        reject([&] { bm::readDib(dib); });
    };
    invalid(0, 123);             // unsupported header
    invalid(4, 0xffffffffu);     // negative width
    invalid(8, 0x80000000u);     // INT_MIN, no signed negation
    invalid(8, 0);
    invalid(12, 32u << 16);      // zero planes
    invalid(12, 1 | 16u << 16);
    invalid(16, 1);              // compressed
    invalid(20, 7);              // wrong data size
    invalid(32, 1);              // color table
    invalid(40, 0xff);           // nonstandard channel order
    invalid(52, 0xffff0000u);    // overlapping alpha mask
    invalid(112, 124);           // external profile
    invalid(116, 1);
    auto external = v5;
    bm::put(external, 0, 40);
    external.erase(external.begin() + 52, external.begin() + 124);
    auto rgb = bm::readDib(external);
    assert(bm::word(rgb.pixels, 0) == 0xff123456 && bm::word(rgb.pixels, 4) == 0xff765432);
    external.resize(51);
    reject([&] { bm::readDib(external); });
    bm::Bytes dib(48);
    bm::put(dib, 0, 40);
    bm::put(dib, 4, 1);
    bm::put(dib, 8, 2);
    bm::put(dib, 12, 1 | 24u << 16);
    bm::put(dib, 40, 0x778899aa); // final byte is padding, not alpha
    bm::put(dib, 44, 0x00112233);
    auto bottom = bm::readDib(dib);
    assert(bm::word(bottom.pixels, 0) == 0xff112233 && bm::word(bottom.pixels, 4) == 0xff8899aa);
    bm::put(dib, 8, 0u - 2);
    bm::put(dib, 12, 1 | 32u << 16);
    auto top = bm::readDib(dib);
    assert(bm::word(top.pixels, 0) == 0xff8899aa && bm::word(top.pixels, 4) == 0xff112233);
    std::cout << "PASS bounded DIB: row order, padding, alpha, masks, profiles, dimensions and truncation\n";
}
