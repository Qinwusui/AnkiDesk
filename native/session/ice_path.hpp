#pragma once
#include <string_view>

namespace ad::control::ice {
// The selected pair can outlive an ICE restart. WebRTC may keep one good
// socket (or a complete working route). A change must not be reported on
// the strength of the previous transport's cached statistics.
struct PathObservation {
    enum class Route { pending, direct, relay };
    std::string_view local, remote;
    bool currentTransport, currentLocal, currentRemote, nominated, succeeded;

    static bool known(std::string_view type) {
        return type == "host" || type == "srflx" || type == "prflx" || type == "relay";
    }
    Route selected(bool relayOnly, bool wasRelay, bool allowRetained = false,
                   bool requireNewRemote = false) const {
        if (!currentTransport || !nominated || !succeeded || !known(local) || !known(remote))
            return Route::pending;
        const bool relayed = local == "relay" || remote == "relay";
        if ((relayOnly && !relayed) || (requireNewRemote && !currentRemote))
            return Route::pending;
        // A still-writable pair may survive a restart. Give a new pair time
        // to win nomination before probing a retained pair of the same class.
        if (!currentLocal && !currentRemote && (!allowRetained || relayed != wasRelay))
            return Route::pending;
        // This is not authorization: the challenge on the original authenticated
        // data channel must still round-trip before the session can resume.
        return relayed ? Route::relay : Route::direct;
    }
};
} // namespace ad::control::ice
