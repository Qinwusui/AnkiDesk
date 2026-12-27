#pragma once
#if !defined(AD_CLIPBOARD_IMAGE_TEST) || !defined(AD_PATTERN_ONLY) || !defined(AD_TEST_ORIGIN)
#error Synthetic clipboard image fixture is for isolated lab workers only
#endif
#include <filesystem>

// Generate distinct, opaque, incompressible samples on the two platforms.
// This path does not open the system clipboard or accept an input filename.
namespace ad::exchange::image_fixture {
constexpr unsigned width = 257, height = 193;
inline bool enabled() {
#ifdef __APPLE__
    const std::filesystem::path folder = "profile";
#else
    const auto *temp = std::getenv("TEMP");
    if (!temp)
        return false;
    const auto folder = std::filesystem::path(temp).parent_path();
#endif
    return std::filesystem::is_regular_file(folder / "fixture-board-image");
}
inline uint32_t pixel(unsigned i, bool mac) {
    uint32_t v = i + (mac ? 0x716247u : 0x69fe11u);
    v = (v ^ (v >> 16)) * 0x7feb352du;
    v = (v ^ (v >> 15)) * 0x846ca68bu;
    return 0xff000000u | (v ^ (v >> 16));
}
#ifdef __APPLE__
inline NSBitmapImageRep *pattern() {
    auto image = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:width pixelsHigh:height
                                                    bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
                                                   colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:width * 4
                                                     bitsPerPixel:32];
    require(image && image.bitmapData);
    for (unsigned i = 0; i < width * height; ++i) {
        const auto color = pixel(i, true);
        auto *p = image.bitmapData + i * 4;
        p[0] = uint8_t(color >> 16);
        p[1] = uint8_t(color >> 8);
        p[2] = uint8_t(color);
        p[3] = 255;
    }
    return image;
}
inline Content generated() {
    @autoreleasepool {
        auto tiff = pattern().TIFFRepresentation;
        auto blob = bitmap::encode(bitmap::decode(tiff, @"public.tiff"));
        require(blob.length > chunk && blob.length <= limit(1));
        auto p = static_cast<const unsigned char *>(blob.bytes);
        return {1, Bytes(p, p + blob.length)};
    }
}
inline bool verify(const Content &c) {
    @autoreleasepool {
        auto data = [NSData dataWithBytes:c.bytes.data() length:c.bytes.size()];
        auto image = bitmap::decode(data, @"public.png");
        if (c.kind != 1 || !image || image.pixelsWide != width || image.pixelsHigh != height ||
            image.bitsPerSample != 8 || image.samplesPerPixel < 3 || image.samplesPerPixel > 4)
            return false;
        for (unsigned i = 0; i < width * height; ++i) {
            NSUInteger sample[4] = {0, 0, 0, 255};
            [image getPixel:sample atX:i % width y:i / width];
            auto expected = pixel(i, false);
            if (sample[0] != uint8_t(expected >> 16) || sample[1] != uint8_t(expected >> 8) ||
                sample[2] != uint8_t(expected) || sample[3] != 255)
                return false;
        }
        return true;
    }
}
#else
inline Content generated() {
    auto dib = bitmap::dibV5(width, height);
    for (unsigned i = 0; i < width * height; ++i)
        bitmap::put(dib, 124 + i * 4, pixel(i, false));
    return {1, bitmap::encode(bitmap::readDib(dib))};
}
inline bool verify(const Content &c) {
    if (c.kind != 1)
        return false;
    auto dib = bitmap::decodeToDib(c.bytes);
    if (bitmap::word(dib, 4) != width || bitmap::word(dib, 8) != 0u - height)
        return false;
    for (unsigned i = 0; i < width * height; ++i)
        if (bitmap::word(dib, 124 + i * 4) != pixel(i, true))
            return false;
    return true;
}
#endif
} // namespace ad::exchange::image_fixture
