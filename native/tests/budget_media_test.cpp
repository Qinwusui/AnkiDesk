#include "../session/display_demand.hpp"
#include "../session/exchange.hpp"
#include "../session/pulse.hpp"
#include "../media/relay_ice.hpp"
#include <cassert>
#include <iostream>

namespace c = ad::control;
namespace ex = ad::exchange;
using namespace std::chrono_literals;

static void video() {
    for (unsigned count : {1u, 2u, 3u}) {
        const auto ceiling = c::relayVideoKbps(true, count);
        for (unsigned policy = 0; policy <= 4; ++policy) {
            c::DisplayRates rates(policy, ceiling);
            for (unsigned mask = 0; mask < (1u << count); ++mask) {
                rates.reset(mask);
                unsigned total = 0;
                for (unsigned slot = 0; slot < count; ++slot) {
                    assert(rates.target(slot).kbps > 0 && rates.target(slot).kbps <= ceiling);
                    total += rates.target(slot).kbps;
                }
                assert(total <= 5000);
                rates.pause();
            }
        }
    }
    for (unsigned mode = 0; mode <= 3; ++mode) {
        auto p = mode ? c::VideoProfile::preset(mode) : c::VideoProfile{2160, 60};
        c::AdaptiveVideo rate(p, 3840, 2160);
        rate.limitKbps(c::relayVideoKbps(true));
        auto now = ex::Clock::time_point{} + 100s;
        c::QualitySample healthy;
        healthy.rtt = 20;
        healthy.fps10 = 600;
        healthy.availableKbps = 100000;
        for (unsigned i = 0; i < 600; ++i) {
            now += 1s;
            rate.update(now, healthy, healthy, 60);
            assert(rate.target().kbps > 0 && rate.target().kbps <= 5000);
        }
        rate.suspend();
        assert(rate.target().kbps <= 5000);
    }
    c::AdaptiveVideo direct(c::VideoProfile{2160, 60}, 3840, 2160);
    assert(direct.target().kbps == 0); // Fixed direct profile retains its default.
}

static void clipboard() {
    const ex::Content image{1, {137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,
        0,0,1,0,0,0,1,8,4,0,0,0,181,28,12,2,0,0,0,11,73,68,65,84,120,218,99,
        100,248,15,0,1,5,1,1,39,24,227,102,0,0,0,0,73,69,78,68,174,66,96,130}};
    ex::validate(image);
    for (bool receiving : {false, true}) {
        ex::Exchange sender, receiver;
        std::deque<ex::Bytes> outgoing, incoming;
        unsigned writes = 0;
        auto now = ex::Clock::now();
        sender.allowImages(receiving);
        receiver.allowImages(!receiving);
        sender.start([&](ex::View v) { outgoing.emplace_back(v.begin(), v.end()); return true; },
                     [](const auto &) { return false; });
        receiver.start([&](ex::View v) { incoming.emplace_back(v.begin(), v.end()); return true; },
                       [&](const auto &content) { assert(content.kind == 0); ++writes; return true; });
        auto pump = [&] {
            while (!outgoing.empty() || !incoming.empty()) {
                while (!outgoing.empty()) {
                    auto frame = std::move(outgoing.front()); outgoing.pop_front();
                    receiver.read(frame, now);
                    if (auto id = receiver.state().offerId) receiver.decide(id, true, now);
                }
                while (!incoming.empty()) {
                    auto frame = std::move(incoming.front()); incoming.pop_front();
                    sender.read(frame, now);
                }
            }
        };
        pump();
        sender.offerContent(image, now);
        pump();
        assert(!writes && !sender.state().busy && !receiver.state().offerId);
        sender.offerContent({0, {'t','e','x','t'}}, now);
        pump();
        assert(writes == 1 && sender.state().result == "delivered");
    }
}

static void rotation() {
    c::Pulse host, viewer;
    auto now = ex::Clock::time_point{} + 100s;
    host.start(true, true, now); viewer.start(true, false, now);
    std::string challenge, response;
    auto send = [&](auto v) { challenge = v; };
    host.tick(now, false, send);
    viewer.read(c::body(challenge, 11), now, [&](auto v) { response = v; }, [] {});
    host.requestRestart(now + 100ms);
    host.read(c::body(response, 11), now + 200ms, send, [] {});
    assert(host.suspended() && host.wrap("click").empty());
    assert(host.tick(now + 300ms, false, [](auto) { assert(false); }));
    host.beginRestart(now + 400ms);
    host.finishRestart(now + 1s);
    assert(host.suspended());
    host.tick(now + 2s, false, send);
    viewer.read(c::body(challenge, 11), now + 2s, [&](auto v) { response = v; }, [] {});
    host.read(c::body(response, 11), now + 2s, send, [] {});
    assert(!host.suspended() && host.epochConfirmed());
    host.requestRestart(now + 3s);
    assert(!host.tick(now + 18s, false, [](auto) {}) && host.expired());

    // KMP single-display sessions may omit the desktop heartbeat. Their
    // authenticated in-band restart still has the same bounded local gate.
    c::Pulse mobile;
    mobile.start(false, true, now);
    mobile.requestRestart(now + 1s);
    assert(mobile.suspended() && mobile.wrap("click").empty());
    assert(mobile.tick(now + 2s, true, [](auto) { assert(false); }));
    mobile.beginRestart(now + 2s);
    mobile.finishRestart(now + 3s);
    assert(!mobile.suspended() && mobile.wrap("click") == "click");
    mobile.requestRestart(now + 4s);
    assert(!mobile.tick(now + 20s, true, [](auto) {}) && mobile.expired());

    nlohmann::json update = {{"ice", {{{"url", "turn:turn.cloudflare.com:3478?transport=udp"},
        {"username", "new/user"}, {"credential", "temporary"}}}}};
    const auto ice = ad::media::relayIce(update.at("ice"));
    assert(ice.size() == 1 && ice[0].username == "new/user");
    ad::media::wipeRelayIce(update);
    assert(update["ice"][0]["credential"] == "");
    for (auto bad : {nlohmann::json::array(), nlohmann::json::array({{{"url", "https://example.invalid"},
                      {"username", "u"}, {"credential", "p"}}})}) {
        bool rejected = false;
        try { (void)ad::media::relayIce(bad); } catch (const std::exception &) { rejected = true; }
        assert(rejected);
    }
}

int main() {
    assert(sodium_init() >= 0);
    video(); clipboard(); rotation();
    std::cout << "PASS aggregate video ceilings, PNG rejection/text delivery, credential parsing and bounded rotation\n";
}
