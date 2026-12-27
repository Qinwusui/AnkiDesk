// Test the very same static encoder and decoder as the Mac single-screen
// worker. Every decoded 12-bit value must match its input, not just change.
#include "../media/av1_encoder.hpp"
#include <dav1d/dav1d.h>
#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>
namespace {
using Encoder = ad::media::DesktopAv1;
using byte = unsigned char;
class Sink {
    Dav1dContext *ctx = nullptr;

  public:
    Sink() {
        Dav1dSettings cfg;
        dav1d_default_settings(&cfg);
        cfg.n_threads = 4;
        cfg.max_frame_delay = 1;
        cfg.frame_size_limit = 3840 * 2160;
        assert(dav1d_open(&ctx, &cfg) == 0);
    }
    ~Sink() { dav1d_close(&ctx); }
    Sink(const Sink &) = delete;
    void decode(std::span<const byte> data, auto inspect) {
        Dav1dData packet{};
        auto dest = dav1d_data_create(&packet, data.size());
        assert(dest);
        std::memcpy(dest, data.data(), data.size());
        assert(!dav1d_send_data(ctx, &packet));
        Dav1dPicture image{};
        assert(!dav1d_get_picture(ctx, &image));
        assert(image.p.bpc == 8 && image.p.layout == DAV1D_PIXEL_LAYOUT_I420);
        inspect(image);
        dav1d_picture_unref(&image);
    }
};
struct Pattern {
    int width, height, stride, uvStride;
    std::vector<byte> y, u, v;
    Pattern(int w, int h)
        : width(w), height(h), stride(w + 22), uvStride(w / 2 + 11), y(stride * h, 1),
          u(uvStride * h / 2, 96), v(uvStride * h / 2, 176) {}
    void fill(int index, bool detailed) {
        for (int n = 0; n < height; n++) {
            auto row = y.data() + stride * n;
            std::memset(row, 106, width);
            std::memset(row + 128 + (index * 12) % (width - 400), 182, 210);
            if (detailed && n > 128 && n < height - 100) {
                for (int x = 400; x < width - 128; x += 16)
                    std::memset(row + x, 46 + ((x >> 4) * 23 + (n >> 4) * 37 + index * 7) % 157, 14);
            }
            if (n >= 80)
                continue;
            std::memset(row, 48 + 16 * (index % 10), 80);
            std::memset(row + 80, 225, 32);
            std::memset(row + 112, 28, 32);
            for (int bit = 0; bit < 12; ++bit) {
                bool one = (index >> bit) & 1;
                std::memset(row + 160 + bit * 32, one ? 225 : 28, 16);
                std::memset(row + 176 + bit * 32, one ? 28 : 225, 16);
            }
        }
    }
    void check(const Dav1dPicture &picture, int index) const {
        assert(picture.p.w == width && picture.p.h == height);
        assert(picture.stride[0] >= width && picture.stride[1] >= width / 2);
        const auto row = static_cast<const byte *>(picture.data[0]) + 32 * picture.stride[0];
        assert(row[96] >= 180 && row[128] <= 72);
        int value = 0, inverse = 0;
        for (int bit = 0; bit < 12; ++bit) {
            value |= int(row[168 + 32 * bit] > 128) << bit;
            inverse |= int(row[184 + 32 * bit] > 128) << bit;
        }
        if (value != (index & 4095) || (value ^ inverse) != 4095) {
            std::cerr << "marker mismatch: " << width << "x" << height << " frame " << index << " got "
                      << value << " / " << (4095 ^ inverse) << std::endl;
            std::abort();
        }
        assert(std::abs(int(static_cast<const byte *>(picture.data[1])[picture.stride[1] * 27]) - 96) < 12);
        assert(std::abs(int(static_cast<const byte *>(picture.data[2])[picture.stride[1] * 27]) - 176) < 12);
    }
    bool push(Encoder &e, bool key, auto send) const {
        return e.encode(width, height, {y.data(), stride}, {u.data(), uvStride}, {v.data(), uvStride}, key,
                        send);
    }
};
} // namespace
int main() {
    Encoder encoder;
    Sink sink;
    auto reject = [](auto, bool, int) {
        assert(false);
        return false;
    };
    Pattern invalid(640, 360);
    assert(!invalid.push(encoder, false, reject));
    for (auto [w, h] : {std::pair{0u, 0u}, {639u, 360u}, {640u, 359u}, {3842u, 2160u}, {1920u, 2162u}})
        assert(!encoder.start(w, h, 8, 5000, 30, 56));
    assert(!encoder.start(640, 360, 8, 0, 30, 56) && !encoder.start(640, 360, 8, 4000, 61, 56));
    unsigned decoded = 0, keys = 0;
    for (auto [width, height] : {std::pair{1920, 1080}, {1280, 720}, {720, 1280}, {1920, 1080}}) {
        assert(encoder.start(width, height, 8, 5000, 30, 56));
        assert(!encoder.rate(45000, 30) && !encoder.rate(5000, 61));
        assert(!invalid.push(encoder, false, reject));
        assert(!encoder.encode(width, height, {invalid.y.data(), width - 1}, {}, {}, true, reject));
        assert(!encoder.encode(width, height, {nullptr, width}, {}, {}, true, reject));
        Encoder::Plane luma{invalid.y.data(), width};
        assert(!encoder.encode(width, height, luma, {nullptr, width / 2}, {}, true, reject));
        assert(!encoder.encode(width, height, luma, {invalid.u.data(), width / 2}, {invalid.v.data(), -1},
                               true, reject));
        Pattern input(width, height);
        for (int i = 0; i < 160; ++i) {
            const int index = 4080 + i;
            input.fill(index, i >= 80);
            if (i == 40) {
                assert(encoder.rate(0, 0) && encoder.suspended());
                assert(!input.push(encoder, false, reject));
                assert(encoder.rate(2600, 24) && !encoder.suspended());
            }
            if (i == 80)
                assert(encoder.rate(5000, 30));
            auto before = decoded;
            assert(input.push(encoder, i == 100, [&](auto data, bool key, int qp) {
                assert(!data.empty() && qp >= 0 && qp <= 255);
                if (i == 0 || i == 40 || i == 100)
                    assert(key);
                keys += key;
                sink.decode(data, [&](auto &pic) {
                    input.check(pic, index);
                    ++decoded;
                });
                return true;
            }));
            assert(decoded == before + 1);
        }
    }
    encoder.stop();
    encoder.stop();
    assert(!invalid.push(encoder, true, reject) && !encoder.rate(5000, 30));
    assert(decoded == 640 && keys >= 12);
    std::cout << "PASS libaom / dav1d " << decoded << " exact markers, " << keys
              << " refresh frames, padded YUV, portrait, size, target rate, pause and restart\n";
}
