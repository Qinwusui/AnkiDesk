// ARM64-only codec companion for the Windows x64 Host under emulation.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "encode_shared.hpp"
#include <charconv>
#include <chrono>
#include <span>
#include <string_view>
#include <vector>
#include <iostream>
#include <memory>
namespace t {
using Bytes = std::vector<unsigned char>;
using View = std::span<const unsigned char>;
void require(bool ok) {
    if (!ok)
        throw std::runtime_error("invalid codec frame");
}
} // namespace t
#include "encoder_windows.hpp"
#include "screen_arm64.hpp"
using namespace video::ipc;
static HANDLE inherited(std::string_view s) {
    uintptr_t id = 0;
    auto [end, err] = std::from_chars(s.data(), s.data() + s.size(), id);
    DWORD flags = 0;
    auto handle = reinterpret_cast<HANDLE>(id);
    t::require(err == std::errc{} && end == s.data() + s.size() && id &&
               GetHandleInformation(handle, &flags) && (flags & HANDLE_FLAG_INHERIT));
    return handle;
}
int main(int argc, char **argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--worker-info") {
        std::cout << "native-arm64-nv12-encoder+screen-2.7.0" << std::endl;
        return 0;
    }
    if (argc != 4)
        return 64;
    try {
        auto memory = inherited(argv[1]), request = inherited(argv[2]), reply = inherited(argv[3]);
        Buffer map;
        map.bind(memory);
        auto &block = *map.data;
        const auto width = block.width, height = block.height;
        t::require(block.magic == signature && frameSize(width, height));
        const unsigned lane = block.displayLane;
        t::require(lane <= 1);
        video::Platform platform;
        // The native software path is intentional on the tested ARM device:
        // its hardware transform enumerates and accepts samples but produces
        // no frames. Do not claim acceleration from enumeration alone.
        std::unique_ptr<video::Encoder> encoder;
        std::unique_ptr<video::ScreenEncoder> screen;
        bool tryScreen = lane && width >= 320 && height >= 180;
        uint32_t expected = 1;
        while (WaitForSingleObject(request, 30000) == WAIT_OBJECT_0) {
            if (!block.serial)
                return 0;
            t::require(block.serial == expected && block.width == width && block.height == height &&
                       block.magic == signature);
            const auto rate = block.fps, kbps = block.kbps;
            t::require(block.displayLane == lane && rate && rate <= 30 && video::EncoderRate::valid(kbps));
            const auto before = std::chrono::steady_clock::now();
            std::span<unsigned char> pixels(block.input[(expected - 1) & 1], width * height * 3 / 2);
            block.bytes = 0;
            bool refresh = block.forceKey != 0;
            if (tryScreen) {
                try {
                    if (!screen || !screen->matches(rate, kbps)) {
                        screen.reset();
                        screen = std::make_unique<video::ScreenEncoder>(width, height, rate, kbps);
                    }
                    block.bytes = uint32_t(screen->encode(pixels, refresh, block.output));
                } catch (const std::exception &) {
                    // Never publish partial output or retry a failing backend.
                    // Switch at an IDR, keeping the same approved input slot.
                    screen.reset();
                    tryScreen = false;
                    refresh = true;
                }
            }
            if (!screen) {
                if (!encoder)
                    encoder = std::make_unique<video::Encoder>(width, height, false, rate, kbps);
                else {
                    encoder->setRate(rate);
                    encoder->setBitrate(kbps);
                }
                encoder->push(pixels, refresh, [&](t::View bytes) {
                    t::require(!bytes.empty() && bytes.size() <= outputLimit && !block.bytes);
                    memcpy(block.output, bytes.data(), bytes.size());
                    block.bytes = uint32_t(bytes.size());
                });
            }
            block.codecUs =
                unsigned(std::min<int64_t>(1000000, std::chrono::duration_cast<std::chrono::microseconds>(
                                                        std::chrono::steady_clock::now() - before)
                                                        .count()));
            block.status = screen ? 3 : 1;
            block.completed = expected++;
            t::require(SetEvent(reply));
        }
    } catch (...) {
        return 2;
    }
    return 0;
}
