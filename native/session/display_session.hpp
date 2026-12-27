#pragma once
#include "cpace.hpp"
#include "../agent/signal.hpp"
#include <vector>

namespace ad::control {
// Logical points relative to the top-left of the selected layout only. No
// host monitor handle or unselected display metadata is transmitted.
struct DisplaySlot {
    unsigned x = 0, y = 0, w = 0, h = 0;
    bool operator==(const DisplaySlot &) const = default;
    bool valid() const {
        return x <= 65535 && y <= 65535 && w >= 16 && w <= 16384 && h >= 16 && h <= 16384 && x + w <= 65536 &&
               y + h <= 65536;
    }
    std::string encode() const {
        auth::require(valid());
        return (x ? wire::number(1, x) : "") + (y ? wire::number(2, y) : "") + wire::number(3, w) +
               wire::number(4, h);
    }
    static DisplaySlot parse(wire::View bytes) {
        unsigned values[4]{};
        wire::Reader r(bytes);
        while (auto f = r.next()) {
            auth::require(f->tag >= 1 && f->tag <= 4 && f->type == 0 && f->value <= 65535);
            values[f->tag - 1] = unsigned(f->value);
        }
        DisplaySlot slot{values[0], values[1], values[2], values[3]};
        auth::require(slot.encode() == bytes);
        return slot;
    }
};
using DisplayLayout = std::vector<DisplaySlot>;
inline void validateLayout(const DisplayLayout &layout, unsigned count) {
    auth::require(count >= 2 && count <= 3 && layout.size() == count);
    bool left = false, top = false;
    for (unsigned i = 0; i < count; ++i) {
        auto r = layout[i];
        auth::require(r.valid());
        left |= !r.x;
        top |= !r.y;
        for (unsigned j = 0; j < i; j++) {
            auto s = layout[j];
            auth::require(s.x + s.w <= r.x || r.x + r.w <= s.x || s.y + s.h <= r.y || r.y + r.h <= s.y);
        }
    }
    auth::require(left && top);
}
// Only the initiator can request a subset. There is one outstanding revision
// at a time. A stale or unacknowledged mask never enables input.
class DisplaySession {
    const bool host;
    unsigned all, serial = 0, pending = 0, active = 1;
    static std::string message(unsigned id, unsigned mask, bool ack) {
        return wire::data(12, wire::number(1, id) + wire::number(2, mask) + (ack ? wire::number(3, 1) : ""));
    }
    void validate(unsigned mask) const { auth::require(mask && !(mask & ~all)); }

  public:
    DisplaySession(bool hosting, unsigned count) : host(hosting) {
        auth::require(count == 2 || count == 3);
        all = (1u << count) - 1;
    }
    unsigned mask() const { return active; }
    bool waiting() const { return pending != 0; }
    unsigned revision() const { return serial; }
    std::string request(unsigned mask) {
        validate(mask);
        auth::require(!host && !waiting() && serial < UINT32_MAX && (mask != active || mask == all));
        pending = mask;
        return message(++serial, mask, false);
    }
    void read(wire::View payload) {
        auto id = wire::single(payload, 0, 1).value, bits = wire::single(payload, 0, 2).value;
        auth::require(id && id <= UINT32_MAX && bits && bits <= all &&
                      wire::data(12, payload) == message(unsigned(id), unsigned(bits), !host));
        if (host) {
            auth::require(!waiting() && serial < UINT32_MAX && id == serial + 1 &&
                          (bits != active || bits == all));
            ++serial;
            pending = unsigned(bits);
        } else {
            auth::require(waiting() && id == serial && pending == bits);
            active = pending;
            pending = 0;
        }
    }
    unsigned requested() const {
        auth::require(host && waiting());
        return pending;
    }
    std::string acknowledge() {
        active = requested();
        pending = 0;
        return message(serial, active, true);
    }
    // Slot+revision prefix lives inside the authenticated pulse envelope. In
    // particular, a delayed move from a previous opening of slot 1 is stale.
    static std::string inputHeader(unsigned revision, unsigned index) {
        auth::require(index < 3);
        return {char(index + 1), char(revision >> 24), char(revision >> 16), char(revision >> 8),
                char(revision)};
    }
    static bool decodeInput(wire::View &bytes, unsigned revision, unsigned mask, unsigned &slot) {
        if (bytes.size() <= 5 || uint8_t(bytes[0]) < 1 || uint8_t(bytes[0]) > 3)
            return false;
        slot = unsigned(uint8_t(bytes[0])) - 1;
        if (!(mask & (1u << slot)) || bytes.substr(0, 5) != inputHeader(revision, slot))
            return false;
        bytes.remove_prefix(5);
        return true;
    }
};
} // namespace ad::control
