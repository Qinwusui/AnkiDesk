// This wire counts actual DATA lengths, independently of the sender. Force
// both delayed and eager ACK consumption, including partial groups spanning
// metadata, zero-byte files and terminators, without any real files or peers.
#include "../agent/transfer_retry.hpp"
#include "../transfer/send.hpp"
#include <cassert>
#include <deque>
#include <iostream>
namespace t = ad::transfer;

struct Pattern : t::Source {
    void open(size_t, const t::Entry &) override {}
    void read(std::span<unsigned char> target) override { std::fill(target.begin(), target.end(), 42); }
    void verify() override {}
};
struct Receiver : t::Wire {
    enum class Fault { none, shortAck, missingReceipt, badPrefix };
    struct Response {
        t::Bytes packet;
        uint64_t bytes;
    };
    std::deque<Response> incoming;
    bool eager, finished = false, closed = false;
    Fault fault;
    uint64_t packets = 0, written = 0, acknowledged = 0;
    const uint64_t prior;
    explicit Receiver(bool fast, Fault mode, uint64_t prefix) : eager(fast), fault(mode), prior(prefix) {}
    bool pending() override { return eager && !incoming.empty(); }
    void send(t::View packet) override {
        auto kind = packet.front();
        if (kind == t::offer) {
            t::Packet accept(t::accept);
            accept.text(u"");
            incoming.push_back({accept.value, 0});
        } else if (kind == t::meta || kind == t::endFile || kind == t::data) {
            if (kind == t::data) {
                assert(packet.size() > 45);
                written += packet.size() - 45;
            }
            if (++packets % 12 == 0) {
                t::Packet ack(t::ack);
                ack.integer(packets + (fault == Fault::shortAck && written > prior ? 1 : 0), 8);
                incoming.push_back({ack.value, written});
            }
            if (packets == 13) {
                t::Packet cursor(t::resume);
                cursor.integer(1, 4);
                cursor.integer(11, 8);
                cursor.append(t::digest(t::Bytes(11, fault == Fault::badPrefix ? 23 : 42)));
                written = prior + 11;
                incoming.push_back({cursor.value, written});
            }
        } else if (kind == t::finish) {
            assert(incoming.empty());
            finished = true;
            if (fault != Fault::missingReceipt)
                incoming.push_back({{t::received}, written});
        } else if (kind == t::close)
            closed = true;
        else
            assert(kind == t::begin);
    }
    t::Bytes receive() override {
        t::require(!incoming.empty());
        auto reply = std::move(incoming.front());
        incoming.pop_front();
        acknowledged = reply.bytes;
        return reply.packet;
    }
};

static void exercise(bool eager, Receiver::Fault fault) {
    t::Manifest manifest;
    constexpr uint64_t prior = 10ULL << 30;
    manifest.add({-1, u"existing", false, prior, 1});
    manifest.add({-1, u"part", false, 144 * t::payload + 17, 1});
    for (unsigned i = 0; i < 10; ++i)
        manifest.add({-1, std::u16string(1, char16_t(u'a' + i)), false, 0, 2});
    manifest.add({-1, u"tail", false, 37, 3});
    Receiver receiver(eager, fault, prior);
    Pattern source;
    t::Sender sender(receiver);
    uint64_t latest = 0;
    unsigned samples = 0;
    sender.progress = [&](uint64_t bytes) {
        assert(bytes > latest && bytes == receiver.acknowledged && bytes <= receiver.written);
        if (!samples++)
            assert(bytes == prior + 11);
        if (bytes == manifest.total)
            assert(receiver.finished);
        latest = bytes;
    };
    try {
        sender.run(u"f3eaca94-3776-4f6b-aa09-98fd5d78ad38", manifest, source);
        assert(fault == Receiver::Fault::none && receiver.closed && samples > 10 && latest == manifest.total);
    } catch (const t::Interrupted &) {
        assert(fault != Receiver::Fault::none && !receiver.closed && latest < manifest.total);
        if (fault == Receiver::Fault::badPrefix)
            assert(!samples);
        if (fault == Receiver::Fault::shortAck)
            assert(samples == 1);
        if (fault == Receiver::Fault::missingReceipt)
            assert(receiver.finished && receiver.written == manifest.total && samples > 10);
    }
}
int main() {
    assert(sodium_init() >= 0);
    for (bool fast : {true, false})
        for (auto mode : {Receiver::Fault::none, Receiver::Fault::shortAck,
                          Receiver::Fault::missingReceipt, Receiver::Fault::badPrefix})
            exercise(fast, mode);
    assert(ad::RetryFile::bound(std::string(64, 'f')));
    for (auto bad : {std::string(), std::string(63, 'a'), std::string(65, 'b'), std::string(64, 'Z')})
        assert(!ad::RetryFile::bound(bad));
    ad::RetryFile row;
    assert(row.validSummary());
    row.acknowledged = 1;
    assert(!row.validSummary());
    row.count = 1;
    assert(!row.validSummary());
    row.total = 10ULL << 30;
    assert(row.validSummary());
    row.additional.emplace_back("more");
    assert(!row.validSummary());
    row.count = 100001;
    assert(!row.validSummary());
    row.count = 2;
    row.total = UINT64_MAX;
    assert(!row.validSummary());
    std::cout << "PASS ACK-backed progress, 10 GiB prior entry, prefix, malformed ACK, tail receipt and retry bounds\n";
}
