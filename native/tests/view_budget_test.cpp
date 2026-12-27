#include "../agent/view_budget.hpp"
#include <cassert>
#include <iostream>
#include <string_view>
using namespace ad;
int main() {
    constexpr uint64_t mib = 1ull << 20;
    assert(ViewBudget{}.valid());
    assert((ViewBudget{250, 0}.valid() && ViewBudget{65536, 3}.valid()));
    assert(
        (!ViewBudget{249, 1}.valid() && !ViewBudget{65537, 0}.valid() && !ViewBudget{1024, 100000}.valid()));
    ViewUsage usage(31 * mib);
    for (unsigned i = 0; i < 6; ++i) {
        assert(!*usage.denial({}, 1080));
        usage.add(1080, 0);
    }
    assert(usage.reserved == 940 && usage.measured == 31 && usage.count == 6);
    assert(std::string_view(usage.denial({}, 1080)) == "memory");
    assert(std::string_view(usage.denial({4096, 6}, 720)) == "count");
    assert(!*usage.denial({1240, 0}, 2160));
    assert(*usage.denial({1239, 0}, 2160));
    ViewUsage large(60 * mib);
    large.add(720, 201 * mib + 1);
    assert(large.measured == 262 && large.reserved == 262);
    assert(*large.denial({411, 0}, 1080) && !*large.denial({412, 0}, 1080));
    assert(large.pressure({290, 0}, false));
    assert(!large.pressure({300, 0}, false) && large.pressure({300, 0}, true));
    assert(!large.pressure({330, 0}, true));
    std::cout << "PASS measured and pending workers, profile reserves, budget and concurrency boundaries\n";
}
