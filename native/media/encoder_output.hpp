#pragma once
#include <cstddef>
#include <deque>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace video {
// Each transform owns its own queue. A hold, encoder refresh or backend
// replacement cannot leak compressed units across the stream boundary.
class EncoderOutput {
    std::deque<std::vector<unsigned char>> ready;

  public:
    void clear() { ready.clear(); }
    void append(std::span<const unsigned char> bytes, std::span<const unsigned char> header = {}) {
        constexpr std::size_t limit = 4194304;
        if (ready.size() >= 4 || bytes.empty() || bytes.size() > limit || header.size() > limit - bytes.size())
            throw std::runtime_error("invalid encoder output");
        std::vector<unsigned char> unit;
        unit.reserve(header.size() + bytes.size());
        unit.insert(unit.end(), header.begin(), header.end());
        unit.insert(unit.end(), bytes.begin(), bytes.end());
        ready.emplace_back(std::move(unit));
    }
    void deliver(auto &send) {
        while (!ready.empty()) {
            auto bytes = std::move(ready.front());
            ready.pop_front();
            try {
                send(std::span<const unsigned char>(bytes));
            } catch (...) {
                clear(); // drop other units from the same revoked batch, too
                throw;
            }
        }
    }
    bool pump(auto poll, auto fallback, auto &send) {
        try {
            poll();
        } catch (const std::exception &) {
            clear();
            fallback();
            return false;
        }
        // A local stop, revocation or send error must propagate. Never retry
        // the callback as part of fallback or re-encode the submitted input.
        deliver(send);
        return true;
    }
};
} // namespace video
