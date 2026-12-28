#pragma once
#include "control.hpp"
#include <chrono>
#include <atomic>
#include <mutex>

namespace ad::control {
// A challenge must make the round trip on the already authenticated DTLS
// session. Neither video traffic nor a new signaling socket extends this clock.
class Pulse {
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    bool enabled = false, host = false, started = false, holding = false, terminal = false;
    Time last{}, next{}, until{}, replyAfter{}, sentAt{};
    int measuredRtt = -1;
    bool awaitingEpoch = false, restarting = false, restartRequested = false;
    std::string nonce;
    std::mutex lock;
    std::string epoch;
    std::atomic_bool blocked{false};
    static std::string random() {
        std::string n(16, '\0');
        randombytes_buf(n.data(), n.size());
        return n;
    }
    void quarantine(Time now) {
        if (holding)
            return;
        holding = true;
        blocked = true;
        measuredRtt = -1;
        // Never send delayed clicks or keys after a path change. The next
        // authenticated host challenge selects a new input epoch.
        if (host) {
            std::lock_guard guard(lock);
            epoch = random();
        }
        // Loss detection itself uses up part of the 15 s budget. A late
        // transport callback must not buy a second, longer grace period.
        until = last + std::chrono::seconds(15);
        next = now;
        nonce.clear();
    }

  public:
    void start(bool supported, bool hosting, Time now) {
        require(!started);
        started = true;
        enabled = supported;
        host = hosting;
        last = next = now;
    }
    // Invalidate every queued packet, including events delayed in SCTP while
    // a takeover was awaiting consent. Only the authenticated Host rotates.
    void rotateInput() {
        require(enabled && host && !terminal);
        std::lock_guard guard(lock);
        epoch = random();
        awaitingEpoch = true;
        nonce.clear();
        next = Time{};
    }
    // Owner thread only. Clearing the nonce at rotation ensures the next
    // matching reply acknowledges a challenge carrying the new epoch.
    bool epochConfirmed() const { return enabled && host && !awaitingEpoch && !blocked && !terminal; }
    int rttMs() const { return measuredRtt; }
    bool supported() const { return enabled; }
    bool suspended() const { return blocked; }
    bool expired() const { return terminal; }
    // No delayed round trip from the old path can unlock a restart. Do not
    // reset last/until: gathering, WSS rejoin and the new probe share 15 s.
    void requestRestart(Time now) {
        require(started && !terminal);
        if (!enabled && !holding) {
            // Budget-only KMP peers need a bounded rotation gate even when
            // the ordinary desktop heartbeat was not negotiated.
            holding = true;
            blocked = true;
            until = now + std::chrono::seconds(15);
        } else
            quarantine(now);
        restartRequested = true;
    }
    void beginRestart(Time now) {
        require(holding && !restarting && !terminal && now < until);
        restartRequested = false;
        restarting = true;
        nonce.clear();
    }
    void finishRestart(Time now) {
        require(restarting && holding && !terminal && now < until);
        if (host && enabled)
            rotateInput();
        if (!enabled) {
            holding = false;
            blocked = false;
        }
        restarting = false;
        next = now;
    }
    bool tick(Time now, bool disconnected, auto send) {
        if (terminal)
            return false;
        if (!enabled) {
            if (holding && now >= until) {
                terminal = true;
                return false;
            }
            return holding || !disconnected;
        }
        if (disconnected || now - last >= std::chrono::seconds(3))
            quarantine(now);
        if (holding && now >= until) {
            terminal = true;
            return false;
        }
        if (!disconnected && !restarting && !restartRequested && now >= next) {
            if (nonce.empty()) {
                nonce = random();
                sentAt = now;
            }
            auto body = data(1, nonce);
            if (host && !epoch.empty())
                body += data(3, epoch);
            send(data(11, body));
            next = now + std::chrono::seconds(1);
        }
        return true;
    }
    void read(View payload, Time now, auto send, auto resetInput) {
        require(enabled && !terminal);
        // A queued reply may be drained before the next tick after OS sleep.
        // Never let it extend a grace period that has already elapsed.
        if (now - last >= std::chrono::seconds(3))
            quarantine(now);
        if (holding && now >= until) {
            terminal = true;
            return;
        }
        if (restarting || restartRequested)
            return;
        auto challenge = single(payload, 2, 1).bytes;
        require(challenge.size() == 16);
        bool reply = false;
        View token;
        Reader r(payload);
        while (auto f = r.next()) {
            if (f->tag == 1)
                continue;
            if (f->tag == 2) {
                require(!reply && f->type == 0 && f->value == 1);
                reply = true;
            } else if (f->tag == 3) {
                require(!host && token.empty() && f->type == 2 && f->bytes.size() == 16);
                token = f->bytes;
            } else
                throw auth::Invalid{};
        }
        if (reply) {
            require(token.empty());
            if (nonce.empty() || challenge != nonce)
                return;
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - sentAt).count();
            measuredRtt = ms >= 0 && ms <= 15000 ? int(ms) : -1;
            nonce.clear();
            last = now;
            awaitingEpoch = false;
            holding = false;
            blocked = false;
            return;
        }
        if (now < replyAfter)
            return;
        if (!token.empty() && token != epoch) {
            resetInput();
            std::lock_guard guard(lock);
            epoch = token;
        }
        send(data(11, data(1, challenge) + number(2, 1)));
        replyAfter = now + std::chrono::milliseconds(50);
    }
    Bytes wrap(View event) {
        std::lock_guard guard(lock);
        if (blocked)
            return {};
        if (epoch.empty())
            return Bytes(event);
        return std::string(1, '\0') + epoch + Bytes(event);
    }
    View unwrap(View event) {
        std::lock_guard guard(lock);
        if (blocked || event.empty())
            return {};
        if (epoch.empty())
            return event.front() == '\0' ? View{} : event;
        if (event.size() <= 17 || event.front() != '\0' || event.substr(1, 16) != epoch)
            return {};
        return event.substr(17);
    }
};
} // namespace ad::control
