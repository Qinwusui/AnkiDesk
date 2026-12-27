#pragma once
#include "platform.hpp"
#include <string_view>

namespace ad::login {
// The local Qt window may request the native tray dialog, never write a login
// item itself. There is no remote protocol command for this per-user setting.
enum class Result { cancelled, changed, blocked, approval, failed };
inline bool actionable(Status s) { return s == Status::off || s == Status::on; }
inline bool available(const State &s) { return s.interactive && !s.sharing && !s.quit && !s.logout; }
inline const char *label(Status status) {
    switch (status) {
    case Status::on: return "on";
    case Status::off: return "off";
    case Status::needsApproval: return "approval";
    case Status::notInstalled: return "not-installed";
    case Status::conflict: return "conflict";
    default: return "unavailable";
    }
}
inline void request(State &state, std::string_view shown) {
    if (!state.interactive || state.phase != Phase::online || state.quit || state.logout)
        return;
    auto next = Request::refresh;
    if (available(state) && shown == label(state.loginStatus)) {
        if (shown == "off") next = Request::enable;
        if (shown == "on") next = Request::disable;
        if (shown == "approval") next = Request::approval;
    }
    auto idle = Request::idle;
    state.loginRequest.compare_exchange_strong(idle, next);
}
// Run only on the tray's main thread. A pending native dialog may pump nested
// timer events; never start a second one or invert a changed system setting.
inline void service(State &state, auto read, auto prompt) {
    auto task = state.loginRequest.load();
    if (task == Request::idle || task == Request::processing ||
        !state.loginRequest.compare_exchange_strong(task, Request::processing))
        return;
    const auto shown = read();
    const bool matches = (task == Request::enable && shown == Status::off) ||
                         (task == Request::disable && shown == Status::on) ||
                         (task == Request::approval && shown == Status::needsApproval);
    if (matches && state.phase == Phase::online && available(state)) {
        prompt(shown);
        state.loginStatus = read();
    } else {
        state.loginStatus = shown;
    }
    state.loginRequest = Request::idle;
}
// Collect confirmation outside the main Agent locks. A remote session that
// started (even if already over) or an external settings change cancels it.
template <class Read, class Confirm, class Write>
Result change(State &state, Status shown, Read read, Confirm confirm, Write write) {
    const auto epoch = state.sharingEpoch.load();
    if (!actionable(shown) || !available(state) || read() != shown)
        return Result::blocked;
    const bool enable = shown == Status::off;
    if (!confirm(enable))
        return Result::cancelled;
    if (!available(state) || epoch != state.sharingEpoch || read() != shown)
        return Result::blocked;
    auto ok = write(enable);
    auto actual = read();
    if (enable && actual == Status::needsApproval)
        return Result::approval;
    return ok && actual == (enable ? Status::on : Status::off) ? Result::changed : Result::failed;
}
inline void present(State &state, bool atLogin) {
    // A pending invitation or explicit reopen must never be cleared by startup.
    if (state.interactive && !atLogin)
        state.windowRequests.request();
}
} // namespace ad::login
