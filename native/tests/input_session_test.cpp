#include "../session/input_session.hpp"
#include <cassert>
#include <iostream>
#include <set>
namespace i = ad::input;
static void shortcutMenu() {
    using Target = i::KeyTarget;
    assert(i::keyTarget(true, true, true) == Target::desktop && i::keyTarget(false, false, true) == Target::desktop);
    assert(i::keyTarget(false, false, false, true) == Target::desktopSecure);
    assert(i::keyTarget(false, true, false, true) == Target::mac);
    assert(i::keyTarget(true, false, true, true) == Target::androidNavigation);
    for (auto target : {Target::desktop, Target::desktopSecure, Target::mac, Target::android, Target::androidNavigation}) {
        std::vector<i::Event> seen;
        i::ViewerInput remote;
        remote.bind([&](const auto &f) {
            seen.push_back(i::decode(f.pointer, f.bytes));
            return true;
        }, target);
        assert(!remote.choose(0) && !remote.choose(4) && !remote.choose(12) && seen.empty());
        remote.focus(true);
        assert(!remote.choose(13) && !remote.choose(UINT32_MAX) && remote.good());
        for (unsigned j = 0; j < 3; ++j) {
            bool allowed = target == Target::androidNavigation;
            assert(remote.choose(j) == allowed);
            if (allowed)
                assert(std::get<i::System>(seen.back()).action == j + 1);
        }
        assert(seen.size() == (target == Target::androidNavigation ? 3 : 0));
        const bool sasAllowed = target == Target::desktopSecure;
        assert(remote.choose(12) == sasAllowed);
        if (sasAllowed)
            assert(std::get<i::System>(seen.back()).action == 4);
        assert(seen.size() == (target == Target::androidNavigation ? 3 : sasAllowed ? 1 : 0));
        const unsigned expected[] = {4, 6, 27, 25, 29, 40, 43, 41, 42};
        auto matches = [&](size_t j, unsigned usage, bool down) {
            auto event = std::get<i::Key>(seen.at(j));
            return event.usage == usage && event.down == down;
        };
        for (unsigned j = 0; j < std::size(expected); ++j) {
            auto start = seen.size();
            assert(remote.choose(j + 3) && remote.canChoose());
            assert(seen.size() == start + (j < 5 ? 4 : 2));
            if (j < 5) {
                auto modifier = target == Target::mac ? 0xe3 : 0xe0;
                assert(matches(start, modifier, true) && matches(start + 3, modifier, false));
                ++start;
            }
            assert(matches(start, expected[j], true) && matches(start + 1, expected[j], false));
        }
        remote.key(0xe1, true);
        auto n = seen.size();
        assert(!remote.choose(3) && !remote.choose(1) && !remote.choose(12) && seen.size() == n);
        remote.key(0xe1, false);
        remote.button(2, true, i::Position{.75, .5});
        assert(!remote.choose(6) && !remote.choose(2) && !remote.choose(12) && seen.size() == n + 2);
        remote.focus(false);
        assert(!remote.choose(3) && !remote.choose(0) && !remote.choose(12) && seen.size() == n + 3);
        remote.disconnect();
        remote.focus(true);
        assert(!remote.choose(3) && !remote.choose(0) && !remote.choose(12));
    }
    // HostInput enforces SAS capability explicitly.
    for (bool allowSas : {false, true}) {
        i::Inbox q;
        i::HostInput host(q, allowSas);
        unsigned sasCount = 0;
        host.start([&](const i::Event &e, bool) {
            if (auto s = std::get_if<i::System>(&e))
                sasCount += s->action == 4;
            return true;
        });
        q.push(false, i::encode(i::System{4}).bytes);
        assert(host.drain([] { return true; }));
        assert(sasCount == (allowSas ? 1u : 0u));
        host.stop();
        host.resume();
        q.push(false, i::encode(i::System{4}).bytes);
        assert(host.drain([] { return true; }));
        assert(sasCount == (allowSas ? 2u : 0u));
    }
    // If the second write fails, cleanup only sends releases, never a retry.
    i::ViewerInput broken;
    std::vector<i::Key> sent;
    broken.bind([&](const auto &f) {
        sent.push_back(std::get<i::Key>(i::decode(f.pointer, f.bytes)));
        return sent.size() != 2;
    }, Target::mac);
    broken.focus(true);
    assert(!broken.choose(4) && !broken.good() && !broken.choose(4) && sent.size() == 4);
    assert(sent[0].down && sent[1].down && !sent[2].down && !sent[3].down && sent[2].usage == 6 && sent[3].usage == 0xe3);
}
static void failedDelivery() {
    using namespace ad::input;
    auto failed = [](const Event &held, const Event &denied, bool throwOnFailure = false) {
        Inbox q;
        HostInput host(q);
        std::vector<Event> cleanup;
        int attempts = 0;
        host.start([&](const Event &event, bool release) {
            if (release) {
                cleanup.push_back(event);
                return true;
            }
            if (++attempts == 1)
                return true;
            if (throwOnFailure)
                throw std::runtime_error("lost local sink");
            return false;
        });
        q.push(false, encode(held).bytes);
        q.push(false, encode(denied).bytes);
        q.push(false, encode(Text{"not delivered"}).bytes);
        assert(!host.drain([] { return true; }));
        host.stop();
        assert(attempts == 2 && cleanup.size() == 1);
        return cleanup.front();
    };
    const Key ctrl{0xe0, true};
    const Button left{1, true, {.3f, .4f}};
    // A rejected initial down must not create a phantom key or button up.
    for (const Event &event : std::vector<Event>{Key{27, true}, left, ctrl, Text{"x"}}) {
        auto released = std::get<Key>(failed(ctrl, event));
        assert(released.usage == 0xe0 && !released.down);
    }
    for (bool throwing : {true, false}) {
        auto released = std::get<Key>(failed(ctrl, Key{0xe0, false}, throwing));
        assert(released.usage == 0xe0 && !released.down);
        auto button = std::get<Button>(failed(left, Button{1, false, {.2f, .2f}}, throwing));
        assert(button.button == 1 && !button.down);
    }
}
int main() {
    shortcutMenu();
    failedDelivery();
    {
        i::Inbox pending;
        i::HostInput owner(pending);
        int events = 0, releases = 0;
        owner.resume(); // never infer permission from transport recovery
        auto key = i::encode(i::Key{4, true});
        pending.push(false, key.bytes);
        owner.start([&](const auto &, bool cleanup) {
            if (cleanup)
                ++releases;
            else
                ++events;
            return true;
        });
        assert(owner.drain([] { return true; }) && !events);
        pending.push(false, key.bytes);
        assert(owner.drain([] { return true; }) && events == 1);
        pending.push(false, i::encode(i::Text{"stale"}).bytes);
        owner.stop();
        assert(releases == 1);
        pending.push(false, key.bytes);
        owner.resume();
        assert(owner.drain([] { return true; }) && events == 1);
        pending.push(false, key.bytes);
        assert(owner.drain([] { return true; }) && events == 2);
        owner.stop();
        assert(releases == 2);
    }
    {
        i::ViewerInput input;
        std::vector<std::string> parts;
        input.bind([&](const auto &frame) {
            auto event = i::decode(frame.pointer, frame.bytes);
            parts.push_back(std::get<i::Text>(event).content);
            return true;
        });
        input.focus(true);
        const auto prefix = std::string(4095, 'x');
        input.text(prefix + "🙂中文");
        assert(parts.size() == 2 && parts[0] == prefix && parts[1] == "🙂中文");
        parts.clear();
        input.text(prefix + "\r\nend");
        assert(parts.size() == 2 && parts[0] == prefix && parts[1] == "\r\nend");
        parts.clear();
        input.text(prefix + "ab" + char(0xff));
        input.text(std::string(32769, 'z'));
        assert(parts.empty() && input.good());
        std::string sample;
        while (sample.size() + 7 <= 32768)
            sample += "拼🙂";
        sample.append(32768 - sample.size(), 'x');
        input.text(sample);
        std::string copy;
        for (const auto &piece : parts) {
            assert(!piece.empty() && piece.size() <= 4096);
            copy += piece;
        }
        assert(copy == sample && parts.size() <= 9);
        input.focus(false);
        input.text(sample);
        assert(parts.size() <= 9);
        i::ViewerInput interrupted;
        unsigned count = 0;
        interrupted.bind([&](const auto &) { return ++count < 2; });
        interrupted.focus(true);
        interrupted.text(sample);
        assert(count == 2 && !interrupted.good());
    }
    std::set<unsigned> a, b, c;
    for (auto &k : i::keymap) {
        assert(i::appleUsage(k.apple) == k.hid && i::winUsage(k.scan) == k.hid);
        assert(a.insert(k.apple).second && b.insert(k.scan).second && c.insert(k.hid).second);
    }
    assert(i::winUsage(0x11d) == 0xe4 && i::appleUsage(0) == 4 && !i::nativeKey(2));
    i::Inbox inbox;
    i::HostInput host(inbox);
    i::ViewerInput view;
    std::vector<i::Event> seen;
    int cleanup = 0;
    view.bind([&](auto &f) {
        inbox.push(f.pointer, f.bytes);
        return true;
    });
    view.focus(true);
    view.text("discarded before approval");
    view.focus(false);
    host.start([&](auto &e, bool release) {
        seen.push_back(e);
        cleanup += release;
        return true;
    });
    view.text("discarded before focus");
    assert(host.drain([] { return true; }) && seen.empty());
    view.focus(true);
    view.button(1, true, {});
    view.button(1, true, i::Position{0, .5});
    view.move({.3, .4});
    view.move({.5, .3});
    view.key(0xe3, true);
    view.key(6, true);
    view.focus(false);
    assert(host.drain([] { return true; }) && seen.size() == 7);
    assert(std::get<i::Move>(seen[1]).seq == 2 && !std::get<i::Key>(seen[4]).down &&
           std::get<i::Key>(seen[4]).usage == 6);
    assert(!std::get<i::Button>(seen[6]).down && std::get<i::Button>(seen[6]).point.x == .5);
    view.focus(true);
    view.text("文🙂");
    view.wheel(.25, -1, {.25, .1});
    view.button(2, true, i::Position{.4, .5});
    view.key(0xe0, true);
    assert(host.drain([] { return true; }) && seen.size() == 11);
    view.text("lost authority");
    assert(!host.drain([] { return false; }) && cleanup == 2 && seen.size() == 13);
    view.disconnect();
    host.stop();
    assert(cleanup == 2);
    i::Inbox overflow;
    i::HostInput protectedHost(overflow);
    protectedHost.start([](auto &, bool) {
        assert(false);
        return false;
    });
    auto frame = i::encode(i::Text{"a"});
    for (int n = 0; n < 257; n++)
        overflow.push(false, frame.bytes);
    assert(!protectedHost.drain([] { return true; }));
    i::ViewerInput broken;
    broken.bind([](auto &) { return false; });
    broken.focus(true);
    broken.key(4, true);
    assert(!broken.good() && !broken.enabled());
    std::cout << "PASS HID maps, focus boundaries, drag coalescing, release on revoke, overflow and broken "
                 "transport\n";
}
