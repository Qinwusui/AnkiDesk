#pragma once
// FileStream.kt packet format. Access grants and local source selection belong
// to the caller. Never accept filesystem paths from a wire message.
#include "file_limits.hpp"
#include <sodium.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
namespace ad::transfer {
using Bytes = std::vector<unsigned char>;
using View = std::span<const unsigned char>;
using Digest = std::array<unsigned char, 32>;
constexpr size_t payload = 16320;
constexpr uint64_t ackEvery = 12, window = 36;
enum Op : unsigned char {
    offer = 1,
    accept = 2,
    begin = 3,
    meta = 4,
    resume = 5,
    data = 6,
    endFile = 7,
    ack = 8,
    finish = 9,
    received = 10,
    close = 11,
    stop = 12,
    alreadyComplete = 13
};
struct Interrupted : std::runtime_error {
    using std::runtime_error::runtime_error;
};
// STOP(1) is a peer pause, not a corrupt chunk. Only the exact two-byte
// frame is recognized; it is never evidence of successful delivery.
struct PeerPaused final : Interrupted {
    PeerPaused() : Interrupted("peer paused") {}
};
inline void require(bool ok) {
    if (!ok)
        throw Interrupted("invalid transfer");
}
struct Sha256 {
    crypto_hash_sha256_state state;
    Sha256() { crypto_hash_sha256_init(&state); }
    void add(View v) { crypto_hash_sha256_update(&state, v.data(), v.size()); }
    Digest value() const {
        auto copy = state;
        Digest d{};
        crypto_hash_sha256_final(&copy, d.data());
        return d;
    }
};
inline Digest digest(View v) {
    Sha256 h;
    h.add(v);
    return h.value();
}
inline std::string hex(const Digest &d) {
    char text[65];
    sodium_bin2hex(text, sizeof(text), d.data(), d.size());
    return text;
}
struct Packet {
    Bytes value;
    explicit Packet(Op op) : value{op} {}
    void integer(uint64_t x, unsigned n) {
        require(n <= 8);
        for (unsigned i = n; i > 0; --i)
            value.push_back(static_cast<unsigned char>(x >> ((i - 1) * 8)));
    }
    void append(View v) { value.insert(value.end(), v.begin(), v.end()); }
    // DataOutputStream.writeUTF uses modified UTF-8 for UTF-16 code units.
    void text(std::u16string_view str) {
        require(str.size() <= 1024);
        size_t p = value.size();
        integer(0, 2);
        for (auto c : str) {
            if (c >= 1 && c < 128)
                value.push_back(uint8_t(c));
            else {
                if (c > 0x7ff) {
                    value.push_back(0xe0 | (c >> 12));
                    value.push_back(0x80 | ((c >> 6) & 63));
                } else
                    value.push_back(0xc0 | (c >> 6));
                value.push_back(0x80 | (c & 63));
            }
        }
        auto n = value.size() - p - 2;
        value[p] = uint8_t(n >> 8);
        value[p + 1] = uint8_t(n);
    }
};
struct Reader {
    Bytes buffer;
    size_t pos = 1;
    Reader(Bytes bytes, Op expected) : buffer(std::move(bytes)) {
        require(!buffer.empty() && buffer.size() <= 16400);
        if (buffer.front() == stop) {
            if (buffer.size() == 2 && buffer[1] == 1)
                throw PeerPaused{};
            throw Interrupted("peer stopped");
        }
        require(buffer.front() == expected);
    }
    uint64_t integer(size_t n) {
        require(n <= 8 && n <= buffer.size() - pos);
        uint64_t x = 0;
        while (n--)
            x = (x << 8) | buffer[pos++];
        return x;
    }
    Digest hash() {
        Digest d{};
        require(buffer.size() - pos == d.size());
        std::copy_n(buffer.begin() + pos, d.size(), d.begin());
        pos += d.size();
        return d;
    }
    void end() const { require(pos == buffer.size()); }
};
// Reject noncanonical modified UTF-8 before validating path components. Accept
// supplementary characters as UTF-16 pairs (the Android wire representation).
inline std::u16string text(Reader &r, size_t maxUnits) {
    auto length = r.integer(2);
    require(length <= maxUnits * 3 && length <= r.buffer.size() - r.pos);
    auto end = r.pos + length;
    std::u16string result;
    auto next = [&]() {
        require(r.pos < end);
        int c = r.buffer[r.pos++];
        require((c & 0xc0) == 0x80);
        return c & 63;
    };
    bool high = false;
    while (r.pos < end) {
        uint32_t c = r.buffer[r.pos++];
        if ((c & 0xf0) == 0xe0) {
            c = ((c & 15) << 6) | next();
            c = (c << 6) | next();
            require(c >= 0x800);
        } else if ((c & 0xe0) == 0xc0) {
            c = ((c & 31) << 6) | next();
            require(c >= 0x80);
        } else
            require(c > 0 && c < 0x80);
        require((c >= 0xdc00 && c <= 0xdfff) == high);
        high = c >= 0xd800 && c <= 0xdbff;
        require(result.size() < maxUnits);
        result.push_back(char16_t(c));
    }
    require(!high);
    return result;
}
// For display only. Never turn a peer's label into a local path, link or rich text.
inline bool validLabel(std::u16string_view label) {
    return !label.empty() && label.size() <= 1024 && std::none_of(label.begin(), label.end(), [](char16_t c) {
        return c < 32 || (c >= 127 && c <= 159) || (c >= 0x2028 && c <= 0x202e) ||
               (c >= 0x2066 && c <= 0x2069) || c == 0x200e || c == 0x200f || c == 0x061c;
    });
}
struct Entry {
    int parent;
    std::u16string name;
    bool directory;
    uint64_t size, modified;
    Packet metadata() const {
        Packet p(meta);
        p.integer(uint32_t(parent), 4);
        p.text(name);
        p.integer(directory, 1);
        p.integer(size, 8);
        p.integer(modified, 8);
        return p;
    }
};
struct Manifest {
    std::vector<Entry> entries;
    uint64_t total = 0;
    Sha256 hash;
    void add(Entry item) {
        require(entries.size() < 100000 && item.parent >= -1 && item.parent < int(entries.size()) &&
                (item.parent < 0 || entries[item.parent].directory));
        require((!item.directory || item.size == 0) && item.size <= uint64_t(INT64_MAX) - total);
        require(!item.name.empty() && item.name.size() <= 240 && item.name.back() != u'.' &&
                item.name.back() != u' ' && item.name.find_first_of(u"/\\:*?\"<>|") == std::u16string::npos);
        size_t utf8 = 0;
        bool high = false;
        for (auto c : item.name) {
            require(c >= 32 && (c < 127 || c > 159));
            require((c >= 0xdc00 && c <= 0xdfff) == high);
            high = c >= 0xd800 && c <= 0xdbff;
            utf8 += c < 128 ? 1 : c < 2048 ? 2 : c >= 0xd800 && c <= 0xdfff ? 2 : 3;
        }
        require(!high && utf8 <= 240);
        auto base = item.name.substr(0, item.name.find(u'.'));
        for (auto &c : base)
            if (c >= u'a' && c <= u'z')
                c -= 32;
        require(base != u"CON" && base != u"NUL" && base != u"AUX" && base != u"PRN");
        require(!(base.size() == 4 && (base.starts_with(u"COM") || base.starts_with(u"LPT")) &&
                  base[3] >= u'1' && base[3] <= u'9'));
        total += item.size;
        hash.add(item.metadata().value);
        entries.push_back(std::move(item));
    }
};
struct Wire {
    virtual void send(View bytes) = 0;
    virtual Bytes receive() = 0;
    // Single reader. Non-RTC transports can still wait for the normal window.
    virtual bool pending() { return false; }
    virtual ~Wire() = default;
};
struct Source {
    virtual void open(size_t i, const Entry &entry) = 0;
    virtual void read(std::span<unsigned char> target) = 0;
    virtual void verify() = 0;
    virtual ~Source() = default;
};
// Account only fresh file content. An inbound task paces consumption before
// publishing progress and ACK, bounding the sender by the existing wire window.
// Poll live limit changes during long waits, including removal of a limit.
struct FilePacer {
  private:
    using Clock = std::chrono::steady_clock;
    Clock::time_point previous{};
    uint64_t previousRate = 0;
    // Byte-nanoseconds: carry fractional bytes and OS timer overshoot into the
    // next chunk. Never build up a large burst across stalls or a rate change.
    uint64_t credit = 0;
    static constexpr uint64_t second = 1000000000ULL;
    static constexpr uint64_t horizon = 50000000ULL;
    void accrue(Clock::time_point now, uint64_t rate) {
        if (previousRate && rate == previousRate) {
            auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(now - previous).count();
            credit = std::min(credit + std::min<uint64_t>(ns, horizon) * rate, rate * horizon);
        } else
            credit = 0;
        previousRate = rate;
        previous = now;
    }

