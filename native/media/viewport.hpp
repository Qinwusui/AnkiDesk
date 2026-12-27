#pragma once
#include <algorithm>
#include <cmath>
#include <optional>
namespace ad::display {
// Local UI choice only; the peer receives a bounded set of approved tracks.
inline constexpr unsigned joinScreens = 256;
struct Point {
    double x, y;
};
struct Rect {
    double x, y, w, h;
};
// A quality step can round one dimension by one or two pixels. It does
// not imply a different input space. A rotation or changed aspect does.
inline bool remapped(Point before, Point next) {
    for (auto n : {before.x, before.y, next.x, next.y})
        if (!std::isfinite(n) || n < 1 || n > 65536)
            return true;
    const auto a = before.x * next.y, b = before.y * next.x;
    return std::abs(a - b) > 0.01 * std::max(a, b);
}
inline Point orientedSize(Point size, int rotation) {
    return rotation == 90 || rotation == 270 ? Point{size.y, size.x} : size;
}
// Fit the complete frame, then magnify around the point under the fingers.
// Keep the normalized focal point across resizes; don't stretch or map bars.
class Viewport {
    double windowW = 1, windowH = 1, sourceW = 1, sourceH = 1, factor = 1;
    Point center{.5, .5};
    static double origin(double win, double image, double focal) {
        if (win >= image)
            return (win - image) / 2;
        return std::clamp(win / 2 - image * focal, win - image, 0.);
    }
    void normalize() {
        auto area = rect();
        center = {(windowW / 2 - area.x) / area.w, (windowH / 2 - area.y) / area.h};
    }

  public:
    void reset() {
        factor = 1;
        center = {.5, .5};
    }
    double zoom() const { return factor; }
    void resize(double width, double height, double pixelsWide, double pixelsHigh) {
        for (auto n : {width, height, pixelsWide, pixelsHigh})
            if (!std::isfinite(n) || n < 1 || n > 65536)
                return;
        windowW = width;
        windowH = height;
        sourceW = pixelsWide;
        sourceH = pixelsHigh;
        normalize();
    }
    Rect rect() const {
        double scale = std::min(windowW / sourceW, windowH / sourceH) * factor;
        double w = sourceW * scale, h = sourceH * scale;
        return {origin(windowW, w, center.x), origin(windowH, h, center.y), w, h};
    }
    std::optional<Point> map(Point p) const {
        auto r = rect();
        if (!(p.x >= 0 && p.y >= 0 && p.x < windowW && p.y < windowH && p.x >= r.x && p.x < r.x + r.w &&
              p.y >= r.y && p.y < r.y + r.h))
            return {};
        return Point{(p.x - r.x) / r.w, (p.y - r.y) / r.h};
    }
    void magnify(double ratio, Point anchor) {
        if (!(ratio > 0) || !std::isfinite(ratio))
            return;
        auto old = map(anchor);
        if (!old)
            return;
        factor = std::clamp(factor * ratio, 1., 4.);
        auto r = rect();
        center = {old->x + (windowW / 2 - anchor.x) / r.w, old->y + (windowH / 2 - anchor.y) / r.h};
        normalize();
    }
    void pan(double dx, double dy) {
        if (!std::isfinite(dx) || !std::isfinite(dy))
            return;
        auto r = rect();
        center.x -= dx / r.w;
        center.y -= dy / r.h;
        normalize();
    }
};
} // namespace ad::display
