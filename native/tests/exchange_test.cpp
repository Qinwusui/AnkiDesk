#include "../session/exchange.hpp"
#include <cassert>
#include <iostream>
namespace ex = ad::exchange;
using namespace std::chrono_literals;
static void reject(auto f) {
    try {
        f();
        assert(false);
    } catch (const std::exception &) {
    }
}
struct Pair {
    ex::Exchange a, b;
    ex::Clock::time_point now{};
    std::deque<ex::Bytes> ab, ba;
    ex::Content stored;
    int writes = 0;
    bool permit = true;
    Pair() {
        a.start(
            [&](ex::View v) {
                ab.emplace_back(v.begin(), v.end());
                return true;
            },
            [](auto &) { return false; });
        b.start(
            [&](ex::View v) {
                ba.emplace_back(v.begin(), v.end());
                return true;
            },
            [&](const auto &c) {
                stored = c;
                writes++;
                return permit;
            });
        assert(ab.front() == ex::Bytes({1, 0}));
        forward();
        back();
    }
    void forward() {
        auto msg = std::move(ab.front());
        ab.pop_front();
        b.read(msg, now);
    }
    void back() {
        auto msg = std::move(ba.front());
        ba.pop_front();
        a.read(msg, now);
    }
    void propose(unsigned size = 1) {
        a.offerContent({0, ex::Bytes(size, 'x')}, now);
        assert(ab.front().size() == 43);
        forward();
    }
};
int main() {
    Pair p;
    p.propose(65536);
    p.b.decide(2, true, p.now);
    assert(p.ba.empty());
    p.b.decide(1, false, p.now);
    p.back();
    assert(!p.writes && p.a.state().result == "declined");
    p.propose(65536);
    p.b.decide(2, true, p.now);
    p.back();
    for (int i = 0; i < 4; i++) {
        p.forward();
        p.back();
    }
    assert(p.writes == 1 && p.stored.bytes.size() == 65536 && p.a.state().result == "delivered");
    Pair no;
    no.propose();
    reject([&] { no.b.read({ex::Bytes{5, 0, 0, 0, 1, 0, 0, 0, 0, 'x'}}, no.now); });
    assert(!no.writes);
    Pair corrupt;
    corrupt.propose();
    corrupt.b.decide(1, true, corrupt.now);
    corrupt.back();
    corrupt.ab.front().back() ^= 1;
    reject([&] { corrupt.forward(); });
    assert(!corrupt.writes);
    Pair switched;
    switched.propose(65536);
    switched.b.decide(1, true, switched.now);
    switched.back();
    switched.forward();
    switched.back();
    switched.b.cancel();
    switched.forward(); // chunk already in flight
    switched.back();
    assert(!switched.writes && !switched.b.state().busy && switched.a.state().result == "declined");
    switched.propose();
    switched.b.decide(2, true, switched.now);
    switched.a.cancel();
    switched.back(); // late approval cannot send content
    switched.forward();
    assert(!switched.writes && !switched.b.state().busy && switched.ab.empty());
    switched.propose();
    switched.b.decide(3, true, switched.now);
    switched.back();
    switched.forward();
    switched.back();
    assert(switched.writes == 1 && switched.a.state().result == "delivered");
    Pair stale;
    stale.propose();
    stale.now += 90s;
    stale.b.decide(1, true, stale.now);
    stale.b.tick(stale.now);
    stale.back();
    assert(!stale.writes && !stale.b.state().offerId);
    Pair failure;
    failure.permit = false;
    failure.propose();
    failure.b.decide(1, true, failure.now);
    failure.back();
    failure.forward();
    failure.back();
    assert(failure.a.state().result == "declined");
    reject([&] { p.a.offerContent({0, ex::Bytes(65537, 'x')}, p.now); });
    reject([&] { p.a.offerContent({1, ex::Bytes(33, 0)}, p.now); });
    Pair png;
    ex::Content image{1, {137, 80, 78, 71,  13,  10, 26, 10,  0,   0,  0,   13,  73,  72,  68, 82, 0,
                          0,   0,  1,  0,   0,   0,  1,  8,   4,   0,  0,   0,   181, 28,  12, 2,  0,
                          0,   0,  11, 73,  68,  65, 84, 120, 218, 99, 100, 248, 15,  0,   1,  5,  1,
                          1,   39, 24, 227, 102, 0,  0,  0,   0,   73, 69,  78,  68,  174, 66, 96, 130}};
    png.a.offerContent(image, png.now);
    png.forward();
    png.b.decide(1, true, png.now);
    png.back();
    png.forward();
    png.back();
    assert(png.stored.bytes == image.bytes && png.a.state().result == "delivered");
    // A valid IHDR alone is not a transferable image, even with an exact
    // transport digest. Do not hand malformed frames to the platform.
    auto invalidImage = image;
    invalidImage.bytes.resize(33);
    reject([&] { ex::validate(invalidImage); });
    Pair incomplete;
    auto offer = ex::header(ex::offer, 1);
    offer.insert(offer.end(), {1, 0, 0, 0, 33, 0});
    auto hash = ad::transfer::digest(invalidImage.bytes);
    offer.insert(offer.end(), hash.begin(), hash.end());
    incomplete.b.read(offer, incomplete.now);
    incomplete.b.decide(1, true, incomplete.now);
    auto data = ex::header(ex::data, 1);
    ex::append(data, 0);
    data.insert(data.end(), invalidImage.bytes.begin(), invalidImage.bytes.end());
    reject([&] { incomplete.b.read(data, incomplete.now); });
    assert(!incomplete.writes);
    for (size_t n = 0; n < image.bytes.size(); ++n)
        reject([&] { ex::png::inspect(ex::View(image.bytes).first(n)); });
    // Recompute the checksum so field validation, not just CRC rejection, is exercised.
    auto invalidHeader = [&](size_t index, uint8_t value) {
        auto bad = image.bytes;
        bad[index] = value;
        auto sum = ex::png::crc(ex::View(bad).subspan(12, 17));
        for (int i = 0; i < 4; ++i)
            bad[29 + i] = uint8_t(sum >> (24 - 8 * i));
        reject([&] { ex::png::inspect(bad); });
    };
    invalidHeader(24, 1); // gray with alpha requires 8 or 16 bits
    invalidHeader(25, 3); // palette missing
    invalidHeader(26, 2);
    invalidHeader(27, 2);
    invalidHeader(28, 2);
    auto extra = [&](const char *type, uint32_t bytes = 0) {
        ex::Bytes chunk;
        ex::append(chunk, bytes);
        chunk.insert(chunk.end(), type, type + 4);
        chunk.resize(8 + bytes);
        ex::append(chunk, ex::png::crc(ex::View(chunk).subspan(4)));
        auto altered = image;
        altered.bytes.insert(altered.bytes.begin() + 33, chunk.begin(), chunk.end());
        return altered;
    };
    ex::validate(extra("anKi"));
    // A valid ancillary chunk pads the sample to exactly 4 MiB. No
    // clipboard write can happen until all 256 chunks have arrived.
    const auto padding = ex::limit(1) - image.bytes.size() - 12;
    auto full = extra("anKi", padding);
    assert(full.bytes.size() == 4194304);
    reject([&] { ex::validate(extra("anKi", padding + 1)); });
    Pair boundary;
    boundary.a.offerContent(full, boundary.now);
    boundary.forward();
    boundary.b.decide(1, true, boundary.now);
    boundary.back();
    for (unsigned i = 0; i < 256; ++i) {
        assert(!boundary.writes && boundary.ab.size() == 1 && boundary.ab.front().size() == ex::chunk + 9);
        boundary.forward();
        boundary.back();
    }
    assert(boundary.writes == 1 && boundary.stored.bytes == full.bytes && boundary.ab.empty() &&
           boundary.a.state().result == "delivered");
    for (auto type : {"IHDR", "PLTE", "IEND", "AnKi", "acTL", "fcTL", "fdAT"})
        reject([&] { ex::validate(extra(type)); });
    invalidImage = image;
    invalidImage.bytes[43] ^= 1;
    reject([&] { ex::validate(invalidImage); });
    invalidImage = image;
    invalidImage.bytes.insert(invalidImage.bytes.end(), {0, 0, 0});
    reject([&] { ex::validate(invalidImage); });
    invalidImage = image;
    invalidImage.bytes[33] = 0xff;
    reject([&] { ex::validate(invalidImage); });
    image.bytes[16] = 1;
    reject([&] { png.a.offerContent(image, png.now); });
    Pair timeout;
    timeout.propose();
    timeout.b.decide(1, true, timeout.now);
    timeout.back();
    timeout.now += 16s;
    timeout.b.tick(timeout.now);
    timeout.forward();
    assert(!timeout.writes && timeout.b.state().result == "timeout");
    Pair forged;
    forged.propose();
    forged.b.decide(1, true, forged.now);
    forged.back();
    reject([&] { forged.a.read(ex::Bytes{6, 0, 0, 0, 1, 0, 0, 0, 2}, forged.now); });
    Pair malformed;
    malformed.propose();
    malformed.b.decide(1, true, malformed.now);
    malformed.back();
    malformed.ab.front()[8] = 1;
    reject([&] { malformed.forward(); });
    assert(!malformed.writes);
    Pair replay;
    replay.propose();
    replay.b.decide(1, false, replay.now);
    replay.back();
    auto prior = ex::header(ex::offer, 1);
    prior.insert(prior.end(), {0, 0, 0, 0, 1, 0});
    prior.resize(43);
    replay.b.read(prior, replay.now);
    assert(!replay.b.state().offerId && replay.ba.front()[0] == ex::decline);
    Pair truncated;
    reject([&] { truncated.b.read(ex::Bytes{2, 0}, truncated.now); });
    std::cout << "PASS clipboard exchange consent, decline, digest, timeout, bounds, partial receipt and "
                 "exact ACK, 4 MiB in 256 chunks\n";
}
