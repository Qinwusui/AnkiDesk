#pragma once
// No desktop capture APIs are linked into the Windows lab image.
struct Share {
    unsigned width, height;
    int display = -1;
    explicit Share(unsigned w = 1920, unsigned h = 1080) : width(w), height(h) {}
    bool pump() const { return true; }
    void resize(unsigned w, unsigned h) {
        t::require(w >= 640 && h >= 360 && w <= 3840 && h <= 2160);
        width = w;
        height = h;
    }
    bool next(unsigned tick, bool, std::span<unsigned char> pixels) {
        t::require(pixels.size() == size_t(width) * height * 3 / 2);
        memset(pixels.data() + width * height, 128, width * height / 2);
        for (unsigned y = 0; y < height; y++) {
            auto *row = pixels.data() + width * y;
            // Same pixels as the reference generator, but compute repeated
            // rows once. Emulated CPUs otherwise spend most of a frame here.
            if (y && y != 80 && y != height - 100 && (y < 128 || y >= height - 100 || (y & 15))) {
                memcpy(row, row - width, width);
                continue;
            }
            memset(row, 106, width);
            memset(row + 128 + (tick * 12) % (width - 400), 182, 210);
            if (y < 80)
                memset(row, 48 + 16 * (tick % 10), 80);
            if (y < 80 && display >= 0 && width >= 640) {
                memset(row + 560, 40 + 72 * display, 64);
                memset(row + 80, 225, 32);
                memset(row + 112, 28, 32);
                for (unsigned bit = 0; bit < 12; bit++) {
                    bool set = (tick & (1u << bit)) != 0;
                    memset(row + 160 + bit * 32, set ? 225 : 28, 16);
                    memset(row + 176 + bit * 32, set ? 28 : 225, 16);
                }
            }
            if (y >= 128 && y < height - 100)
                for (unsigned x = 400; x < width - 128; x += 16)
                    memset(row + x, 46 + ((x >> 4) * 23 + (y >> 4) * 37 + tick * 7) % 157, 14);
        }
        return true;
    }
};
