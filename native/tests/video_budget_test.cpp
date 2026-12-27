#include "../transfer/video_budget.hpp"
#include <cassert>
#include <iostream>
using namespace std::chrono_literals;
int main() {
    using ad::transfer::VideoBudget;
    constexpr uint64_t m = 1048576;
    VideoBudget budget;
    auto now = std::chrono::steady_clock::time_point{} + 60s;
    assert(!budget.update({}, 1, now));
    assert(budget.update({1, 23, false, false}, 1, now) == 4 * m);
    assert(budget.update({1, 23, false, false}, 2, now) == 2 * m);
    assert(budget.update({1, 23, false, true}, 2, now) == m / 2);
    assert(budget.update({1, 32, true, false}, 1, now) == m / 4);
    assert(budget.update({1, 13, false, false}, 1, now + 5s) == m / 4);
    assert(budget.update({1, 13, false, false}, 1, now + 6s) == m / 2);
    assert(budget.update({1, 13, false, false}, 1, now + 12s) == m);
    assert(budget.update({3, 240, false, false}, 1, now + 13s) == m / 4);
    assert(budget.update({1, 10, false, false, true}, 1, now + 14s) == m / 4);
    assert(!budget.update({}, 1, now + 14s));
    assert(VideoBudget::effective(m, 0) == m && VideoBudget::effective(0, m) == m);
    assert(VideoBudget::effective(m / 2, m) == m / 2 && VideoBudget::effective(0, 0) == 0);
    std::cout << "PASS local file sharing budget, manual cap, immediate pressure, hysteresis and release\n";
}
