#define AD_PATTERN_ONLY 1
#include "display_marker.hpp"
#include "../media/decode_shared.hpp"
#include "../media/display_queue.hpp"
#include "../media/stitched_display.hpp"
#include <cassert>
#include <array>
#include <cmath>
#include <iostream>
#include <memory>

namespace d = video::decode;
void complete(d::Block &b, uint32_t serial, uint32_t bytes) {
    b.magic = d::signature;
    b.maxWidth = 1920;
    b.maxHeight = 1080;
    b.serial = b.completed = serial;
    b.width = 1280;
    b.height = 720;
    b.count = 1;
    b.bytes = bytes;
    b.hidden = 0;
}
int main() {
    // All possible 12-bit frame counters for every track, using the real
    // marker extraction shared by CPU and GPU paths. Swapped tiles must fail.
    std::array<uint8_t, 640> header{};
    header[96] = 225;
    header[128] = 28;
    for (unsigned i = 0; i < 3; i++)
        for (unsigned seq = 0; seq < 4096; seq++) {
            for (unsigned j = 0; j < 12; j++) {
                bool b = (seq >> j) & 1;
                header[168 + 32 * j] = b ? 225 : 28;
                header[184 + 32 * j] = b ? 28 : 225;
            }
            header[592] = 40 + 72 * i;
            const auto marker = fixture::displayMarker(header.data(), true);
            assert(fixture::displayMarker(header.data(), false) == seq + 1);
            assert((marker & 0xffffu) == seq + 1 && fixture::matchesDisplay(marker, i));
            assert(!fixture::matchesDisplay(marker, (i + 1) % 3) && !fixture::matchesDisplay(marker, 3));
            header[184] = header[168];
            assert(!fixture::displayMarker(header.data(), true));
        }
    assert(!fixture::matchesDisplay(0, 0));
    // Interleave three first submissions. A hung tile does not retire another
    // tile, release its bytes, or consume its frame. Reject wrong-size replies.
    std::array<d::Flight, 3> pending;
    auto block = std::make_unique<d::Block>();
    auto &b = *block;
    for (unsigned i = 0; i < 3; i++) {
        auto &f = pending[i];
        assert(!f.busy() && !f.begin(0, false, 1) && !f.begin(d::limit + 1, false, 1));
        assert(f.begin(40 + i, false, 100) == 1 && !f.begin(100, false, 500));
        assert(f.busy() && !f.expired(2099));
    }
    complete(b, 1, 42);
    assert(!pending[1].accept(b, 1920, 1080));
    assert(pending[2].accept(b, 1920, 1080) && !pending[2].accept(b, 1920, 1080));
    assert(!pending[2].busy() && pending[0].busy() && pending[1].busy());
    for (unsigned serial = 2; serial <= 80; serial++) {
        auto &f = pending[2];
        assert(f.begin(42, false, 100 + serial * 20) == serial);
        assert(!f.accept(b, 1920, 1080));
        complete(b, serial, 42);
        assert(f.accept(b, 1920, 1080));
    }
    assert(pending[1].expired(2100) && !pending[2].expired(2100));
    complete(b, 1, 40);
    b.hidden = 1;
    b.count = b.width = b.height = 0;
    assert(!pending[0].accept(b, 1920, 1080));
    complete(b, 1, 40);
    assert(pending[0].accept(b, 1920, 1080));
    assert(pending[0].begin(77, false, 2123) == 2 && !pending[0].expired(2472) && pending[0].expired(2473));
    using State = d::Flight::State;
    assert(pending[1].state(2100, true) == State::timeout); // No first-frame grace.
    assert(pending[0].state(2472, true) == State::pending);
    assert(pending[0].state(2473, true) == State::quarantine);
    assert(pending[0].state(2473, false) == State::timeout); // Never stall a second screen.
    assert(!pending[0].begin(1, false, 2999));
    assert(pending[0].state(3122, true) == State::quarantine);
    assert(pending[0].state(3123, true) == State::timeout);
    assert(pending[0].state(3500, true) == State::timeout);
    complete(b, 2, 77);
    b.width = 3840;
    assert(!pending[0].accept(b, 1920, 1080));
    // Recreate the slot, reject a reply from the old serial; don't accept a
    // dependent H264 frame after the new subscription.
    pending[0] = {};
    assert(pending[0].begin(77, false, 3000) == 1);
    complete(b, 2, 77);
    assert(!pending[0].accept(b, 1920, 1080));
    ad::media::DisplayQueue q;
    q.resetForDisplay();
    const std::array<uint8_t, 5> delta{0, 0, 1, 0x41, 7}, idr{0, 0, 1, 0x65, 8};
    assert(q.push(delta) == ad::media::DisplayQueue::dropped && q.pop().empty());
    assert(q.push(idr) == ad::media::DisplayQueue::queued && !q.waiting());
    ad::display::StitchedDisplay layout({{0, 0, 1920, 1080}, {1920, 130, 1080, 1920}, {3000, 0, 1920, 1080}});
    ad::display::Viewport v;
    v.resize(1280, 820, layout.size().x, layout.size().y);
    for (double zoom : {1., 1.25, 1.5}) {
        v.magnify(zoom, {650, 410});
        for (unsigned i = 0; i < 3; i++) {
            auto r = layout.area(i, v.rect());
            auto center = v.map({r.x + r.w * .5, r.y + r.h * .5});
            if (!center)
                continue;
            ad::input::Position p{float(center->x), float(center->y)};
            assert(layout.locate(p) && std::abs(p.x - .5) < .001 && std::abs(p.y - .5) < .001);
        }
    }
    std::cout << "PASS 12288 per-screen markers, independent decoder flights, IDR restart, layout and zoom\n";
}
