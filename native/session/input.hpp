#pragma once
#include "../agent/signal.hpp"
#include <array>
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <variant>
#include <utility>
#include <vector>
// Session v1 wire format. Parsing is separate from authorization and from the
// local event sink. No OS APIs and no implicit grants in this layer.
namespace ad::input {
using namespace ad::wire;
struct Position {
    float x, y;
};
struct Move {
    uint64_t seq;
    Position point;
};
struct Button {
    unsigned button;
    bool down;
    Position point;
};
struct Wheel {
    float dx, dy;
    Position point;
};
struct Key {
    unsigned usage;
    bool down;
};
struct Touch {
    unsigned kind;
    Position from, to;
    unsigned duration;
};
struct Text {
    std::string content;
};
struct System {
    unsigned action;
};
using Event = std::variant<Move, Button, Wheel, Key, Touch, Text, System>;
inline void valid(bool ok) {
    if (!ok)
        throw Invalid{};
}
inline void unicode(View s, size_t limit = 4096) {
    valid(!s.empty() && s.size() <= limit);
    for (size_t i = 0; i < s.size();) {
        auto first = uint8_t(s[i++]);
        if (first < 128) {
            valid(first >= 32 || first == '\n' || first == '\t' || first == '\r');
            continue;
        }
        valid(first >= 0xc2 && first <= 0xf4);
        unsigned count = first < 0xe0 ? 1u : first < 0xf0 ? 2u : 3u;
        valid(count <= s.size() - i);
        uint32_t value = first & ((1u << (6 - count)) - 1);
        for (unsigned j = 0; j < count; ++j) {
            unsigned byte = uint8_t(s[i++]);
            valid((byte & 0xc0) == 0x80);
            value = (value << 6) | (byte & 63);
        }
        valid(value >= (count == 1   ? 128u
                        : count == 2 ? 2048u
                                     : 65536u) &&
              value <= 0x10ffff && !(value >= 0xd800 && value <= 0xdfff));
    }
}
inline void validate(Position p) { valid(p.x >= 0 && p.x <= 1 && p.y >= 0 && p.y <= 1); }
inline void validate(const Move &m) {
    valid(m.seq > 0 && m.seq <= INT64_MAX);
    validate(m.point);
}
inline void validate(const Button &b) {
    valid(b.button >= 1 && b.button <= 3);
    validate(b.point);
}
inline void validate(const Wheel &w) {
    valid(std::abs(w.dx) <= 4096 && std::abs(w.dy) <= 4096);
    validate(w.point);
}
inline void validate(const Key &k) {
    valid((k.usage >= 4 && k.usage <= 0x73) || (k.usage >= 0xe0 && k.usage <= 0xe7));
}
inline void validate(const Touch &t) {
    valid(t.kind >= 1 && t.kind <= 3 && t.duration <= 10000);
    validate(t.from);
    validate(t.to);
}
inline void validate(const Text &t) { unicode(t.content); }
inline void validate(const System &s) { valid(s.action >= 1 && s.action <= 4); }
inline Bytes scalar(unsigned tag, uint64_t v) { return v ? number(tag, v) : Bytes{}; }
inline Bytes fixed(unsigned tag, float v) {
    if (!v)
        return {};
    Bytes out = varint((tag << 3) | 5);
    auto bits = std::bit_cast<uint32_t>(v);
    for (int i = 0; i < 4; i++)
        out += char(bits >> (8 * i));
    return out;
}
inline Bytes point(unsigned tag, Position p) { return fixed(tag, p.x) + fixed(tag + 1, p.y); }
inline Bytes pack(const Move &m) { return scalar(1, m.seq) + point(2, m.point); }
inline Bytes pack(const Button &b) {
    return data(1, scalar(1, b.button) + scalar(2, b.down) + point(3, b.point));
}
inline Bytes pack(const Wheel &w) { return data(2, fixed(1, w.dx) + fixed(2, w.dy) + point(3, w.point)); }
inline Bytes pack(const Key &k) { return data(3, scalar(1, k.usage) + scalar(2, k.down)); }
inline Bytes pack(const Touch &t) {
    return data(4, scalar(1, t.kind) + point(2, t.from) + point(4, t.to) + scalar(6, t.duration));
}
inline Bytes pack(const Text &t) { return data(5, data(1, t.content)); }
inline Bytes pack(const System &s) { return data(6, scalar(1, s.action)); }
struct Frame {
    bool pointer;
    Bytes bytes;
};
inline Frame encode(const Event &event) {
    return {std::holds_alternative<Move>(event), std::visit(
                                                     [](const auto &e) {
                                                         validate(e);
                                                         return pack(e);
                                                     },
                                                     event)};
}
class Fields {
    std::array<Field, 7> fields{};

