#include "../session/control.hpp"
#include "../media/stitched_display.hpp"
#include "../session/video_profile.hpp"
#include "../agent/view_budget.hpp"
#include <cassert>
#include <iostream>
using namespace ad::control;
namespace w = ad::wire;
static void reject(auto f) {
    try {
        f();
    } catch (const ad::auth::Invalid &) {
        return;
    } catch (const w::Invalid &) {
        return;
    }
    assert(false);
}
int main() {
    DisplayLayout layout{{1080, 800, 1920, 1080}, {0, 0, 1080, 1920}, {3000, 800, 1440, 900}};
    ad::display::StitchedDisplay canvas(layout);
    assert(canvas.size().x == 4440 && canvas.size().y == 1920);
    auto mainRect = canvas.area(0, {10, 30, 2220, 960});
    assert(mainRect.x == 550 && mainRect.y == 430 && mainRect.w == 960 && mainRect.h == 540);
    namespace i = ad::input;
    std::vector<std::pair<unsigned, i::Event>> routed;
    auto deliver = [&](i::Event e) {
        assert(canvas.route(i::encode(e), [&](unsigned slot, const i::Frame &packet) {
            routed.emplace_back(slot, i::decode(packet.pointer, packet.bytes));
            return true;
        }));
    };
    deliver(i::Button{1, true, {.5, .1}});
    deliver(i::Button{1, false, {.85, .65}});
    assert(routed.empty());
    deliver(i::Button{1, true, {.1, .2}});
    deliver(i::Button{2, true, {.5, .1}});
    deliver(i::Button{2, false, {.1, .2}});
    deliver(i::Move{1, {.5, .65}});
    deliver(i::Move{2, {.85, .65}});
    deliver(i::Button{1, false, {.5, .1}});
    deliver(i::Button{1, false, {.1, .2}});
    deliver(i::Key{4, true});
    assert(routed.size() == 5 && routed[0].first == 1 && routed[1].first == 0 && routed[2].first == 2 &&
           routed[3].first == 2 && routed[4].first == 2);
    auto moved = std::get<i::Move>(routed[2].second).point;
    auto released = std::get<i::Button>(routed[3].second);
    assert(!released.down && moved.x == released.point.x && moved.y == released.point.y &&
           std::abs(moved.x - .5375) < .0001);
    assert(!canvas.route(i::encode(i::Button{3, true, {.85, .65}}), [](auto, const auto &) { return false; }));
    deliver(i::Button{3, false, {.85, .65}});
    assert(routed.size() == 5);
    auto frame = Grant(true, true).viewGrant(1920, 1080, true, layout);
    Grant viewer(false, true);
    reject([&] { viewer.displays(); });
    assert(viewer.verifyServer(frame, 3) && viewer.displays() == layout);
    reject([&] { Grant(false, true).verifyServer(frame); });
    reject([&] { Grant(false, true).verifyServer(frame, 2); });
    reject([&] { Grant(false, false).verifyServer(frame, 3); });
    reject([&] { Grant(false, true).verifyServer(Grant(true, true).viewGrant(1920, 1080), 3); });
    reject([&] { Grant(true, false).viewGrant(1920, 1080, true, layout); });
    reject([&] { validateLayout({layout[0], layout[0]}, 2); });
    reject([&] { validateLayout({{0, 0, 1920, 1080}, {1, 0, 1920, 1080}}, 2); });
    reject([&] { validateLayout({{0, 1, 1920, 1080}, {1920, 1, 1920, 1080}}, 2); });
    reject([&] { DisplaySlot::parse(layout[0].encode() + w::number(3, 1920)); });
    reject([&] { DisplaySlot::parse(w::number(3, 1ull << 35) + w::number(4, 1080)); });
    auto pref = VideoProfile{1080, 30, 0, 3}.encode();
    assert(VideoProfile::parse(pref).displays == 3 && VideoProfile::parse("").displays == 1);
    reject([&] { VideoProfile::parse(pref + w::number(5, 3)); });
    reject([&] { VideoProfile{1080, 30, 0, 4}.encode(); });
    reject([&] { VideoProfile{720, 30, 0, 3}.encode(); });
    reject([&] { VideoProfile{2160, 60, 1, 3}.encode(); });
    ad::ViewUsage usage(0);
    assert(*usage.denial({489, 2}, 1080, 3) && !*usage.denial({490, 2}, 1080, 3));
    usage.add(1080, 0, 3);
    assert(usage.count == 1 && usage.reserved == 490 && !*usage.denial({640, 2}, 1080));
    DisplaySession host(true, 3), view(false, 3);
    reject([&] { host.request(2); });
    reject([&] { host.acknowledge(); });
    for (unsigned mask : {0u, 1u, 8u, 0x80000001u})
        reject([&] { view.request(mask); });
    auto request = view.request(7);
    reject([&] { view.request(2); });
    reject([&] { view.read(body(request, 12)); });
    for (auto bad : {w::number(1, 2) + w::number(2, 7), w::number(1, 1) + w::number(2, 8),
                     w::number(1, 1) + w::number(2, 7) + w::number(3, 1)})
        reject([&] { host.read(bad); });
    host.read(body(request, 12));
    assert(host.requested() == 7 && host.mask() == 1);
    reject([&] { host.read(body(request, 12)); });
    auto ack = host.acknowledge();
    reject([&] { view.read(w::number(1, 1) + w::number(2, 2) + w::number(3, 1)); });
    view.read(body(ack, 12));
    assert(view.mask() == 7 && !view.waiting());
    reject([&] { view.read(body(ack, 12)); });
    reject([&] { host.read(body(request, 12)); });
    auto same = view.request(7);
    host.read(body(same, 12));
    view.read(body(host.acknowledge(), 12));
    assert(view.mask() == 7 && host.revision() == 2 && view.revision() == 2);
    std::string packet = DisplaySession::inputHeader(1, 2) + "move";
    for (auto [serial, mask] : {std::pair{1u, 2u}, std::pair{0u, 7u}, std::pair{2u, 7u}, std::pair{1u, 7u}}) {
        unsigned target = 0;
        w::View bytes = packet;
        bool ok = DisplaySession::decodeInput(bytes, serial, mask, target);
        assert(ok == (serial == 1 && mask == 7));
        if (ok)
            assert(target == 2 && bytes == "move");
    }
    std::cout << "PASS authenticated display limits, per-device reserves, layout, revisions, stale input and "
                 "replay\n";
}
