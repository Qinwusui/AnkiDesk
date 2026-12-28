#pragma once
#include "input.hpp"
#include "keys.hpp"
#include "shortcuts.hpp"
#include <functional>
#include <mutex>
#include <chrono>
#include <deque>

namespace ad::input {
// No touch/system actions are advertised by desktop Hosts. Inbound and outbound
// grants are intentionally independent, with no default authority.
inline constexpr Grant desktopInput{true, true, false, true, false};
class Inbox {
    std::mutex lock;
    std::deque<Event> events;
    bool accepting = false, failed = false;

  public:
    void enable() {
        std::lock_guard l(lock);
        valid(!failed && !accepting);
        accepting = true;
    }
    void close() {
        std::lock_guard l(lock);
        accepting = false;
        events.clear();
    }
    void push(bool pointer, View data) noexcept {
        std::lock_guard l(lock);
        if (!accepting || failed)
            return;
        try {
            auto e = decode(pointer, data);
            if (pointer && !events.empty() && std::holds_alternative<Move>(events.back())) {
                if (std::get<Move>(e).seq > std::get<Move>(events.back()).seq)
                    events.back() = std::move(e);
                return;
            }
            valid(events.size() < 256);
            events.emplace_back(std::move(e));
        } catch (...) {
            failed = true;
            events.clear();
        }
    }
    std::optional<Event> take() {
        std::lock_guard l(lock);
        valid(!failed);
        if (!accepting || events.empty())
            return {};
        auto e = std::move(events.front());
        events.pop_front();
        return e;
    }
};
// Always drain on the owning UI thread. A failed input, revoked local
// permission or closed transport invalidates this grant and releases its holds.
class HostInput {
    Inbox &inbox;
    std::function<bool(const Event &, bool)> deliver;
    bool allowSecureAttention = false;
    Pressed state;
    bool active = false;
    Grant hostGrant() const { return {true, true, false, true, false, allowSecureAttention}; }

  public:
    explicit HostInput(Inbox &in, bool allowSas = false)
        : inbox(in), allowSecureAttention(allowSas), state(hostGrant()) {}
    HostInput(const HostInput &) = delete;
    void start(std::function<bool(const Event &, bool)> sink) {
        valid(!deliver && bool(sink));
        deliver = std::move(sink);
        inbox.enable();
        active = true;
    }
    void stop() noexcept {
        if (!active)
            return;
        active = false;
        inbox.close();
        for (const auto &e : state.revoke()) {
            try {
                deliver(e, true);
            } catch (...) {
            }
        }
    }
    void resume() {
        if (!deliver || active)
            return;
        state = Pressed(hostGrant());
        inbox.enable();
        active = true;
    }
    ~HostInput() { stop(); }
    bool drain(auto permit) {
        if (!active)
            return true;
        try {
            for (unsigned n = 0; n < 24; n++) {
                if (!permit()) {
                    stop();
                    return false;
                }
                auto e = inbox.take();
                if (!e)
                    break;
                if (auto k = std::get_if<Key>(&*e); k && !nativeKey(k->usage))
                    continue;
                if (!state.deliverLocal(*e, deliver)) {
                    stop();
                    return false;
                }
            }
            return true;
        } catch (...) {
            stop();
            return false;
        }
    }
};
// Bound a single local input-method commit independently from the wire
// frame. The remote protocol and its per-message limit do not change.
constexpr size_t maxTextCommit = 32768;
// Bound to one viewer window after verification and first presentation. UI
// callbacks are never allowed to throw across an Objective-C or Win32 boundary.
class ViewerInput {
    std::function<bool(const Frame &)> send;
    KeyTarget target = KeyTarget::desktop;
    Pressed state;
    bool focused = false, failed = false;
    uint64_t sequence = 0;
    Position last{};
    std::array<bool, 4> held{};
    std::array<bool, 256> physical{};
    bool write(const Event &e) noexcept {
        try {
            if (send && send(encode(e)))
                return true;
        } catch (...) {
        }
        failed = true;
        return false;
    }
    void submit(const Event &e) noexcept {
        if (!enabled())
            return;
        try {
            if (state.accept(e))
                write(e);
        } catch (...) {
            failed = true;
        }
    }

