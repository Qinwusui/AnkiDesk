#pragma once
#include "signal.hpp"
#include <algorithm>
#include <chrono>
#include <limits>
#include <string>
#ifdef __APPLE__
#include <mach/mach_time.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <time.h>
#endif

namespace ad::relayBudget {
// Media workers can rotate mobile relays in-band. This is independent of
// the desktop-only proof extension and its exported signaling path key.
inline constexpr bool desktopRestart(bool desktopPeer, bool mobilePeer, bool supported) {
    return desktopPeer && !mobilePeer && supported;
}
inline constexpr bool workerRestart(bool budgetRelay, bool desktopNegotiated) {
    return budgetRelay || desktopNegotiated;
}
// Unlike steady_clock on macOS, this clock includes system sleep.
inline uint64_t continuousMs() {
#ifdef __APPLE__
    static const auto scale = [] { mach_timebase_info_data_t v{}; mach_timebase_info(&v); return v; }();
    const auto ticks = mach_continuous_time();
    return uint64_t((static_cast<__uint128_t>(ticks) * scale.numer) / scale.denom / 1000000);
#elif defined(_WIN32)
    return GetTickCount64();
#else
    timespec t{};
    if (clock_gettime(CLOCK_BOOTTIME, &t) != 0)
        throw wire::Invalid{};
    return uint64_t(t.tv_sec) * 1000 + uint64_t(t.tv_nsec) / 1000000;
#endif
}
inline int64_t unixMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
struct Update {
    std::string session, grant;
    uint64_t sequence = 0, state = 0, valid = 0, bps = 0;
    int64_t expires = 0;
    wire::View iceBody;
    explicit Update(wire::View body) : iceBody(body) {
        unsigned seen = 0;
        wire::Reader r(body);
        while (auto f = r.next()) {
            if (f->tag > 8)
                continue;
            if (f->tag != 7) {
                if (seen & (1u << f->tag)) throw wire::Invalid{};
                seen |= 1u << f->tag;
            }
            const bool bytes = f->tag == 1 || f->tag == 3 || f->tag == 7;
            if (f->type != (bytes ? 2u : 0u)) throw wire::Invalid{};
            switch (f->tag) {
            case 1: session = f->bytes; break;
            case 2: sequence = f->value; break;
            case 3: grant = f->bytes; break;
            case 4: state = f->value; break;
            case 5:
                if (f->value > uint64_t(INT64_MAX)) throw wire::Invalid{};
                expires = int64_t(f->value); break;
            case 6: valid = f->value; break;
            case 8: bps = f->value; break;
            }
        }
        if (session.empty() || session.size() > 64 || !sequence || state < 1 || state > 3 || grant.size() > 256)
            throw wire::Invalid{};
    }
};
// No credentials are retained here. A terminal deadline cannot be revived by
// reconnect, a duplicate reply, or a later fresh GRANTED frame.
struct Lease {
    uint64_t sequence = 0, requested = 0, deadline = 0, renewAt = 0;
    int64_t expires = 0;
    std::string grant;
    bool active = false;
    bool expired(uint64_t now, int64_t wall) const {
        return active && (now >= deadline || wall >= expires);
    }
    bool accept(const Update &u, bool initial, bool controller, uint64_t now, int64_t wall) {
        if (!initial && (!active || expired(now, wall))) return false;
        if (initial ? sequence != 0 || u.sequence != 1 : u.sequence <= sequence)
            return false;
        if (controller && !initial && u.sequence != requested) return false;
        if (u.state != 1 || u.grant.empty() || !u.valid || u.valid > 60000 || u.expires <= wall ||
            u.bps != 5000000 || (!initial && u.grant != grant))
            throw wire::Invalid{};
        auto remaining = std::min<uint64_t>(u.valid, uint64_t(u.expires - wall));
        if (now > UINT64_MAX - remaining) throw wire::Invalid{};
        sequence = u.sequence;
        requested = std::max(requested, sequence);
        grant = u.grant;
        expires = u.expires;
        deadline = now + remaining;
        renewAt = now + 20000;
        active = true;
        return true;
    }
    bool terminal(const Update &u) const {
        return active && u.state != 1 && u.sequence >= sequence &&
               (u.grant.empty() || u.grant == grant);
    }
};
} // namespace ad::relayBudget
