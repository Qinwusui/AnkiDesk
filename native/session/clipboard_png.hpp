#pragma once
#include "../transfer/send.hpp"

namespace ad::exchange::png {
using transfer::View;
using transfer::require;
constexpr size_t maxBytes = 4 * 1024 * 1024;
constexpr size_t maxPixels = 16777216;
inline bool bounded(uint32_t width, uint32_t height) {
    return width && height && width <= 8192 && height <= 8192 && uint64_t(width) * height <= maxPixels;
}
struct Image {
    uint32_t width, height;
    size_t bytes;
};
// Match Android ExchangePlatform.boundedPng. Kotlin acknowledges receipt
// before the system clipboard write, so do not propose a known oversize PNG.
inline bool fitsAndroid(const Image &image) {
    return image.width && image.height && image.width <= 4096 && image.height <= 4096 &&
           uint64_t(image.width) * image.height <= 8388608;
}
inline uint32_t crc(View bytes) {
    static constexpr auto table = [] {
        std::array<uint32_t, 256> values{};
        for (uint32_t i = 0; i < values.size(); ++i) {
            auto c = i;
            for (int n = 0; n < 8; ++n)
                c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0);
            values[i] = c;
        }
        return values;
    }();
    uint32_t result = 0xffffffff;
    for (auto b : bytes)
        result = table[(result ^ b) & 255] ^ (result >> 8);
    return ~result;
}
// Validate framing before any OS decoder is invoked. A local HGLOBAL may
// include allocator padding; only bytes through IEND ever cross the wire.
inline Image inspect(View data) {
    constexpr unsigned char signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
    require(data.size() >= 33 && std::equal(std::begin(signature), std::end(signature), data.begin()));
    data = data.first(std::min(data.size(), maxBytes));
    auto word = [&](size_t i) {
        const auto *p = data.data() + i;
        return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
    };
    const auto width = word(16), height = word(20);
    require(word(8) == 13 && word(12) == 0x49484452 && bounded(width, height));
    const unsigned depth = data[24], color = data[25];
    require((depth == 8 || depth == 16 || depth == 4 || depth == 2 || depth == 1) &&
            (color == 0 || (color == 3 && depth <= 8) ||
             ((color == 2 || color == 4 || color == 6) && depth >= 8)) &&
            data[26] == 0 && data[27] == 0 && data[28] <= 1);
    bool palette = false, body = false, ended = false;
    size_t payload = 0;
    for (size_t pos = 8, chunks = 0; chunks < 16384 && data.size() - pos >= 12; ++chunks) {
        const size_t size = word(pos);
        const auto type = word(pos + 4);
        require(size <= data.size() - pos - 12);
        require(crc(data.subspan(pos + 4, size + 4)) == word(pos + 8 + size));
        if (type == 0x49484452) { // IHDR
            require(pos == 8);
        } else if (type == 0x504c5445) { // PLTE
            require(!palette && !body && size && size <= 768 && size % 3 == 0 && color != 0 && color != 4);
            palette = true;
        } else if (type == 0x49444154) { // IDAT
            require(!ended && (color != 3 || palette));
            body = true;
            payload += size;
        } else if (type == 0x49454e44) { // IEND
            require(payload && !size);
            return {width, height, pos + 12};
        } else {
            // No unknown critical chunks or animations in a still-image offer.
            require((type & 0x20000000u) && type != 0x6163544c && type != 0x6663544c && type != 0x66644154);
            ended |= body;
        }
        pos += size + 12;
    }
    throw transfer::Interrupted("incomplete clipboard PNG");
}
} // namespace ad::exchange::png
