// This test never opens a real window. The dispatch timeout is deliberately
// longer than the deadline so sleeping until timeout cannot count as a wake.
#include "../agent/login_item.hpp"
#include <stdexcept>
#include <chrono>
#include <future>
#include <iostream>
#include <thread>
#include <vector>
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

static void check(bool result) {
    if (!result)
        throw std::runtime_error("window dispatch invariant failed");
}

int main() {
    ad::State state;
    state.interactive = true;
    auto &requests = state.windowRequests;
    ad::login::present(state, true);
    auto idle = Clock::now();
    requests.wait(15ms);
    check(Clock::now() - idle >= 15ms && !requests.take());

    // A request before the dispatcher starts waiting must also be honored.
    const auto start = Clock::now();
    ad::login::present(state, false);
    const auto accepted = Clock::now();
    std::this_thread::sleep_for(1ms);
    ad::login::present(state, true);
    std::vector<std::thread> producers;
    for (int i=0;i<4;++i)
        producers.emplace_back([&] { for (int n=0;n<100;++n) requests.request(); });
    for (auto &thread : producers)
        thread.join();
    const auto queued = Clock::now();
    requests.wait(3s);
    const auto first = requests.take();
    check(first && *first>=start && *first<=accepted && !requests.take() && Clock::now()-queued<1s);

    for (int i=0;i<=16;++i) {
        std::promise<void> ready;
        auto arrived = ready.get_future();
        auto result = std::async(std::launch::async,[&] {
            ready.set_value();
            requests.wait(3s);
            return requests.take();
        });
        arrived.wait();
        if (i%2==0)
            std::this_thread::sleep_for(4ms);
        const auto sent = Clock::now();
        if (i==16)
            requests.stop();
        else
            requests.request();
        check(result.wait_for(1s)==std::future_status::ready);
        const auto value = result.get();
        check(i==16 ? !value : (value && *value>=sent));
        check(!requests.take());
    }
    requests.request();
    check(!requests.take());
    ad::WindowRequests closing;
    closing.request();
    closing.stop();
    check(!closing.take());
    std::cout << "PASS window dispatch: hidden login, earliest request, coalescing, wait races and stop\n";
}
