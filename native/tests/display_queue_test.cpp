#include "../media/display_queue.hpp"
#include <cassert>
#include <iostream>
using Q = ad::media::DisplayQueue;
int main() {
    const std::vector<uint8_t> idr{0, 0, 0, 1, 0x67, 0x42, 0, 0, 1, 0x68, 0xff, 0, 0, 0, 1, 0x65, 0x88};
    const std::vector<uint8_t> delta{0, 0, 0, 1, 0x41, 0, 0, 3, 1, 5};
    Q stream;
    stream.resetForDisplay();
    assert(stream.push(delta) == Q::dropped && stream.pop().empty());
    assert(stream.push(idr) == Q::queued && stream.pop() == idr);
    for (int i = 0; i < 6; ++i)
        assert(stream.push(delta) == Q::queued);
    assert(stream.push(delta) == Q::reset && stream.pop().empty() && stream.waiting());
    assert(stream.push(delta) == Q::dropped);
    assert(stream.push(idr) == Q::queued && stream.push(delta) == Q::queued);
    assert(stream.pop() == idr && stream.pop() == delta && !stream.waiting());
    for (int i = 0; i < 6; ++i)
        stream.push(delta);
    assert(stream.push(idr) == Q::reset && stream.pop() == idr && !stream.waiting());
    Q single;
    assert(single.push(delta) == Q::queued && single.pop() == delta);
    single.protectReferences();
    for (int i = 0; i < 6; i++)
        assert(single.push(delta) == Q::queued);
    assert(single.push(delta) == Q::reset && single.waiting() && single.pop().empty());
    assert(single.push(delta) == Q::dropped && single.push(idr) == Q::queued && single.pop() == idr);
    assert(!ad::media::containsIDR({}));
    for (size_t n = 0; n < idr.size() - 1; ++n)
        assert(!ad::media::containsIDR(std::span(idr).first(n)));
    std::cout << "PASS H.264 overflow and subscription require a fresh IDR; VP8 input unchanged\n";
}