  public:
    explicit Fields(View value, View schema) {
        Reader r(value);
        while (auto field = r.next()) {
            valid(field->tag <= schema.size() && field->tag < fields.size() && !fields[field->tag].tag &&
                  unsigned(schema[field->tag - 1] - '0') == field->type);
            fields[field->tag] = *field;
        }
    }
    uint64_t seq() const { return fields[1].value; }
    unsigned integer(int i) const {
        valid(fields[i].value <= UINT32_MAX);
        return unsigned(fields[i].value);
    }
    bool down() const {
        valid(integer(2) < 2);
        return integer(2) != 0;
    }
    float real(int i) const {
        uint32_t bits = 0;
        unsigned shift = 0;
        for (unsigned char c : fields[i].bytes) {
            bits |= uint32_t(c) << shift;
            shift += 8;
        }
        return std::bit_cast<float>(bits);
    }
    Position at(int i) const { return {real(i), real(i + 1)}; }
};
inline Event decode(bool pointer, View bytes) {
    valid(!bytes.empty() && bytes.size() <= 4200);
    Event event;
    if (pointer) {
        Fields f(bytes, "055");
        event = Move{f.seq(), f.at(2)};
    } else {
        auto body = single(bytes, 2);
        switch (body.tag) {
        case 1: {
            Fields f(body.bytes, "0055");
            event = Button{f.integer(1), f.down(), f.at(3)};
            break;
        }
        case 2: {
            Fields f(body.bytes, "5555");
            event = Wheel{f.real(1), f.real(2), f.at(3)};
            break;
        }
        case 3: {
            Fields f(body.bytes, "00");
            event = Key{f.integer(1), f.down()};
            break;
        }
        case 4: {
            Fields f(body.bytes, "055550");
            event = Touch{f.integer(1), f.at(2), f.at(4), f.integer(6)};
            break;
        }
        case 5: {
            event = Text{std::string(single(body.bytes, 2, 1).bytes)};
            break;
        }
        case 6: {
            Fields f(body.bytes, "0");
            event = System{f.integer(1)};
            break;
        }
        default:
            throw Invalid{};
        }
    }
    std::visit([](const auto &e) { validate(e); }, event);
    return event;
}
struct Grant {
    bool pointer = false, keyboard = false, touch = false, text = false, system = false, secureAttention = false;
};
// Per-session state only. Release in reverse press order (keys before modifiers)
// on local revoke, focus loss, or transport loss. Never accept input in a viewer.
class Pressed {
    Grant grants;
    uint64_t lastMove = 0;
    std::vector<Event> held;
    Position last{0, 0};
    static bool matches(const Event &e, const Event &f) {
        if (auto k = std::get_if<Key>(&e))
            return std::holds_alternative<Key>(f) && std::get<Key>(f).usage == k->usage;
        if (auto b = std::get_if<Button>(&e))
            return std::holds_alternative<Button>(f) && std::get<Button>(f).button == b->button;
        return false;
    }

  public:
    explicit Pressed(Grant g = {}) : grants(g) {}
    bool accept(const Event &e) {
        std::visit([](const auto &v) { validate(v); }, e);
        bool down = false;
        if (auto m = std::get_if<Move>(&e)) {
            if (!grants.pointer || m->seq <= lastMove)
                return false;
            lastMove = m->seq;
            last = m->point;
            return true;
        } else if (auto b = std::get_if<Button>(&e)) {
            if (!grants.pointer)
                return false;
            down = b->down;
            last = b->point;
        } else if (auto k = std::get_if<Key>(&e)) {
            if (!grants.keyboard)
                return false;
            down = k->down;
        } else if (std::holds_alternative<Wheel>(e))
            return grants.pointer;
        else if (std::holds_alternative<Text>(e))
            return grants.text;
        else if (std::holds_alternative<Touch>(e))
            return grants.touch;
        else if (auto s = std::get_if<System>(&e))
            return s->action == 4 ? grants.secureAttention : grants.system;
        else
            return grants.system;
        auto it = std::find_if(held.begin(), held.end(), [&](const Event &v) { return matches(v, e); });
        if (down) {
            if (it != held.end())
                return std::holds_alternative<Key>(e);
            if (held.size() >= 32)
                return false;
            held.push_back(e);
        } else {
            if (it == held.end())
                return false;
            held.erase(it);
        }
        return true;
    }
    // Host delivery is distinct from outbound queuing: false means the
    // platform refused that press. Never synthesize an up for an unowned
    // key/button. A repeat does not add an entry, so retain its original down.
    bool deliverLocal(const Event &e, auto &sink) {
        const auto before = held.size();
        if (!accept(e))
            return true;
        try {
            if (sink(e, false))
                return true;
            if (held.size() > before)
                held.pop_back();
        } catch (...) {
            // An exception gives no guarantee that a down was not posted.
            // Keep it for the same fail-closed cleanup as a transport loss.
        }
        // An up has already been removed from held. Retry only that release,
        // never a press or text, before unwinding the remaining holds.
        if (held.size() < before)
            sink(e, true);
        return false;
    }
    std::vector<Event> revoke() {
        grants = {};
        std::vector<Event> result = std::move(held);
        held.clear();
        std::reverse(result.begin(), result.end());
        for (auto &e : result) {
            if (auto k = std::get_if<Key>(&e))
                k->down = false;
            else {
                auto &b = std::get<Button>(e);
                b.down = false;
                b.point = last;
            }
        }
        return result;
    }
};
} // namespace ad::input
