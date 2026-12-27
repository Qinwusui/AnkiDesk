#include "input_probe.hpp"
#include "../session/input.hpp"
#include <iostream>
#include <cassert>
namespace i = ad::input;
namespace w = ad::wire;
static void reject(auto f) {
    try {
        f();
        assert(false);
    } catch (const w::Invalid &) {
    }
}
int main(int argc, char **) {
    auto events = fixture::vectors();
    i::Pressed denied;
    for (const auto &e : events) {
        assert(!denied.accept(e));
        auto f = i::encode(e);
        auto copy = i::decode(f.pointer, f.bytes);
        assert(i::encode(copy).bytes == f.bytes);
        if (argc > 1) {
            std::cout << (f.pointer ? "pointer" : "input") << " ";
            for (unsigned char b : f.bytes)
                printf("%02x", b);
            std::cout << "\n";
        }
    }
    if (argc > 1)
        return 0;
    i::Pressed allowed({true, true, false, true, false});
    for (unsigned n = 0; n < events.size(); n++)
        assert(allowed.accept(events[n]) == (n < 12));
    assert(!allowed.accept(events[0]));
    assert(!allowed.accept(events[2]));
    assert(!allowed.accept(events[3]));
    assert(allowed.accept(events[7]) && allowed.accept(events[8]) && allowed.accept(events[8]));
    assert(allowed.accept(events[1]) && !allowed.accept(events[1]));
    assert(allowed.accept(i::Move{12, {.1f, .75f}}));
    auto releases = allowed.revoke();
    assert(releases.size() == 3 && std::get<i::Button>(releases[0]).point.y == .75f);
    assert(i::encode(releases[1]).bytes == i::encode(events[9]).bytes &&
           i::encode(releases[2]).bytes == i::encode(events[10]).bytes);
    assert(allowed.revoke().empty() && !allowed.accept(events[7]));
    reject([] { i::decode(true, w::number(1, 1) + i::fixed(2, NAN)); });
    reject([] { i::decode(true, w::number(1, 1) + w::number(1, 3)); });
    reject([] { i::decode(false, w::data(3, w::number(1, 0x04) + w::number(2, 2))); });
    reject([] { i::decode(false, w::data(3, w::number(1, 0x100000004))); });
    reject([] { i::decode(false, w::data(3, w::number(1, 4)) + w::data(6, w::number(1, 2))); });
    reject([] { i::encode(i::Move{1, {-1, .5}}); });
    reject([] { i::encode(i::Wheel{0, INFINITY, {0, 0}}); });
    reject([] { i::encode(i::Text{std::string(4097, 'a')}); });
    reject([] { i::encode(i::Text{"\xed\xa0\x80"}); });
    reject([] { i::encode(i::Text{"\xc0\x80"}); });
    reject([] { i::encode(i::Text{"\xf4\x91\x91\x91"}); });
    std::cout << "PASS input wire, grants, duplicate drag, reordered moves, release on revoke, malformed "
                 "UTF-8 and nonfinite coordinates\n";
}