  public:
    ViewerInput() = default;
    ViewerInput(const ViewerInput &) = delete;
    ~ViewerInput() { focus(false); }
    bool enabled() const { return focused && send && !failed; }
    bool good() const { return !failed; }
    void bind(std::function<bool(const Frame &)> wire, KeyTarget peer = KeyTarget::desktop) {
        valid(!send && bool(wire));
        target = peer;
        send = std::move(wire);
    }
    void focus(bool value) noexcept {
        if (!send || focused == value)
            return;
        focused = value;
        if (!value) {
            for (auto &e : state.revoke())
                write(e);
            held.fill(false);
            physical.fill(false);
        } else {
            auto permissions = desktopInput;
            permissions.system = target == KeyTarget::androidNavigation;
            permissions.secureAttention = target == KeyTarget::desktopSecure;
            state = Pressed(permissions);
        }
    }
    void disconnect() noexcept {
        focus(false);
        send = {};
        target = KeyTarget::desktop;
    }
    void move(Position p) noexcept {
        if (enabled()) {
            last = p;
            submit(Move{++sequence, p});
        }
    }
    void button(unsigned b, bool down, std::optional<Position> p) noexcept {
        if (!enabled() || !b || b > 3 || held[b] == down || (!p && down))
            return;
        held[b] = down;
        if (p)
            last = *p;
        submit(Button{b, down, last});
    }
    bool dragging() const { return held[1] || held[2] || held[3]; }
    void wheel(float x, float y, Position p) noexcept {
        if (!enabled())
            return;
        last = p;
        submit(Wheel{std::clamp(x, -4096.f, 4096.f), std::clamp(y, -4096.f, 4096.f), p});
    }
    bool pressed(unsigned usage) const { return usage < physical.size() && physical[usage]; }
    KeyTarget peer() const { return target; }
    bool canChoose() const {
        return enabled() && !dragging() && std::none_of(physical.begin(), physical.end(), [](bool v) { return v; });
    }
    bool choose(unsigned index) noexcept {
        auto item = shortcut(target, index);
        if (!item || !canChoose())
            return false;
        if (item->action) {
            submit(System{item->action});
        } else {
            auto modifier = editingModifier(target);
            if (item->edit)
                key(modifier, true);
            key(item->usage, true);
            key(item->usage, false);
            if (item->edit)
                key(modifier, false);
        }
        // A broken channel must not accept the next menu event. The same
        // focus cleanup used on disconnect unwinds any outstanding holds.
        if (!good())
            focus(false);
        return good();
    }
    void key(unsigned usage, bool down) noexcept {
        if (!enabled() || !nativeKey(usage) || (!down && !pressed(usage)))
            return;
        if (usage >= 0xe0 && pressed(usage) == down)
            return;
        physical[usage] = down;
        submit(Key{usage, down});
    }
    void text(View text) noexcept {
        if (!enabled() || text.empty() || text.size() > maxTextCommit)
            return;
        try {
            // Check the entire commit before publishing even the first byte.
            unicode(text, maxTextCommit);
            while (enabled() && !text.empty()) {
                size_t n = std::min<size_t>(text.size(), 4096);
                if (n < text.size()) {
                    while (n && (uint8_t(text[n]) & 0xc0) == 0x80)
                        --n;
                    if (n && text[n - 1] == '\r' && text[n] == '\n')
                        --n;
                }
                if (!n)
                    return;
                submit(Text{std::string(text.substr(0, n))});
                text.remove_prefix(n);
            }
        } catch (...) {
        }
    }
};
} // namespace ad::input
