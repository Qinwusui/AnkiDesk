#include "../media/decode_shared.hpp"
#include <cassert>
#include <iostream>
#include <memory>
namespace d = video::decode;
int main() {
    auto buffer = std::make_unique<d::Block>();
    auto &b = *buffer;
    auto accept = [&] { return d::response(b, 1, 3840, 2160); };
    b.magic = d::signature;
    b.serial = 1;
    b.maxWidth = 3840;
    b.maxHeight = 2160;
    b.bytes = d::limit;
    assert(d::request(b, 1, 3840, 2160) && !accept());
    b.completed = 1;
    assert(accept());
    b.count = 1;
    assert(!accept());
    b.width = 1920;
    b.height = 1080;
    assert(accept());
    b.hidden = 1;
    assert(!accept());
    b.hidden = 0;
    b.count = d::burst;
    assert(accept());
    ++b.count;
    assert(!accept());
    b.count = 1;
    for (auto ptr :
         {&b.magic, &b.maxWidth, &b.maxHeight, &b.serial, &b.bytes, &b.completed, &b.width, &b.height}) {
        auto value = *ptr;
        *ptr = 0;
        assert(!accept());
        *ptr = UINT32_MAX;
        assert(!accept());
        *ptr = value;
    }
    b.width = 1919;
    assert(!accept());
    b.width = 3840;
    b.height = 2160;
    assert(accept());
    b.width = 3842;
    assert(!accept());
    b.width = 3840;
    b.elapsedUs = 5000001;
    assert(!accept());
    b.elapsedUs = 0;
    b.hidden = 2;
    assert(!accept());
    b.hidden = 1;
    b.count = 0;
    b.width = b.height = 0;
    assert(accept());
    assert(!d::request(b, 0, 3840, 2160) && !d::request(b, 2, 3840, 2160));
    std::cout
        << "PASS bounded decoder IPC: identity, size, stale response, hidden window, burst and duration\n";
}
