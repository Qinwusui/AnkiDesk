#pragma once
#include "../session/clipboard_png.hpp"
#include <cstring>

namespace ad::exchange::bitmap {
using transfer::Bytes;
using transfer::View;
using transfer::require;
// Uncompressed, top-down BGRA with straight alpha.
struct Image {
    uint32_t width, height;
    Bytes pixels;
};
constexpr size_t rawLimit = png::maxPixels * 4 + 4096;
inline uint32_t word(View v, size_t pos) {
    require(pos <= v.size() && v.size() - pos >= 4);
    return v[pos] | (uint32_t(v[pos+1]) << 8) | (uint32_t(v[pos+2]) << 16) | (uint32_t(v[pos+3]) << 24);
}
inline void put(Bytes &v, size_t pos, uint32_t value) {
    require(pos <= v.size() && v.size() - pos >= 4);
    for (unsigned i = 0; i < 4; ++i)
        v[pos+i] = uint8_t(value >> (8*i));
}
inline Image readDib(View dib) {
    require(dib.size() <= rawLimit);
    const auto header = word(dib, 0);
    require((header == 40 || header == 108 || header == 124) && dib.size() >= header);
    const auto width = word(dib, 4), rawHeight = word(dib, 8);
    const bool topDown = (rawHeight >> 31) != 0;
    const auto height = topDown ? 0u - rawHeight : rawHeight;
    require(png::bounded(width, height));
    const auto bits = word(dib, 12) >> 16, method = word(dib, 16);
    require((word(dib, 12) & 0xffff) == 1 && !word(dib, 32));
    require((method == 0 && (bits == 24 || bits == 32)) || (method == 3 && bits == 32));
    size_t start = header;
    bool alpha = false;
    if (method == 3) {
        require(word(dib, 40) == 0xff0000 && word(dib, 44) == 0xff00 && word(dib, 48) == 0xff);
        if (header == 40)
            start += 12;
        else {
            const auto mask = word(dib, 52);
            require(!mask || mask == 0xff000000u);
            alpha = mask != 0;
        }
    }
    // Never open linked profiles or infer a pixel offset from a profile.
    if (header == 124)
        require(!word(dib, 112) && !word(dib, 116));
    const size_t pitch = (size_t(width) * (bits / 8) + 3) & ~size_t(3);
    require(start <= dib.size() && pitch * height <= dib.size() - start &&
            (!word(dib, 20) || word(dib, 20) == pitch * height));
    Image out{width, height, Bytes(size_t(width) * height * 4)};
    for (uint32_t y = 0; y < height; ++y) {
        const auto *src = dib.data() + start + pitch * (topDown ? y : height - 1 - y);
        auto *dst = out.pixels.data() + size_t(y) * width * 4;
        if (bits == 32 && alpha) {
            memcpy(dst, src, width * 4);
            continue;
        }
        for (uint32_t x = 0; x < width; ++x, src += bits/8, dst += 4) {
            dst[0] = src[0];
            dst[1] = src[1];
            dst[2] = src[2];
            dst[3] = 255; // BI_RGB has no alpha, even when its unused byte is zero.
        }
    }
    return out;
}
inline Bytes dibV5(uint32_t width, uint32_t height) {
    require(png::bounded(width, height));
    const uint32_t size = width * height * 4;
    Bytes dib(124 + size, 0);
    put(dib, 0, 124);
    put(dib, 4, width);
    put(dib, 8, 0u - height);
    put(dib, 12, 1 | (32u << 16));
    put(dib, 16, 3); // BI_BITFIELDS
    put(dib, 20, size);
    put(dib, 40, 0xff0000);
    put(dib, 44, 0xff00);
    put(dib, 48, 0xff);
    put(dib, 52, 0xff000000u);
    put(dib, 56, 0x73524742); // LCS_sRGB
    put(dib, 108, 4); // LCS_GM_IMAGES
    return dib;
}
} // namespace ad::exchange::bitmap
