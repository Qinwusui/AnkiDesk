#pragma once
#include "../session/cpace.hpp"
#include <chrono>
#include <string_view>

namespace ad {
// Only the Agent owns the reusable credential. It never enters a signal,
// worker, argv, log or presentation snapshot. Like Android, CPace uses the
// exact UTF-8 bytes of the locally supplied password, without normalization.
struct AccessSecret {
    auth::Secret<512> bytes;
    size_t size = 0;
    auth::View get() const { return {bytes.data.data(), size}; }
    bool present() const { return size != 0; }
    void clear() {
        bytes.clear();
        size = 0;
    }
    static bool valid(std::string_view text, bool setting = false) {
        return text.size() >= (setting ? 6u : 1u) && text.size() <= 512 && text.find('\0') == text.npos &&
               text.find_first_not_of(" \n\r\t") != text.npos;
    }
    void set(std::string_view text) {
        auth::require(valid(text));
        clear();
        std::copy(text.begin(), text.end(), bytes.data.begin());
        size = text.size();
    }
};
struct DesktopAccess {
    using Clock = std::chrono::steady_clock;
    AccessSecret permanent;
    bool force = false, control = true;
    unsigned attempts = 0;
    Clock::time_point retry{};
    bool locked(Clock::time_point now) const { return now < retry; }
    void charge(Clock::time_point now) {
        if (attempts < 9)
            ++attempts;
        if (attempts >= 3)
            retry = now + std::chrono::seconds(5u << (attempts - 3));
    }
    void passed() {
        attempts = 0;
        retry = {};
    }
    void configure(std::string_view value, bool required) {
        if (!value.empty())
            permanent.set(value);
        else
            permanent.clear();
        force = required && permanent.present();
        control = true;
        passed();
    }
};
} // namespace ad
