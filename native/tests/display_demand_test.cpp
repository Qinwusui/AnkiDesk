#include "../session/display_demand.hpp"
#include "../session/display_bandwidth.hpp"
#include <cassert>
#include <iostream>
using namespace ad::control;
using namespace std::chrono_literals;
static void reject(auto f) {
    try {
        f();
    } catch (const ad::auth::Invalid &) {
        return;
    } catch (const ad::wire::Invalid &) {
        return;
    }
    assert(false);
}
static void bandwidthReports() {
    DisplayBandwidth budget;
    auto now = std::chrono::steady_clock::time_point{} + 60s;
    QualitySample good{4}, lossy{4}, invalid{4};
    good.fps10 = lossy.fps10 = 300;
    lossy.lossPermille = 90;
    invalid.lossPermille = 1001;
    reject([&] { budget.mask(8); });
    reject([&] { budget.observe(3, good, now); });
    budget.observe(0, good, now);
    assert(!budget.request(now));
    budget.mask(3);
    budget.observe(0, good, now);
    budget.observe(1, invalid, now);
    assert(!budget.request(now));
    budget.observe(1, good, now);
    assert(budget.request(now) == 7000);
    budget.observe(0, good, now);
    budget.observe(1, good, now);
    assert(!budget.request(now + 500ms));
    now += 1s;
    assert(budget.request(now) == 8400 && !budget.request(now));
    auto tick = [&](const QualitySample &a, const QualitySample &b) {
        now += 1s;
        budget.observe(0, a, now);
        budget.observe(1, b, now);
        return budget.request(now);
    };
    for (int i = 0; i < 12; ++i)
        assert(tick(good, lossy));
    assert(tick(good, lossy) == 7650); // The unaffected lane can keep its full 7000.
    budget.mask(1);
    assert(tick(good, lossy) == 7000);
    budget.mask(3);
    assert(tick(good, good) == 10500); // The newly visible lane starts fresh.
    for (int i = 0; i < 20; ++i)
        assert(tick(lossy, lossy));
    assert(tick(lossy, lossy) == 1300);
    budget.reset();
    budget.mask(7);
    assert(!tick(good, good));
    now += 4s;
    budget.observe(2, good, now);
    assert(!budget.request(now)); // Stale input invalidates the whole round.
    assert(!tick(good, good));
    budget.observe(2, good, now);
    assert(budget.request(now) == 10500);
    now += 6s;
    budget.observe(2, good, now);
    assert(tick(good, good) == 10500); // Time off cannot count as healthy intervals.
    budget.mask(0);
    assert(!tick(good, good));
}
// Two consecutive rows from distinct, successfully decoded 1080p screens
// sharing one ICE pair. Incoming estimates lagged the verified payload during
// expansion from one visible track to three. No real packet loss was reported.
static void sharedEstimate() {
    DisplaySession host(true, 3), viewer(false, 3);
    host.read(body(viewer.request(7), 12));
    viewer.read(body(host.acknowledge(), 12));
    assert(host.mask() == 7 && host.revision() == 1);
    auto now = std::chrono::steady_clock::time_point{} + 100s;
    auto send = [&](DisplayRates &rates, unsigned slot, QualitySample sample, int rtt) {
        auto message = DisplayReport{1, slot, {30, sample}}.encode();
        rates.receive(body(message, 10), host, now, rtt, false);
    };
    DisplayRates measured(2);
    auto row = [&](unsigned estimate, int rtt, std::array<unsigned, 3> tx, std::array<unsigned, 3> rx) {
        now += 1s;
        for (unsigned i = 0; i < 3; ++i)
            measured.load(i, {rtt, 0, 0, 20067, 0, 294, tx[i]}, now);
        for (unsigned i = 0; i < 3; ++i)
            send(measured, i, {-1, 0, 18, 2600, estimate, 285, rx[i]}, rtt);
    };
    row(13606, 37, {6280, 6868, 7073}, {6536, 6724, 6694});
    row(14698, 79, {7647, 6816, 6909}, {7253, 7068, 7220});
    assert(measured.share(1, 7, 14698, now) == 4687);
    for (unsigned i = 0; i < 3; ++i)
        assert(measured.target(i).kbps == 7000);

    // Keep the guard local to healthy delivery. A receiver cannot manufacture
    // throughput, override a sender estimate, or hide even one real impairment.
    const QualitySample source{20, 0, 0, 17000, 0, 300, 6800};
    const QualitySample good{20, 0, 5, 2800, 10500, 300, 6700};
    auto replay = [&](DisplayRates &rates, QualitySample local, QualitySample remote, int times = 2) {
        while (times--) {
            now += 1s;
            for (unsigned i = 0; i < 3; ++i)
                rates.load(i, local, now);
            send(rates, 0, remote, remote.rtt);
        }
    };
    for (int fault = 0; fault < 11; ++fault) {
        auto local = source, remote = good;
        switch (fault) {
        case 0: remote.lossPermille = 90; break;
        case 1: remote.jitterMs = 46; break;
        case 2: remote.rtt = 181; break;
        case 3: remote.overload = true; break;
        case 4: local.overload = true; break;
        case 5: remote.fps10 = 160; break;
        case 6: local.fps10 = 190; break;
        case 7: local.availableKbps = 9600; break;
        case 8: remote.kbps = 3600; break;
        case 9: local.kbps = 3300; break;
        case 10: remote.codecUs = 41000; break;
        }
        DisplayRates rates(2);
        replay(rates, local, remote);
        assert(rates.target(0).kbps == 4000 && rates.target(1).kbps == 7000);
    }
    // A one-track subscription, a stale local measurement, or mixed epochs
    // must not qualify for the expanded-layout estimate guard.
    DisplayRates stale(2);
    for (unsigned pass = 0; pass < 2; ++pass) {
        now += 1s;
        for (unsigned i = 0; i < 3; ++i)
            stale.load(i, source, now - 2500ms);
        send(stale, 0, good, good.rtt);
    }
    assert(stale.target(0).kbps == 4000);
    DisplaySession single(true, 3);
    DisplayRates one(2);
    auto hint = good;
    hint.availableKbps = 3500;
    for (unsigned pass = 0; pass < 2; ++pass) {
        now += 1s;
        one.load(0, source, now);
        one.receive(body(DisplayReport{0, 0, {30, hint}}.encode(), 10), single, now, 20, false);
    }
    assert(one.target(0).kbps == 4000);
    DisplayRates mixed(2);
    replay(mixed, source, good, 1);
    mixed.pause();
    auto explicitLoss = good;
    explicitLoss.lossPermille = 90;
    replay(mixed, source, explicitLoss, 1);
    replay(mixed, source, good, 1);
    replay(mixed, source, explicitLoss, 1);
    assert(mixed.target(0).kbps == 7000);
    replay(mixed, source, explicitLoss, 1);
    assert(mixed.target(0).kbps == 4000);
    DisplayRates rates(2);
    auto loss = good;
    loss.lossPermille = 90;
    replay(rates, source, loss);
    assert(rates.target(0).kbps == 4000);
    // A lagging estimate is not a reason to increase quality either.
    auto limited = good;
    limited.availableKbps = 5100;
    replay(rates, source, limited, 28);
    assert(rates.target(0).kbps == 4000);
    auto recovered = good;
    recovered.availableKbps = 30000;
    replay(rates, source, recovered, 28);
    assert(rates.target(0).kbps == 7000);
}
int main() {
    bandwidthReports();
    sharedEstimate();
    for (unsigned policy = 1; policy <= 4; policy++) {
        VideoProfile profile{1080, 30, 0, 3, 0, policy};
        auto copy = VideoProfile::parse(profile.encode());
        assert(copy.displayPolicy == policy && copy.screenMode() == policy - 1 &&
               copy.displayAnswer() == profile.displayAnswer());
        reject([&] { VideoProfile::parse(profile.encode() + number(7, policy)); });
    }
    reject([] { VideoProfile{1080, 30, 0, 1, 0, 1}.encode(); });
    reject([] { VideoProfile{1080, 30, 0, 2, 0, 5}.encode(); });
    reject([] { VideoProfile{}.displayAnswer(); });
    DisplaySession host(true, 3), view(false, 3);
    DisplayRates rates(2), fixed(1), mobile(0);
    DisplayDemand demand;
    auto now = std::chrono::steady_clock::time_point{} + 60s;
    QualitySample busy, staticScreen;
    busy.kbps = 6000;
    staticScreen.kbps = 500;
    rates.load(0, busy, now);
    assert(rates.share(0, 7, 25000, now) == 0);
    rates.load(1, staticScreen, now);
    rates.load(2, busy, now);
    assert(rates.share(0, 7, 25000, now) == 10166 && rates.share(1, 7, 25000, now) == 4666);
    assert(rates.share(0, 7, 6250, now) == 3000 && rates.share(1, 7, 6250, now) == 250);
    assert(rates.share(1, 5, 25000, now) == 0);
    assert(rates.share(0, 7, 25000, now + 5s) == 0);
    rates.pause();
    assert(!rates.share(0, 7, 25000, now));
    auto send = [&](std::string m) { rates.receive(body(m, 10), host, now, 18, false); };
    auto stale = DisplayReport{0, 0, {1, {}}}.encode();
    send(stale);
    assert(rates.target(0).fps == 1);
    reject([&] { send(DisplayReport{0, 1, {1, {}}}.encode()); });
    reject([&] { send(videoDemand(30)); });
    reject([&] { send(DisplayReport{0, 0, {60, {}}}.encode()); });
    reject([&] { send(DisplayReport{0, 3, {1, {}}}.encode()); });
    reject([&] { send(data(10, Bytes(body(stale, 10)) + data(3, number(2, 1)))); });
    reject([&] { send(data(10, number(1, 1) + data(3, number(2, 0x100000001ull)))); });
    reject([&] { mobile.receive(body(stale, 10), host, now, 1, false); });
    mobile.receive(body(videoDemand(10), 10), host, now, 1, false);
    assert(mobile.target(0).fps == 10);
    host.read(body(view.request(7), 12));
    reject([&] { send(stale); });
    reject([&] { demand.update(view, 0, 30, {}, now, send); });
    rates.reset(host.requested());
    view.read(body(host.acknowledge(), 12));
    reject([&] { send(stale); });
    demand.update(view, 1, 1, {}, now, send);
    demand.update(view, 2, 10, {}, now, send);
    rates.load(0, busy, now);
    rates.load(1, staticScreen, now);
    rates.load(2, busy, now);
    assert(rates.share(0, 7, 16600, now) == 9000 && rates.share(1, 7, 16600, now) == 600);
    rates.pause();
    assert(rates.target(0).fps == 30 && rates.target(1).fps == 1 && rates.target(2).fps == 10);
    assert(rates.due(0, now) && rates.due(1, now) && rates.due(2, now));
    assert(rates.due(0, now + 34ms) && !rates.due(1, now + 34ms) && !rates.due(2, now + 34ms));
    assert(!rates.due(1, now + 100ms) && rates.due(2, now + 100ms));
    now += 150ms;
    demand.update(view, 1, 30, {}, now, send);
    assert(rates.due(1, now));
    QualitySample loss;
    loss.lossPermille = 90;
    loss.fps10 = 300;
    auto bad = DisplayReport{1, 1, {30, loss}}.encode();
    reject([&] { fixed.receive(body(bad, 10), host, now, 1, false); });
    for (int i = 0; i < 9; i++) {
        now += 1s;
        send(bad);
    }
    assert(rates.target(0).height == 1080 && rates.target(1).height == 720 && rates.target(2).height == 1080);
    assert(rates.extent(1, 1920, 1080) == std::make_pair(1280u, 720u));
    assert(rates.extent(1, 360, 480) == std::make_pair(360u, 480u));
    assert(rates.extent(1, 16, 1080) == std::make_pair(16u, 1080u));
    rates.receive(body(DisplayReport{1, 1, {1, {}}}.encode(), 10), host, now, 1, true);
    assert(rates.target(1).fps > 1);
    QualitySample healthy;
    healthy.fps10 = 300;
    for (int i = 0; i < 56; i++) {
        now += 1s;
        demand.update(view, 1, 30, healthy, now, send);
    }
    assert(rates.target(1).height == 1080 && rates.target(1).fps == 30);
    host.read(body(view.request(1), 12));
    rates.reset(host.requested());
    view.read(body(host.acknowledge(), 12));
    reject([&] { send(bad); });
    reject([&] { demand.update(view, 1, 30, {}, now, send); });
    std::cout << "PASS desktop per-screen authenticated demand, cadence, switch isolation, fixed and "
                 "adaptive limits\n";
}
