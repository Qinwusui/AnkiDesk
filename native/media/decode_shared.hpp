#pragma once
#include <cstdint>
namespace video::decode {
// One bounded Annex B input per request. Decoded pixels stay on an unnamed
// composition surface, never in the IPC block. No peer-selected handles.
constexpr uint32_t signature = 0x41444431, limit = 4 * 1024 * 1024, burst = 32;
struct Block {
    uint32_t magic, maxWidth, maxHeight, serial, bytes, completed, count, width, height, elapsedUs, hidden;
    // Reserved in production. Only the synthetic build fills these on successful presentation.
    uint32_t markers[burst];
#ifdef AD_PATTERN_ONLY
    uint32_t testDelay, testStep, progress;
#endif
    unsigned char input[limit];
};
#ifdef AD_PATTERN_ONLY
static_assert(sizeof(Block) == (14 + burst) * 4 + limit);
#else
static_assert(sizeof(Block) == (11 + burst) * 4 + limit);
#endif
inline bool dimensions(uint32_t width, uint32_t height) {
    return width >= 2 && height >= 2 && !((width | height) & 1) && width <= 3840 && height <= 2160;
}
inline bool request(const Block &b, uint32_t serial, uint32_t w, uint32_t h) {
    return b.magic == signature && b.serial == serial && serial && b.bytes && b.bytes <= limit &&
           b.hidden <= 1 && b.maxWidth == w && b.maxHeight == h && dimensions(w, h);
}
inline bool response(const Block &b, uint32_t serial, uint32_t w, uint32_t h) {
    return request(b, serial, w, h) && b.completed == serial && b.elapsedUs <= 5000000 && b.count <= burst &&
           ((!b.count && !b.width && !b.height) ||
            (b.count && !b.hidden && dimensions(b.width, b.height) && b.width <= w && b.height <= h));
}
// Each inherited mapping has exactly one writer at a time. A progress
// poll never extends the absolute deadline, and another slot's reply cannot
// release the current mapping. Read the completed block only after the event.
class Flight {
    uint32_t serial = 0, bytes = 0;
    bool hidden = false;
    uint64_t deadline = 0;

  public:
    bool busy() const { return bytes != 0; }
    uint32_t begin(uint32_t length, bool hide, uint64_t now) {
        if (busy() || !length || length > limit || serial == UINT32_MAX)
            return 0;
        bytes = length;
        hidden = hide;
        deadline = now + (serial ? 350 : 2000);
        return ++serial;
    }
    bool expired(uint64_t now) const { return busy() && now >= deadline; }
    // Only an established, single-screen stream may drain one slow reply.
    // Never move the original deadline. A delayed reply is not a new picture.
    enum class State { pending, quarantine, timeout };
    State state(uint64_t now, bool single) const {
        if (!expired(now))
            return State::pending;
        if (single && serial > 1 && now - deadline < 650)
            return State::quarantine;
        return State::timeout;
    }
    bool accept(const Block &reply, uint32_t w, uint32_t h) {
        if (!busy() || !response(reply, serial, w, h) || reply.bytes != bytes ||
            reply.hidden != uint32_t(hidden))
            return false;
        bytes = 0;
        return true;
    }
};
} // namespace video::decode
