#pragma once
#include "../transfer/send.hpp"
#include "input.hpp"
#include "clipboard_png.hpp"
#include <deque>
#include <mutex>
#include <atomic>
#include <optional>

// Wire-compatible with Kotlin SessionExchange. Only small explicit clipboard
// transfers live here. Files require their own independently approved lease.
namespace ad::exchange {
using transfer::Bytes;
using transfer::require;
using transfer::View;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr size_t chunk = 16384;
constexpr size_t limit(unsigned kind) { return kind == 0 ? 65536 : kind == 1 ? png::maxBytes : 0; }
enum Type : uint8_t { hello = 1, offer = 2, accept = 3, decline = 4, data = 5, ack = 6, abort = 7 };
struct Content {
    unsigned kind = 0;
    Bytes bytes;
};
inline void validate(const Content &c) {
    require(!c.bytes.empty() && c.bytes.size() <= limit(c.kind));
    if (c.kind == 0) {
        // Validate complete Unicode code points, without the input event's
        // 4096 byte transport limit. Never interpret a file URL as a file.
        input::unicode({reinterpret_cast<const char *>(c.bytes.data()), c.bytes.size()}, limit(0));
    } else {
        require(png::inspect(c.bytes).bytes == c.bytes.size());
    }
}
inline void append(Bytes &out, uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8)
        out.push_back(uint8_t(value >> shift));
}
inline Bytes header(Type op, uint32_t id) {
    Bytes b{op};
    append(b, id);
    return b;
}
struct State {
    bool ready = false;
    uint32_t offerId = 0;
    unsigned kind = 0, size = 0;
    std::string result;
    bool busy = false;
    bool operator==(const State &) const = default;
};
class Exchange {
    struct Item {
        uint32_t id = 0, size = 0, offset = 0;
        Content value;
        transfer::Digest digest{};
        bool approved = false;
        Clock::time_point expires{};
        void clear() {
            sodium_memzero(value.bytes.data(), value.bytes.size());
            *this = Item{};
        }
    } rx, tx;
    uint32_t next = 0, highest = 0;
    bool started = false, peer = false, closed = false, images = true;
    std::string result;
    std::function<bool(View)> write;
    std::function<bool(const Content &)> publish;
    void packet(const Bytes &b) { require(!closed && write && write(b)); }
    void block(Clock::time_point now) {
        auto out = header(data, tx.id);
        append(out, tx.offset);
        auto end = std::min(tx.size, tx.offset + unsigned(chunk));
        require(end > tx.offset);
        out.insert(out.end(), tx.value.bytes.begin() + tx.offset, tx.value.bytes.begin() + end);
        tx.offset = end;
        tx.expires = now + 15s;
        packet(out);
    }

