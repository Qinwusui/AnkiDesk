#pragma once
#include "platform.hpp"
#include <thread>

namespace ad {
// The vault is still locked by this process. No session, enrollment or
// remote command is permitted while the owner decides how to proceed.
inline bool canRecover(const State &s) {
    return s.interactive && !s.sharing && !s.controlling && !s.quit && !s.logout &&
           s.phase == Phase::keychain;
}
template <class Confirm> bool recoverFromMenu(State &s, Confirm confirm) {
    const auto ticket = s.keyGate.pending();
    const auto epoch = s.sharingEpoch.load();
    if (!ticket || !canRecover(s))
        return false;
    const auto choice = confirm(KeyGate::problem(ticket));
    return epoch == s.sharingEpoch && canRecover(s) && s.keyGate.answer(ticket, choice);
}
template <class Stop> KeyChoice awaitKey(State &s, KeyResult problem, Stop stop) {
    const auto before = s.phase.load();
    if ((before != Phase::starting && before != Phase::authenticating) || stop() ||
        !s.interactive || s.sharing || s.controlling || s.logout || s.quit)
        return KeyChoice::stop;
    const auto epoch = s.sharingEpoch.load();
    const auto ticket = s.keyGate.publish(problem);
    s.phase = Phase::keychain;
    while (s.keyGate.pending() && canRecover(s) && !stop() && epoch == s.sharingEpoch)
        std::this_thread::sleep_for(std::chrono::milliseconds(125));
    auto answer = s.keyGate.take(ticket);
    if (!canRecover(s) || stop() || epoch != s.sharingEpoch)
        answer = KeyChoice::stop;
    auto current = Phase::keychain;
    if (!s.phase.compare_exchange_strong(current, before))
        return KeyChoice::stop;
    return answer;
}
} // namespace ad
