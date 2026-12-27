#include "../media/display_geometry.hpp"
#include <array>
#include <cassert>
#include <iostream>
using namespace ad::display;
static void reject(auto f) {
    try {
        f();
    } catch (const std::invalid_argument &) {
        return;
    }
    assert(false);
}
static void checkMapping(Bounds desk, Bounds screen) {
    for (int i = 0; i <= std::max(screen.w, screen.h); ++i) {
        int x = std::min(i, screen.w - 1), y = std::min(i, screen.h - 1);
        auto [u, v] = desk.absolute(screen, float(x) / (screen.w - 1), float(y) / (screen.h - 1));
        assert(u >= 0 && u <= 65535 && v >= 0 && v <= 65535);
        assert((int64_t(u) * desk.w >> 16) + desk.x == screen.x + x);
        assert((int64_t(v) * desk.h >> 16) + desk.y == screen.y + y);
    }
}
// Texture is 4x2. Supply explicit expected row-major indices for each
// orientation, independent of the production inverse transform.
static void verify(Rotation rot, unsigned w, unsigned h, std::array<unsigned, 8> expected) {
    DesktopPixels source(w, h, rot);
    assert(source.textureWidth() == 4 && source.textureHeight() == 2);
    for (unsigned pitch : {16, 64, 20}) {
        std::vector<uint8_t> bgra(2 * pitch, 255);
        for (int i = 0; i < 8; i++) {
            auto p = bgra.data() + pitch * (i / 4) + 4 * (i % 4);
            p[0] = p[1] = 0;
            p[2] = 32 * i;
        }
        std::vector<uint8_t> result(12);
        source.nv12(bgra, pitch, result, w, h);
        for (unsigned i = 0; i < expected.size(); i++) {
            int r = 32 * expected[i];
            assert(result[i] == 16 + ((47 * r + 128) >> 8));
            if (!(((i / w) | (i % w)) & 1)) {
                int pos = 8 + i / w / 2 * w + i % w;
                assert(result[pos] == 128 + ((-26 * r + 128) >> 8));
                assert(result[pos + 1] == 128 + ((112 * r + 128) >> 8));
            }
        }
        std::array<uint8_t, 6> scaled;
        source.nv12(bgra, pitch, scaled, 2, 2);
        assert(scaled[0] == result[0] && scaled[1] == result[w - 1] && scaled[2] == result[8 - w] &&
               scaled[3] == result[7]);
        reject([&] { source.nv12(bgra, 15, result, w, h); });
        reject([&] { source.nv12(bgra, pitch, scaled, w, h); });
        reject([&] { source.nv12(bgra, pitch, result, 1, 8); });
        bgra.pop_back();
        reject([&] { source.nv12(bgra, pitch, result, w, h); });
    }
}
// Compare all planes against the scalar conversion with mixed colors,
// pitch changes, odd source padding and widths that end inside a SIMD group.
static void verifyColor() {
    for (unsigned w : {2u, 14u, 18u, 64u, 854u, 1920u}) {
        const unsigned h = w == 1920 ? 1080 : 42;
        DesktopPixels source(w, h, Rotation::upright);
        for (unsigned padding : {7u, 0u, 128u}) {
            const size_t pitch = w * 4 + padding;
            std::vector<uint8_t> src(pitch * h);
            uint32_t seed = 13;
            for (auto &v : src) {
                seed = seed * 1664525u + 1013904223u;
                v = uint8_t(seed >> 24);
            }
            for (unsigned width : {w, std::max(2u, w - 2), w}) {
                const unsigned height = (padding && width == w) ? h - 2 : h;
                std::vector<uint8_t> actual(width * height * 3 / 2), expected(actual.size());
                source.nv12(src, pitch, actual, width, height);
                for (unsigned y = 0; y < height; ++y) {
                    const auto sy = std::lround(double(y) * (h - 1) / (height - 1));
                    for (unsigned x = 0; x < width; ++x) {
                        const auto sx = std::lround(double(x) * (w - 1) / (width - 1));
                        auto *pixel = src.data() + sy * pitch + sx * 4;
                        int b = pixel[0], g = pixel[1], r = pixel[2];
                        expected[y * width + x] = 16 + ((47 * r + 157 * g + 16 * b + 128) >> 8);
                        if (!((x | y) & 1)) {
                            auto uv = (height + y / 2) * width + x;
                            expected[uv] = 128 + ((-26 * r - 87 * g + 112 * b + 128) >> 8);
                            expected[uv + 1] = 128 + ((112 * r - 102 * g - 10 * b + 128) >> 8);
                        }
                    }
                }
                assert(actual == expected);
            }
        }
    }
}
int main() {
    verifyColor();
    Bounds desk{-1080, -1440, 4920, 3600};
    for (Bounds screen :
         {Bounds{-1080, -75, 1080, 1920}, Bounds{0, 0, 3840, 2160}, Bounds{400, -1440, 2560, 1440}})
        checkMapping(desk, screen);
    checkMapping({-32768, -32768, 65536, 65536}, {-32768, -32768, 65536, 65536});
    assert(!desk.contains({-1081, -75, 1080, 1920}) && !desk.contains({0, 0, 3841, 2160}));
    assert(!desk.contains({INT32_MAX, INT32_MIN, 10, 10}));
    assert(!(Bounds{0, 0, 65537, 100}.valid()));
    reject([&] { desk.absolute(desk, NAN, 0); });
    reject([&] { desk.absolute(desk, 0, 1.01); });
    reject([&] { desk.absolute({1, 1, 0, 1}, 0, 0); });
    verify(Rotation::upright, 4, 2, {0, 1, 2, 3, 4, 5, 6, 7});
    verify(Rotation::right, 2, 4, {4, 0, 5, 1, 6, 2, 7, 3});
    verify(Rotation::inverted, 4, 2, {7, 6, 5, 4, 3, 2, 1, 0});
    verify(Rotation::left, 2, 4, {3, 7, 2, 6, 1, 5, 0, 4});
    reject([] { DesktopPixels(0, 12, Rotation::left); });
    reject([] { DesktopPixels(65537, 12, Rotation::right); });
    std::cout
        << "PASS virtual desktop mapping, negative origins, all rotations, pitched color NV12 and scaled corners\n";
}