  public:
    std::function<uint64_t()> limit = [] { return 0; };
    std::function<bool()> cancelled = [] { return false; };
    void pace(size_t bytes) {
        require(bytes <= payload);
        uint64_t debt = bytes * second;
        while (debt) {
            if (cancelled())
                throw Interrupted("cancelled");
            const uint64_t rate = limit();
            require(rate <= FileLimits::maxRate);
            if (!rate) {
                previousRate = credit = 0;
                return;
            }
            auto now = Clock::now();
            accrue(now, rate);
            auto paid = std::min(debt, credit);
            credit -= paid;
            debt -= paid;
            if (!debt)
                return;
            const auto nanos = debt / rate + (debt % rate != 0);
            std::this_thread::sleep_until(now + std::chrono::nanoseconds(std::min(nanos, horizon)));
        }
    }
};
class Sender : public FilePacer {
    Wire &wire;
    uint64_t sent = 0, confirmed = 0, reported = 0;
    // ACK counts metadata, chunks and file terminators, not bytes. Remember
    // the absolute byte position at each outstanding ACK boundary only.
    static_assert(window % ackEvery == 0);
    std::array<uint64_t, window / ackEvery> positions{};
    void report(uint64_t bytes, bool initial = false) {
        require(bytes >= reported);
        if (initial || bytes != reported) {
            reported = bytes;
            progress(bytes);
        }
    }
    void acknowledge() {
        Reader response(wire.receive(), ack);
        auto count = response.integer(8);
        response.end();
        require(count == confirmed + ackEvery && count <= sent);
        confirmed = count;
        report(positions[(count / ackEvery) % positions.size()]);
    }
    void put(const Packet &p, uint64_t position = 0) {
        if (sent - confirmed >= window)
            acknowledge();
        wire.send(p.value);
        ++sent;
        if (sent % ackEvery == 0)
            positions[(sent / ackEvery) % positions.size()] = position;
        // Slow transfers need not fill 36 packets to make progress visible.
        while (sent - confirmed >= ackEvery && wire.pending())
            acknowledge();
    }
    void drain() {
        while (sent - confirmed >= ackEvery)
            acknowledge();
    }

