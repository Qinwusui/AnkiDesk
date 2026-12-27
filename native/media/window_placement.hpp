#pragma once
#include "viewport.hpp"
#include <span>
namespace ad::display {
// Work areas have already excluded the taskbar/menu bar. All quantities use
// the target system's units (AppKit points or per-monitor-aware Win32 pixels).
// The origin may be above or to the left of the main screen.
inline std::optional<Rect> fitWindow(Rect work, Point video, Point decorations, double minWidth) {
    for (auto n : {work.x, work.y, work.w, work.h, video.x, video.y, decorations.x, decorations.y, minWidth})
        if (!std::isfinite(n) || std::abs(n) > 1048576)
            return {};
    if (work.w < 1 || work.h < 1 || video.x < 1 || video.y < 1 || decorations.x < 0 || decorations.y < 0 ||
        minWidth < 0)
        return {};
    auto available = Point{std::floor(work.w - decorations.x), std::floor(work.h - decorations.y)};
    if (available.x < 1 || available.y < 1)
        return {};
    double scale = std::min(available.x / video.x, available.y / video.y);
    // Keep the window controls reachable on portrait streams. The renderer
    // letterboxes the extra margin; it must never be mapped to remote input.
    auto width =
        std::clamp(std::floor(video.x * scale), std::min(available.x, std::max(minWidth, 1.)), available.x) +
        decorations.x;
    auto height = std::clamp(std::floor(video.y * scale), 1., available.y) + decorations.y;
    return Rect{work.x + std::floor((work.w - width) / 2), work.y + std::floor((work.h - height) / 2), width,
                height};
}
// Only use local desktop units within a snapshot. A negative origin is
// normal. Choose greatest visible area, then least distance; an unplugged
// monitor's handle, index or old DPI is never used as a destination.
inline bool validLocalRect(Rect r) {
    for (auto n : {r.x, r.y, r.w, r.h})
        if (!std::isfinite(n) || std::abs(n) > 1048576)
            return false;
    return r.w >= 1 && r.h >= 1;
}
inline std::optional<Rect> recoverWindow(Rect window, std::span<const Rect> workAreas) {
    if (!validLocalRect(window) || workAreas.empty() || workAreas.size() > 64)
        return {};
    Rect best{};
    double area = -1, distance = 0;
    for (Rect work : workAreas) {
        if (!validLocalRect(work))
            continue;
        auto dx = std::min(window.x + window.w, work.x + work.w) - std::max(window.x, work.x);
        auto dy = std::min(window.y + window.h, work.y + work.h) - std::max(window.y, work.y);
        auto overlap = std::max(0., dx) * std::max(0., dy);
        auto gap = std::hypot(std::min(0., dx), std::min(0., dy));
        if (overlap > area || (overlap == area && gap < distance)) {
            best = work;
            area = overlap;
            distance = gap;
        }
    }
    if (area < 0)
        return {};
    // Don't expand a user-sized window. A smaller area may require a
    // different aspect ratio; the content viewport still letterboxes it.
    auto width = std::min(window.w, best.w), height = std::min(window.h, best.h);
    return Rect{std::clamp(window.x, best.x, best.x + (best.w - width)),
                std::clamp(window.y, best.y, best.y + (best.h - height)), width, height};
}
} // namespace ad::display
