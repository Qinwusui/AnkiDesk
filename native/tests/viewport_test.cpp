#include "../media/window_placement.hpp"
#include "../media/decoded_rotation.hpp"
#include <array>
#include <cassert>
#include <iostream>
using namespace ad::display;
static bool near(double a, double b) { return std::abs(a - b) < 1e-7; }
static void topology() {
    DecodedRotation rotations;
    rotations.remember(0xfffffffe, 270);
    rotations.remember(0xffffffff, 180);
    rotations.remember(0, 90);
    assert(rotations.take(0xfffffffe) == 270 && rotations.take(0) == 90);
    assert(!rotations.take(0xffffffff) && !rotations.take(0) && !rotations.take(1));
    for (unsigned i = 1; i <= 65; ++i)
        rotations.remember(i, int((i % 4) * 90));
    assert(!rotations.take(1) && rotations.take(2) == 180);
    rotations.remember(66, 90);
    rotations.remember(66, 45);
    assert(!rotations.take(66) && rotations.take(65) == 90);
    rotations.remember(67, 0);
    assert(rotations.take(67) == 0);
    const Rect main{0, 24, 1920, 1016}, left{-1080, -490, 1080, 1880};
    const Rect both[]{main, left};
    auto check = [](Rect frame, std::span<const Rect> work, Rect expected) {
        for (int repeat = 0; repeat < 2; ++repeat) {
            auto recovered = recoverWindow(frame, work);
            assert(recovered && near(recovered->x, expected.x) && near(recovered->y, expected.y) &&
                   near(recovered->w, expected.w) && near(recovered->h, expected.h));
            frame = *recovered;
        }
    };
    check({-980, -350, 830, 900}, both, {-980, -350, 830, 900});
    check({-850, 100, 920, 500}, both, {-920, 100, 920, 500});
    check({-1400, -1450, 700, 500}, both, {-1080, -490, 700, 500});
    check({-300, -80, 1400, 900}, both, {0, 24, 1400, 900});
    check({-990, -340, 920, 1500}, std::span(both).first(1), {0, 24, 920, 1016});
    check({100, 90, 1280, 1050}, std::span(both).last(1), {-1080, 90, 1080, 1050});
    check({2300, 1300, 980, 600}, both, {940, 440, 980, 600});
    const Rect skipped[]{{NAN, 0, 10, 20}, {0, 0, 0, 5}, main};
    check({0, 0, 640, 480}, skipped, {0, 24, 640, 480});
    assert(!recoverWindow(main, {}) && !recoverWindow(main, std::span(skipped).first(2)));
    assert(!recoverWindow({0, -INFINITY, 10, 10}, both) && !recoverWindow({0, 0, -1, 10}, both));
    std::array<Rect, 65> tooMany;
    tooMany.fill(main);
    assert(recoverWindow(main, std::span(tooMany).first(64)) && !recoverWindow(main, tooMany));
    for (auto dpi : {1., 1.25, 1.5, 2., 2.5, 3.}) {
        auto scale = [=](Rect r) { return Rect{r.x * dpi, r.y * dpi, r.w * dpi, r.h * dpi}; };
        const Rect screens[]{scale(left), scale(main)};
        check(scale({2000, 0, 900, 820}), screens, scale({1020, 24, 900, 820}));
        Viewport view;
        view.resize(900 * dpi, 820 * dpi, 1080, 1920);
        auto center = view.map({450 * dpi, 410 * dpi});
        assert(center && near(center->x, .5) && near(center->y, .5) && !view.map({20 * dpi, 410 * dpi}));
    }
    const Point landscape{1920, 1080};
    for (int angle : {0, 90, 180, 270}) {
        auto size = orientedSize(landscape, angle);
        bool flipped = angle == 90 || angle == 270;
        assert(size.x == (flipped ? 1080 : 1920) && size.y == (flipped ? 1920 : 1080));
        assert(remapped(landscape, size) == flipped);
    }
    assert(!remapped(landscape, {1280, 720}) && !remapped(landscape, {854, 480}));
    assert(remapped(landscape, {1280, 960}) && remapped(landscape, {NAN, 100}));
}
int main() {
    topology();
    auto above = fitWindow({-1500, -980, 1500, 940}, {1920, 1080}, {0, 32}, 460);
    assert(above && above->x == -1500 && above->w == 1500 && above->h == 875 && above->y == -948);
    auto portrait = fitWindow({1920, 0, 2560, 1400}, {720, 2560}, {24, 62}, 690);
    assert(portrait && portrait->x == 2843 && portrait->w == 714 && portrait->h == 1400 && portrait->y == 0);
    Viewport mapped;
    mapped.resize(portrait->w - 24, portrait->h - 62, 720, 2560);
    assert(!mapped.map({0, 669}) && near(mapped.map({345, 669})->x, .5));
    for (auto work : {Rect{0, 0, 800, 600}, Rect{-1920, -45, 1920, 1040}, Rect{500, 0, 1080, 1900}}) {
        for (double dpi : {1., 1.5, 2., 2.5}) {
            auto frame = fitWindow(work, {3840, 2160}, {16 * dpi, 39 * dpi}, 460 * dpi);
            assert(frame && frame->x >= work.x && frame->y >= work.y &&
                   frame->x + frame->w <= work.x + work.w && frame->y + frame->h <= work.y + work.h);
        }
    }
    assert(!fitWindow({NAN, 0, 500, 300}, {800, 600}, {0, 0}, 0));
    assert(!fitWindow({0, 0, 500, 30}, {800, 600}, {0, 30}, 0));
    assert(!fitWindow({0, 0, 800, 600}, {0, 600}, {0, 0}, 0));
    Viewport v;
    v.resize(1000, 1000, 1920, 1080);
    assert(!v.map({500, 0}) && !v.map({500, 900}) && !v.map({1000, 500}));
    assert(near(v.rect().y, 218.75));
    v.magnify(2, {200, 20});
    assert(v.zoom() == 1);
    v.magnify(3, {250, 500});
    assert(v.zoom() == 3 && near(v.map({250, 500})->x, .25));
    v.pan(-30000, -30000);
    assert(near(v.rect().x + v.rect().w, 1000) && near(v.rect().y + v.rect().h, 1000));
    v.magnify(10, {500, 500});
    assert(v.zoom() == 4);
    v.pan(30000, 30000);
    assert(near(v.rect().x, 0) && near(v.rect().y, 0));
    v.resize(0, 0, 1, 1);
    v.magnify(NAN, {500, 500});
    v.pan(NAN, INFINITY);
    assert(v.zoom() == 4 && !v.map({NAN, 500}));
    v.reset();
    v.resize(480, 700, 720, 1280);
    assert(!v.map({0, 420}));
    for (int i = 0; i < 1000; ++i) {
        v.magnify(1.03, {240, 350});
        v.pan(i % 2 ? 30 : -20, 50 - i % 100);
        auto p = v.map({240, 350});
        assert(p && p->x >= 0 && p->x <= 1 && p->y >= 0 && p->y <= 1);
    }
    v.magnify(.001, {240, 350});
    assert(v.zoom() == 1 && near(v.map({240, 350})->x, .5));
    std::cout << "PASS viewport: hotplug, portrait, DPI, local placement, fit, bars, anchor, bounds, pan, reset and "
                 "coordinate mapping\n";
}
