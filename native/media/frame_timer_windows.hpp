#pragma once
#include "encode_shared.hpp"
#include <array>
#include <chrono>

// Keep short waits local to the worker. Codec reply events are manual-reset:
// waiting here must not consume a reply before its owning slot validates it.
// Only borrow handles for the duration of the wait, after all possible resets.
class FrameTimer {
    video::ipc::Handle timer;
    using Clock = std::chrono::steady_clock;

  public:
    FrameTimer() {
        timer.value = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                             TIMER_MODIFY_STATE | SYNCHRONIZE);
    }
    void wait(Clock::time_point next, std::array<HANDLE, 3> replies = {}) {
        auto us = std::chrono::duration_cast<std::chrono::microseconds>(next - Clock::now()).count();
        if (us <= 0)
            return;
        std::array<HANDLE, 4> handles{};
        DWORD n = 0;
        for (auto reply : replies)
            if (reply)
                handles[n++] = reply;
        LARGE_INTEGER due{};
        due.QuadPart = -10 * std::min<int64_t>(us, 4000);
        DWORD fallback = 1;
        if (timer.value && SetWaitableTimer(timer.value, &due, 0, nullptr, nullptr, FALSE)) {
            handles[n++] = timer.value;
            fallback = 10;
        }
        auto status =
            MsgWaitForMultipleObjectsEx(n, handles.data(), fallback, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (status == WAIT_FAILED)
            throw std::runtime_error("codec wait failed");
    }
};