  public:
    // Set before starting a relayed worker; also revoke an in-flight image
    // if a future caller tightens the policy on an existing channel.
    void allowImages(bool value) {
        images = value;
        if (!images) {
            if (tx.id && tx.value.kind == 1) {
                auto id = tx.id;
                tx.clear();
                packet(header(abort, id));
            }
            if (rx.id && rx.value.kind == 1) {
                auto id = rx.id;
                rx.clear();
                packet(header(decline, id));
            }
        }
    }
    Exchange() = default;
    Exchange(const Exchange &) = delete;
    ~Exchange() { close(); }
    void close() {
        closed = true;
        rx.clear();
        tx.clear();
        write = {};
        publish = {};
    }
    void start(std::function<bool(View)> send, std::function<bool(const Content &)> receive) {
        require(!closed && !started && send && receive);
        write = std::move(send);
        publish = std::move(receive);
        started = true;
        packet({hello, 0});
    }
    State state() const {
        if (closed)
            return {};
        return {peer, rx.approved ? 0 : rx.id, rx.value.kind, rx.size, result, bool(tx.id || rx.approved)};
    }
    void offerContent(Content content, Clock::time_point now) {
        require(peer && !closed && !tx.id && next < INT32_MAX);
        if (!images && content.kind == 1) {
            result = "relay-blocked";
            return;
        }
        validate(content);
        tx.id = ++next;
        tx.size = uint32_t(content.bytes.size());
        tx.value = std::move(content);
        tx.expires = now + 90s;
        auto out = header(offer, tx.id);
        out.push_back(uint8_t(tx.value.kind));
        append(out, tx.size);
        out.push_back(0);
        auto digest = transfer::digest(tx.value.bytes);
        out.insert(out.end(), digest.begin(), digest.end());
        result = "offered";
        packet(out);
    }
    void decide(uint32_t id, bool yes, Clock::time_point now) {
        if (!peer || closed || !id || rx.id != id || rx.approved || now >= rx.expires)
            return;
        if (!yes) {
            rx.clear();
            packet(header(decline, id));
            result = "declined";
            return;
        }
        rx.approved = true;
        rx.expires = now + 15s;
        rx.value.bytes.reserve(rx.size);
        packet(header(accept, id));
        result = "receiving";
    }
    // Keep the data channel alive but revoke the outstanding, peer-specific
    // consent. Delayed ACKs, grants and chunks must not publish old content.
    void cancel() {
        if (tx.id) {
            auto id = tx.id;
            tx.clear();
            result = "cancelled";
            packet(header(abort, id));
        }
        if (rx.id) {
            auto id = rx.id;
            rx.clear();
            result = "cancelled";
            packet(header(decline, id));
        }
    }
    void tick(Clock::time_point now) {
        if (tx.id && now >= tx.expires) {
            packet(header(abort, tx.id));
            tx.clear();
            result = "timeout";
        }
        if (rx.id && now >= rx.expires) {
            packet(header(decline, rx.id));
            rx.clear();
            result = "timeout";
        }
    }
    void read(View bytes, Clock::time_point now) {
        require(started && !closed && !bytes.empty() && bytes.size() <= chunk + 16);
        tick(now);
        auto op = bytes.front();
        bytes = bytes.subspan(1);
        auto take = [&](unsigned count = 4) {
            require(bytes.size() >= count);
            uint32_t n = 0;
            for (unsigned i = 0; i < count; i++)
                n = n * 256 + bytes[i];
            bytes = bytes.subspan(count);
            return n;
        };
        if (op == hello) {
            require(!peer && bytes.size() == 1 && bytes[0] <= 1);
            peer = true;
            return;
        }
        require(peer);
        auto id = take();
        require(id > 0 && id <= INT32_MAX);
        if (op == offer) {
            auto kind = take(1), size = take(), name = take(1);
            require(bytes.size() == name + 32);
            if (id <= highest || rx.id || !size || size > limit(kind) || name) {
                packet(header(decline, id));
                return;
            }
            highest = id;
            if (!images && kind == 1) {
                packet(header(decline, id));
                result = "relay-blocked";
                return;
            }
            rx.id = id;
            rx.size = size;
            rx.value.kind = kind;
            rx.expires = now + 85s;
            std::copy_n(bytes.begin(), 32, rx.digest.begin());
            return;
        }
        if (op == abort) {
            require(bytes.empty());
            if (id == rx.id) {
                rx.clear();
                result = "cancelled";
            }
            return;
        }
        if (op == data) {
            auto offset = take();
            if (rx.id != id)
                return;
            require(rx.approved && offset == rx.value.bytes.size() && !bytes.empty() &&
                    bytes.size() <= chunk && offset + bytes.size() <= rx.size);
            rx.expires = now + 15s;
            rx.value.bytes.insert(rx.value.bytes.end(), bytes.begin(), bytes.end());
            auto done = uint32_t(rx.value.bytes.size());
            if (done == rx.size) {
                require(transfer::digest(rx.value.bytes) == rx.digest);
                validate(rx.value);
                bool ok = publish(rx.value);
                rx.clear();
                if (!ok) {
                    result = "failed";
                    packet(header(decline, id));
                    return;
                }
                result = "received";
            }
            auto reply = header(ack, id);
            append(reply, done);
            packet(reply);
            return;
        }
        require(op == ack || op == accept || op == decline);
        auto count = op == ack ? take() : 0;
        require(bytes.empty());
        if (tx.id != id)
            return;
        if (op == decline) {
            tx.clear();
            result = "declined";
            return;
        }
        if (op == accept) {
            require(!tx.approved);
            tx.approved = true;
            result = "sending";
            block(now);
            return;
        }
        require(tx.approved && tx.offset && count == tx.offset);
        if (count == tx.size) {
            tx.clear();
            result = "delivered";
        } else
            block(now);
    }
};
// Network callbacks can only enqueue bounded frames. Local decisions and OS
// clipboard access happen on the worker main thread, after authentication.
class Pending {
    std::mutex mutex;
    std::deque<Bytes> packets;
    bool enabled = false, failed = false;

  public:
    void authorize() {
        std::lock_guard lock(mutex);
        enabled = true;
    }
    bool allowed() {
        std::lock_guard lock(mutex);
        return enabled && !failed;
    }
    void fail() {
        std::lock_guard lock(mutex);
        failed = true;
        packets.clear();
    }
    void push(const void *data, size_t length) noexcept {
        std::lock_guard lock(mutex);
        if (!enabled || failed)
            return;
        if (!data || !length || length > chunk + 16 || packets.size() >= 16) {
            failed = true;
            return;
        }
        try {
            auto p = static_cast<const unsigned char *>(data);
            packets.emplace_back(p, p + length);
        } catch (...) {
            failed = true;
        }
    }
    Bytes pop() {
        std::lock_guard lock(mutex);
        require(!failed);
        if (packets.empty())
            return {};
        auto b = std::move(packets.front());
        packets.pop_front();
        return b;
    }
};
} // namespace ad::exchange
