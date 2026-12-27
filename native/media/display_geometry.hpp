#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ad::display {
// Half-open desktop rectangles. Origin may be negative. Never mix a logical
// (point) rectangle with a physical (pixel) virtual desktop.
struct Bounds {
    int32_t x, y, w, h;
    bool operator==(const Bounds &) const = default;
    bool valid() const {
        return w > 0 && h > 0 && w <= 65536 && h <= 65536 && int64_t(x) + w <= INT32_MAX &&
               int64_t(y) + h <= INT32_MAX;
    }
    bool contains(Bounds b) const {
        return valid() && b.valid() && b.x >= x && b.y >= y && b.x + b.w <= x + w && b.y + b.h <= y + h;
    }
    // Pick the center of the target pixel's absolute input interval, not the
    // boundary with the next display. At most 65536 addressable pixels per axis.
    std::pair<int32_t, int32_t> absolute(Bounds screen, double u, double v) const {
        if (!contains(screen) || !(u >= 0 && u <= 1 && v >= 0 && v <= 1))
            throw std::invalid_argument("display coordinates");
        auto axis = [](int offset, int extent, double value, int total) {
            int64_t pixel = offset + std::llround(value * (extent - 1));
            return int32_t(((2 * pixel + 1) * 32768) / total);
        };
        return {axis(screen.x - x, screen.w, u, w), axis(screen.y - y, screen.h, v, h)};
    }
};

enum class Rotation { upright, right, inverted, left };
// DXGI returns an unrotated, pitched BGRA texture. The user's upright
// coordinate space is also the one used by the input channel. Cache the
// inverse transform per axis: no division, branch or second image per pixel.
class DesktopPixels {
    unsigned w, h;
    Rotation rotation;
    std::vector<size_t> columns, rows;
    size_t stride = 0;
    bool portrait() const { return rotation == Rotation::right || rotation == Rotation::left; }
    static uint8_t clip(int n) { return uint8_t(std::clamp(n, 0, 255)); }
    static void offsets(std::vector<size_t> &into, unsigned count, unsigned extent, size_t step,
                        bool reverse) {
        into.resize(count);
        for (unsigned i = 0; i < count; i++) {
            const unsigned sample = unsigned((uint64_t(i) * (extent - 1) + (count - 1) / 2) / (count - 1));
            into[i] = (reverse ? extent - 1 - sample : sample) * step;
        }
    }

  public:
    DesktopPixels(unsigned width, unsigned height, Rotation r) : w(width), h(height), rotation(r) {
        if (w < 2 || h < 2 || w > 16384 || h > 16384 || r < Rotation::upright || r > Rotation::left)
            throw std::invalid_argument("display dimensions");
    }
    unsigned textureWidth() const { return portrait() ? h : w; }
    unsigned textureHeight() const { return portrait() ? w : h; }
    void nv12(std::span<const uint8_t> bgra, size_t pitch, std::span<uint8_t> output, unsigned width,
              unsigned height) {
        if (width < 2 || height < 2 || width > w || height > h || ((width | height) & 1) ||
            output.size() != size_t(width) * height * 3 / 2 || pitch < textureWidth() * 4 ||
            pitch > bgra.size() / textureHeight())
            throw std::invalid_argument("display buffer");
        // Most desktop sources are upright. Separate contiguous Y and UV
        // loops avoid random column lookups and allow SIMD on the hot path.
        // Preserve the original sampling rule (upper-left pixel of each 2x2)
        // and the exact integer rounding, including the last pair on a row.
        if (rotation == Rotation::upright && width == w) {
            if (rows.size() != height || pitch != stride) {
                offsets(rows, height, h, pitch, false);
                stride = pitch;
            }
            for (unsigned y = 0; y < height; ++y) {
                const auto *row = bgra.data() + rows[y];
                auto *luma = output.data() + y * width;
                for (unsigned x = 0; x < width; ++x) {
                    const auto *pixel = row + x * 4;
                    luma[x] = uint8_t(16 + ((47 * pixel[2] + 157 * pixel[1] + 16 * pixel[0] + 128) >> 8));
                }
                if (y & 1)
                    continue;
                auto *uv = output.data() + (height + y / 2) * width;
                for (unsigned x = 0; x < width; x += 2) {
                    const auto *pixel = row + x * 4;
                    const int r = pixel[2], g = pixel[1], b = pixel[0];
                    uv[x] = uint8_t(128 + ((-26 * r - 87 * g + 112 * b + 128) >> 8));
                    uv[x + 1] = uint8_t(128 + ((112 * r - 102 * g - 10 * b + 128) >> 8));
                }
            }
            return;
        }
        if (columns.size() != width || rows.size() != height || pitch != stride) {
            offsets(columns, width, w, portrait() ? pitch : 4,
                    rotation == Rotation::right || rotation == Rotation::inverted);
            offsets(rows, height, h, portrait() ? 4 : pitch,
                    rotation == Rotation::left || rotation == Rotation::inverted);
            stride = pitch;
        }
        for (unsigned y = 0; y < height; y++) {
            auto row = bgra.data() + rows[y];
            for (unsigned x = 0; x < width; x++) {
                auto p = row + columns[x];
                int b = p[0], g = p[1], r = p[2];
                output[y * width + x] = clip(16 + ((47 * r + 157 * g + 16 * b + 128) >> 8));
                if (!((x | y) & 1)) {
                    auto uv = output.data() + (height + y / 2) * width + x;
                    uv[0] = clip(128 + ((-26 * r - 87 * g + 112 * b + 128) >> 8));
                    uv[1] = clip(128 + ((112 * r - 102 * g - 10 * b + 128) >> 8));
                }
            }
        }
    }
};
} // namespace ad::display
