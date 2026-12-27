#pragma once
#include <windows.h>
#include <cstdint>
#include <algorithm>
#include <stdexcept>

namespace video::ipc {
// Only NV12 pixels from this already-approved Host and corresponding Annex-B
// units cross the private, inherited mapping. No names, network, account,
// clipboard, screen capture, keyboard or remote commands in the codec worker.
constexpr size_t inputLimit = 1920 * 1080 * 3 / 2, outputLimit = 4 * 1024 * 1024;
constexpr uint32_t signature = 0x41444534;
struct Block {
    uint32_t magic, width, height, serial, fps, forceKey, completed, bytes, status, kbps, codecUs;
    // Writing the next slot overlaps the sole outstanding encode. The serial
    // selects the slot; the encoder cannot choose addresses or queue frames.
    uint32_t displayLane, reserved[4];
    unsigned char input[2][inputLimit];
    unsigned char output[outputLimit];
};
static_assert(sizeof(Block) == 2 * inputLimit + outputLimit + 16 * 4);
struct Handle {
    HANDLE value = nullptr;
    Handle() = default;
    Handle(const Handle &) = delete;
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
    }
    void set(HANDLE h) {
        if (!h || h == INVALID_HANDLE_VALUE)
            throw std::runtime_error("codec handle unavailable");
        value = h;
    }
};
struct Buffer {
    Block *data = nullptr;
    Buffer() = default;
    Buffer(const Buffer &) = delete;
    ~Buffer() {
        if (data)
            UnmapViewOfFile(data);
    }
    void bind(HANDLE mapping) {
        data =
            static_cast<Block *>(MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(Block)));
        if (!data)
            throw std::runtime_error("codec mapping unavailable");
    }
};
inline bool frameSize(uint32_t width, uint32_t height) {
    return width >= 16 && width <= 1920 && height >= 16 && height <= 1080 && !((width | height) & 1);
}
} // namespace video::ipc
