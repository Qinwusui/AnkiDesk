#pragma once
#include <atomic>
#include <cstdint>

namespace ad {
enum class KeyResult : uint8_t { ready, access, missing, unavailable };
enum class KeyChoice : uint8_t { stop, retry, authorize };

// A single waiting Agent and a single local menu. A late dialog response
// must not grant the next key read, even if the failure looks identical.
class KeyGate {
    std::atomic<uint64_t> request{0};
    uint64_t serial = 0; // Agent thread only
    static constexpr uint64_t decision = 0x80;

  public:
    uint64_t publish(KeyResult problem) {
        const auto ticket = (++serial << 8) | static_cast<uint8_t>(problem);
        request = ticket;
        return ticket;
    }
    uint64_t pending() const {
        auto ticket = request.load();
        return ticket & decision ? 0 : ticket;
    }
    static KeyResult problem(uint64_t ticket) { return static_cast<KeyResult>(ticket & 0x7f); }
    bool answer(uint64_t ticket, KeyChoice choice) {
        if (!ticket || ticket & decision || choice == KeyChoice::stop ||
            (choice == KeyChoice::authorize && problem(ticket) != KeyResult::access))
            return false;
        const auto reply = (ticket & ~uint64_t{255}) | decision | static_cast<uint8_t>(choice);
        return request.compare_exchange_strong(ticket, reply);
    }
    KeyChoice take(uint64_t ticket) {
        auto value = request.exchange(0);
        if (!(value & decision) || (value >> 8) != (ticket >> 8))
            return KeyChoice::stop;
        return static_cast<KeyChoice>(value & 0x7f);
    }
};
} // namespace ad
