#include "../transfer/file_limits.hpp"
#include "../transfer/send.hpp"
#include <cassert>
#include <iostream>
#include <numeric>
using namespace ad::transfer;
int main() {
    using Rates = std::vector<uint64_t>;
    static_assert(FileLimits::valid(0) && FileLimits::valid(65536));
    static_assert(!FileLimits::valid(65535) && !FileLimits::valid(1073741825));
    static_assert(FileLimits::tighter(0, 2) == 2 && FileLimits::tighter(5, 0) == 5);
    static_assert(FileLimits::tighter(3, 2) == 2 && FileLimits::tighter(0, 0) == 0);
    assert(shares(0, {0, 1, 0}) == Rates({0, 1, 0}));
    assert(shares(1024, {}).empty());
    assert(shares(10, {0, 2, 0}) == Rates({4, 2, 4}));
    assert(shares(10, {2, 9, 0, 1}) == Rates({2, 3, 4, 1}));
    assert(shares(10, {1, 1, 3}) == Rates({1, 1, 3}));
    for (unsigned n = 1; n <= 5; ++n) {
        auto rates = shares(65536, Rates(n, 0));
        assert(std::accumulate(rates.begin(), rates.end(), uint64_t{}) == 65536);
        for (auto rate : rates)
            assert(rate >= FileLimits::minRate / 5);
    }
    FilePacer pace;
    int polls = 0;
    pace.limit = [&] { return ++polls < 3 ? 13107u : 0u; };
    auto before = std::chrono::steady_clock::now();
    pace.pace(payload);
    auto elapsed = std::chrono::steady_clock::now() - before;
    assert(polls == 3 && elapsed >= std::chrono::milliseconds(90) && elapsed < std::chrono::seconds(1));
    pace.limit = [] { return 65536; };
    pace.cancelled = [] { return true; };
    try {
        pace.pace(payload);
        assert(false);
    } catch (const Interrupted &) {
    }
    std::cout << "PASS directional shares, capped redistribution, aggregate bounds, live release and "
                 "interruption\n";
}
