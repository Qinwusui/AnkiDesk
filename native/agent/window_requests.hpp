#pragma once
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>

namespace ad {
// One foreground dispatcher, many request sources. Keep the earliest request
// visible to the first-frame timer, including time spent waiting for the UI
// thread. Never interrupt a pending command or start a second Qt process.
class WindowRequests {
    using Clock = std::chrono::steady_clock;
    std::mutex mutex;
    std::condition_variable changed;
    std::optional<Clock::time_point> requested;
    bool stopped = false;

  public:
    void request() {
        {
            std::lock_guard lock(mutex);
            if (stopped || requested)
                return;
            requested = Clock::now();
        }
        changed.notify_one();
    }
    std::optional<Clock::time_point> take() {
        std::lock_guard lock(mutex);
        auto result = requested;
        requested.reset();
        return result;
    }
    void wait(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex);
        changed.wait_for(lock, timeout, [&] { return stopped || requested.has_value(); });
    }
    void stop() {
        {
            std::lock_guard lock(mutex);
            requested.reset();
            stopped = true;
        }
        changed.notify_one();
    }
};
} // namespace ad
