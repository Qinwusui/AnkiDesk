#include "../transfer/receive.hpp"
#include "../transfer/deadlines.hpp"
#include <cassert>
#include <iostream>
namespace t = ad::transfer;
static void rejects(auto f) {
    try {
        f();
        assert(false);
    } catch (const t::Interrupted &) {
    }
}
int main() {
    static_assert(t::verificationTimeout(0).count() == 190);
    static_assert(t::verificationTimeout(10ULL << 30).count() == 830);
    static_assert(t::verificationTimeout(UINT64_MAX).count() == 1990);
    assert(sodium_init() >= 0);
    assert(t::validLabel(u"下载/AnkiDesk🌙"));
    assert(!t::validLabel(u"") && !t::validLabel(u"test\nother") && !t::validLabel(u"\u202Efile"));
    assert(!t::validLabel(std::u16string(1025, u'a')));
    t::Packet p(t::meta);
    p.text(u"🌙");
    assert((p.value == t::Bytes{4, 0, 6, 0xed, 0xa0, 0xbc, 0xed, 0xbc, 0x99}));
    t::Reader utf(p.value, t::meta);
    assert(t::text(utf, 2) == u"🌙");
    utf.end();
    for (auto malformed :
         {t::Bytes{4, 0, 1, 0}, t::Bytes{4, 0, 2, 0xc1, 0x81}, t::Bytes{4, 0, 3, 0xed, 0xa0, 0xbc},
          t::Bytes{4, 0, 2, 0xc2}, t::Bytes{4, 0, 3, 0xe0, 0x81, 0x80}})
        rejects([&] {
            t::Reader bad(malformed, t::meta);
            t::text(bad, 240);
        });
    t::Packet r(t::resume);
    r.integer(1, 4);
    r.integer(10ULL << 30, 8);
    r.append(t::digest({}));
    t::Reader read(r.value, t::resume);
    assert(read.integer(4) == 1);
    assert(read.integer(8) == 10ULL << 30);
    assert(read.hash() == t::digest({}));
    read.end();
    rejects([] { t::Reader({}, t::ack); });
    rejects([] { t::Reader({t::stop, 2}, t::ack); });
    auto pause = [](t::Bytes bytes) {
        try {
            t::Reader(std::move(bytes), t::data);
        } catch (const t::PeerPaused &) {
            return true;
        } catch (const t::Interrupted &) {
        }
        return false;
    };
    assert(pause({t::stop, 1}));
    for (const auto &packet : {t::Bytes{t::stop}, t::Bytes{t::stop, 0}, t::Bytes{t::stop, 2},
                               t::Bytes{t::stop, 3}, t::Bytes{t::stop, 1, 0}, t::Bytes{t::ack, 1}})
        assert(!pause(packet));
    rejects([] { t::Reader({t::ack, 1}, t::ack).integer(8); });
    rejects([] { t::Reader({t::resume, 1}, t::resume).hash(); });
    rejects([] { t::Reader({t::received, 1}, t::received).end(); });
    rejects([] { t::Reader(t::Bytes(16401, t::ack), t::ack); });
    for (const auto *bad :
         {u"", u".", u"..", u"a/../b", u"a\\b", u"a:", u"a\n", u"name.", u"nul.txt", u"CoM2", u"AUX"})
        rejects([&] {
            t::Manifest m;
            m.add({-1, bad, false, 1, 0});
        });
    rejects([] {
        t::Manifest m;
        m.add({0, u"file", false, 1, 0});
    });
    rejects([] {
        t::Manifest m;
        m.add({-1, u"dir", true, 1, 0});
    });
    rejects([] {
        t::Manifest m;
        m.add({-1, u"file", false, 1, 0});
        m.add({0, u"bad", false, 0, 0});
    });
    rejects([] {
        t::Manifest m;
        m.add({-1, u"file", false, INT64_MAX, 0});
        m.add({-1, u"more", false, 1, 0});
    });
    std::cout << "PASS transfer framing, modified UTF-8, 64-bit offsets, invalid entries and sizes\n";
}
