#pragma once
#include "../session/display_session.hpp"
#include "../session/input.hpp"
#include "viewport.hpp"
namespace ad::display {
// Coordinates refer to the rect containing the complete approved topology.
// Gaps between displays stay black and are not clamped into another screen.
class StitchedDisplay {
    control::DisplayLayout layout;
    unsigned width = 0, height = 0;
    unsigned current = 0;
    input::Position last{};
    unsigned forwardedButtons = 0;

  public:
    explicit StitchedDisplay(control::DisplayLayout slots) : layout(std::move(slots)) {
        control::validateLayout(layout, unsigned(layout.size()));
        for (auto s : layout) {
            width = std::max(width, s.x + s.w);
            height = std::max(height, s.y + s.h);
        }
    }
    Point size() const { return {double(width), double(height)}; }
    Rect area(unsigned index, Rect canvas) const {
        const auto &s = layout.at(index);
        return {canvas.x + canvas.w * s.x / width, canvas.y + canvas.h * s.y / height, canvas.w * s.w / width,
                canvas.h * s.h / height};
    }
    bool locate(input::Position &p) {
        input::validate(p);
        double x = std::min(std::nextafter(double(width), 0.), double(p.x) * width),
               y = std::min(std::nextafter(double(height), 0.), double(p.y) * height);
        for (unsigned i = 0; i < layout.size(); ++i) {
            const auto &s = layout[i];
            if (x < s.x || y < s.y || x >= s.x + s.w || y >= s.y + s.h)
                continue;
            p = {float((x - s.x) / s.w), float((y - s.y) / s.h)};
            last = p;
            current = i;
            return true;
        }
        return false;
    }
    // Keep key and text events on the most recent screen. The Host separately
    // checks keyboard focus. Never drop an UP when the pointer is over a gap.
    bool route(const input::Frame &frame, auto send) {
        auto event = input::decode(frame.pointer, frame.bytes);
        if (auto m = std::get_if<input::Move>(&event)) {
            if (!locate(m->point))
                return true;
        } else if (auto b = std::get_if<input::Button>(&event)) {
            // A press in a gap is local only. Its release, even on a valid
            // screen, must not switch keyboard targets or unpair a Host UP.
            const auto bit = 1u << b->button;
            if (bool(forwardedButtons & bit) == b->down)
                return true;
            if (!locate(b->point)) {
                if (b->down)
                    return true;
                b->point = last;
            }
            if (!send(current, input::encode(event)))
                return false;
            forwardedButtons ^= bit;
            return true;
        } else if (auto wheel = std::get_if<input::Wheel>(&event)) {
            if (!locate(wheel->point))
                return true;
        }
        return send(current, input::encode(event));
    }
};
} // namespace ad::display