  public:
    std::function<void(uint64_t)> progress = [](uint64_t) {};
    std::function<void(uint64_t, uint64_t)> verifying = [](uint64_t, uint64_t) {};
    std::function<void()> approved = [] {};
    bool paste = false;
    std::function<bool(const std::u16string &)> confirmDestination;
    std::function<void(uint64_t)> cursorReady = [](uint64_t) {};
    explicit Sender(Wire &stream) : wire(stream) {}
    void run(std::u16string_view id, const Manifest &m, Source &source) {
        require(id.size() == 36 && !m.entries.empty() && !sent);
        Packet header(offer);
        header.text(id);
        header.text(m.entries.front().name);
        header.integer(m.entries.size(), 4);
        header.integer(m.total, 8);
        auto hash = hex(m.hash.value());
        header.text(std::u16string(hash.begin(), hash.end()));
        header.integer(paste ? 1 : 0, 1);
        wire.send(header.value);
        auto response = wire.receive();
        if (response == Bytes{alreadyComplete}) {
            wire.send(Packet(close).value);
            return;
        }
        Reader accepted(std::move(response), accept);
        const auto label = text(accepted, 1024);
        accepted.end();
        if (paste) {
            require(validLabel(label) && bool(confirmDestination));
            if (!confirmDestination(label)) {
                wire.send(Bytes{stop, 2});
                throw Interrupted("destination not confirmed");
            }
        } else
            require(label.empty());
        approved();
        wire.send(Packet(begin).value);
        for (const auto &e : m.entries) {
            if (cancelled())
                throw Interrupted("cancelled");
            put(e.metadata());
        }
        drain();
        Reader cursor(wire.receive(), resume);
        auto start = cursor.integer(4), offset = cursor.integer(8);
        auto prefix = cursor.hash();
        cursor.end();
        require(start <= m.entries.size() &&
                offset <= (start < m.entries.size() ? m.entries[start].size : 0));
        cursorReady(offset);
        uint64_t done = 0;
        for (size_t i = 0; i < start; ++i)
            done += m.entries[i].size;
        if (start == m.entries.size() || m.entries[start].directory)
            report(done, true);
        std::array<unsigned char, payload> buf{};
        for (size_t i = start; i < m.entries.size(); ++i) {
            const Entry &e = m.entries[i];
            if (e.directory)
                continue;
            source.open(i, e);
            Sha256 file;
            uint64_t pos = 0;
            const auto skip = i == start ? offset : 0;
            auto load = [&](uint64_t remaining) {
                if (cancelled())
                    throw Interrupted("cancelled");
                auto chunk = std::span(buf).first(std::min<uint64_t>(buf.size(), remaining));
                source.read(chunk);
                file.add(chunk);
                return chunk;
            };
            while (pos < skip)
                pos += load(skip - pos).size();
            if (skip && file.value() != prefix)
                throw Interrupted("resume prefix mismatch");
            // Only a freshly authenticated cursor and matching prefix may
            // credit prior bytes. Later files must not credit unacked data.
            if (i == start)
                report(done + pos, true);
            while (pos < e.size) {
                auto chunk = load(e.size - pos);
                pace(chunk.size());
                Packet p(data);
                p.integer(i, 4);
                p.integer(pos, 8);
                p.append(digest(chunk));
                p.append(chunk);
                put(p, done + pos + chunk.size());
                pos += chunk.size();
            }
            source.verify();
            Packet end(endFile);
            end.integer(i, 4);
            end.append(file.value());
            put(end, done + pos);
            done += pos;
            verifying(done, e.size);
        }
        drain();
        wire.send(Packet(finish).value);
        Reader(wire.receive(), received).end();
        report(m.total); // final partial group has no separate ACK
        wire.send(Packet(close).value);
    }
};
} // namespace ad::transfer
