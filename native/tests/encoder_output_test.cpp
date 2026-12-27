#include "../media/encoder_output.hpp"
#include <array>
#include <cassert>
#include <iostream>
using Unit = std::vector<unsigned char>;
int main() {
    video::EncoderOutput output;
    std::vector<Unit> seen;
    unsigned falls = 0;
    auto send = [&](auto data) { seen.emplace_back(data.begin(), data.end()); };
    auto fallback = [&] { ++falls; };
    constexpr std::array<unsigned char, 3> header{1, 2, 3};
    Unit first{4, 5}, second{6, 7};
    assert(output.pump([] {}, fallback, send) && seen.empty());
    assert(output.pump([&] {
        output.append(first, header);
        output.append(second);
        second.clear(); // simulate invalidation of the original output buffer
    }, fallback, send));
    assert(!falls && seen.size() == 2 && seen[0] == Unit({1, 2, 3, 4, 5}) && seen[1] == Unit({6, 7}));
    output.append(first);
    output.clear(); // interrupted; no delayed frame after resume
    assert(output.pump([] {}, fallback, send) && seen.size() == 2);
    assert(!output.pump([&] {
        for (unsigned i = 0; i < 5; ++i)
            output.append(first);
    }, fallback, send));
    assert(falls == 1 && seen.size() == 2);
    assert(!output.pump([&] { output.append(Unit(4194304), header); }, fallback, send));
    assert(falls == 2 && seen.size() == 2);
    unsigned attempts = 0;
    auto revoked = [&](auto) { ++attempts; throw std::runtime_error("revoked"); };
    try {
        output.pump([&] {
            output.append(first);
            output.append(first);
        }, fallback, revoked);
        assert(false);
    } catch (const std::runtime_error &) {
        assert(attempts == 1 && falls == 2);
    }
    output.deliver(send);
    assert(seen.size() == 2);
    std::cout << "PASS asynchronous encoder queue: owned access units, bounded burst, hold, failure and revocation\n";
}
