#pragma once
#include <algorithm>
#include <stdexcept>

namespace ad::control {
// Reserve a fixed share for every negotiated video slot, including detached
// slots. Reattaching or renegotiating cannot temporarily oversubscribe TURN.
inline unsigned relayVideoKbps(bool budgetRelay, unsigned slots = 1) {
    if (!slots || slots > 3)
        throw std::invalid_argument("invalid relay video slots");
    return budgetRelay ? 5000 / slots : 0;
}
inline unsigned capVideoKbps(unsigned requested, unsigned ceiling) {
    return ceiling ? (requested ? std::min(requested, ceiling) : ceiling) : requested;
}
} // namespace ad::control
