// Native Media Foundation on ARM64. This helper receives no account, network,
// clipboard, capture or input handles. The parent owns the sole shared texture.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <charconv>
#include <chrono>
#include <iostream>
#include <span>
#include <string_view>
#include <stdexcept>
namespace t {
using View = std::span<const unsigned char>;
void require(bool ok) {
    if (!ok)
        throw std::runtime_error("invalid decoder block");
}
} // namespace t
#include "composition_decoder.hpp"
namespace {
HANDLE inherited(std::string_view s) {
    uintptr_t value = 0;
    auto [end, err] = std::from_chars(s.data(), s.data() + s.size(), value);
    DWORD flags = 0;
    auto handle = reinterpret_cast<HANDLE>(value);
    t::require(err == std::errc{} && end == s.data() + s.size() && value &&
               GetHandleInformation(handle, &flags) && (flags & HANDLE_FLAG_INHERIT));
    return handle;
}
void run(HANDLE memory, HANDLE request, HANDLE reply, HANDLE texture, HANDLE parent) {
    using namespace video;
    auto b = static_cast<decode::Block *>(
        MapViewOfFile(memory, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(decode::Block)));
    t::require(b != nullptr);
    struct Unmap {
        void *p;
        ~Unmap() { UnmapViewOfFile(p); }
    } unmap{b};
    const auto width = b->maxWidth, height = b->maxHeight;
    t::require(b->magic == decode::signature && decode::dimensions(width, height));
    Platform platform;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                            nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context));
    DecoderOutput output(texture, device.Get());
    Decoder decoder(device.Get());
    using Clock = std::chrono::steady_clock;
    uint32_t expected = 1;
    HANDLE handles[] = {parent, request};
    while (WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
        if (!b->serial)
            return;
        t::require(decode::request(*b, expected, width, height));
        const auto n = b->bytes;
        t::require(n && n <= decode::limit);
#ifdef AD_PATTERN_ONLY
        t::require((!b->testDelay || b->testDelay == 500 || b->testDelay == 1500) &&
                   b->testStep <= uint32_t(decode::lab::Step::reply));
        decode::lab::Progress progress(b->progress, b->testStep, b->testDelay);
        decode::lab::step(decode::lab::Step::prepare);
#endif
        const auto before = Clock::now();
        uint32_t count = 0;
        const bool hidden = b->hidden;
        b->width = b->height = 0;
        decoder.pushSurface({b->input, n}, [&](const Surface &frame) {
            t::require(frame.width() <= width && frame.height() <= height);
            if (hidden)
                return;
            t::require(count < decode::burst);
            if (!output.draw(frame, b->markers[count], width == 1920 && height == 1080))
                return;
            ++count;
            b->width = frame.width();
            b->height = frame.height();
        });
        b->elapsedUs =
            uint32_t(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - before).count());
        b->count = count;
#ifdef AD_PATTERN_ONLY
        decode::lab::step(decode::lab::Step::reply);
#endif
        b->completed = expected++;
        t::require(SetEvent(reply));
    }
}
} // namespace
int main(int argc, char **argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--worker-info") {
#ifdef AD_PATTERN_ONLY
        std::cout << "lab-arm64-nv12-decoder" << std::endl;
#else
        std::cout << "native-arm64-nv12-decoder" << std::endl;
#endif
        return 0;
    }
    if (argc != 6)
        return 64;
    try {
        run(inherited(argv[1]), inherited(argv[2]), inherited(argv[3]), inherited(argv[4]),
            inherited(argv[5]));
        return 0;
    } catch (const std::exception &) {
        return 2;
    }
}
