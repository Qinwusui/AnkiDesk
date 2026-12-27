#include "../session/demand.hpp"
#include <cassert>
#include <iostream>
using namespace std::chrono_literals;
using namespace ad::control;
static void denied(auto fn) {
    try {
        fn();
        assert(false);
    } catch (const ad::auth::Invalid &) {
    } catch (const ad::wire::Invalid &) {
    }
}
int main() {
    using P = VideoProfile;
    for (auto mode : {P::smart, P::smooth, P::detail}) {
        auto p = P::preset(mode);
        auto parsed = P::parse(p.encode());
        assert(parsed.mode == mode && parsed.fps == p.fps && parsed.height == p.height);
        denied([&] { P::parse(p.encode() + number(4, mode)); });
    }
    denied([] { P{2160, 60, P::smooth}.encode(); });
    denied([] { P{1080, 30, P::smart}.encode(); });
    denied([] { P::preset(42).encode(); });
    QualitySample sample{12, 40, 71, 5600, 18000, 296, 5010, true, true};
    auto report = qualityDemand(60, sample);
    auto next = readReport(body(report, 10), true);
    assert(next.feedback && next.feedback->jitterMs == 71 && next.feedback->fps10 == 296 &&
           next.feedback->lossPermille == 40 && next.feedback->codecUs == 5600 && next.feedback->overload);
    assert(!readReport(body(videoDemand(10), 10), true).feedback);
    denied([&] { readReport(body(report, 10), false); });
    for (auto bad : {number(1, 2401), number(3, 1001), number(6, 2), number(7, 2000001),
                     number(1, 5) + number(1, 5), number(8, 1)})
        denied([&] { readReport(number(1, 60) + data(2, bad), true); });
    auto now = std::chrono::steady_clock::time_point{} + 60s;
    AdaptiveVideo adaptive(P::preset(P::smart), 3840, 2160), fixed({2160, 60}, 3840, 2160),
        smooth(P::preset(P::smooth), 3840, 2160), detail(P::preset(P::detail), 3840, 2160);
    auto step = [&](AdaptiveVideo &v, QualitySample s, unsigned demand = 60) {
        now += 1s;
        return v.observe(now, s, demand);
    };
    QualitySample good;
    good.rtt = 22;
    good.fps10 = 300;
    good.kbps = 2300;
    good.availableKbps = 80000;
    QualitySample bad = good;
    bad.rtt = 300;
    auto base = adaptive.target();
    assert(base.height == 1080 && base.fps == 30);
    assert(!step(adaptive, bad) && !adaptive.observe(now, bad, 60));
    assert(step(adaptive, bad) && adaptive.target().kbps < base.kbps && adaptive.target().fps == 30);
    for (int i = 0; i < 3; ++i)
        step(adaptive, bad);
    assert(adaptive.target().fps == 24 && adaptive.target().height == 1080);
    for (int i = 0; i < 3; ++i)
        step(adaptive, bad);
    assert(adaptive.target().height == 720 && adaptive.extent(3840, 2160) == std::make_pair(1280u, 720u));
    for (int i = 0; i < 50; ++i)
        assert(!step(adaptive, good, 10));
    for (int i = 0; i < 70; ++i)
        step(adaptive, good);
    assert(adaptive.target().height == 2160 && adaptive.target().fps == 60);
    for (int i = 0; i < 100; ++i) {
        assert(!step(fixed, bad));
        assert(!step(smooth, good));
    }
    assert(smooth.target().height == 1080 && smooth.target().fps == 30);
    assert(fixed.target().height == 2160 && fixed.target().fps == 60);
    for (int i = 0; i < 8; ++i)
        step(detail, bad);
    assert(detail.target().fps == 15 && detail.target().height == 1080);
    AdaptiveVideo idle(P::preset(P::smart), 3840, 2160);
    good.fps10 = 0;
    for (int i = 0; i < 40; ++i)
        assert(!step(idle, good));
    assert(idle.target() == base);
    for (auto s : {QualitySample{20, 40}, QualitySample{20, 0, 60}, QualitySample{20, 0, 0, 46000},
                   QualitySample{20, 0, 0, 0, 1800, 300, 1500}}) {
        AdaptiveVideo v(P::preset(P::smart), 3840, 2160);
        assert(!step(v, s) && step(v, s) && v.target().kbps < base.kbps);
    }
    AdaptiveVideo limited(P::preset(P::smooth), 1920, 1080);
    step(limited, bad);
    step(limited, bad);
    auto limitedSample = QualitySample{22, 0, 0, 3100, 1100, 300, 1400};
    for (int i = 0; i < 40; ++i)
        step(limited, limitedSample);
    assert(limited.target().kbps < 7000);
    limitedSample.availableKbps = 5100;
    for (int i = 0; i < 70; ++i)
        step(limited, limitedSample);
    assert(limited.target().kbps == 7000);
    // Real pipelined timings: 4K at 30-60 FPS despite encode latency above
    // the frame interval. Do not let that latency hide actual late frames.
    AdaptiveVideo pipelined(P::preset(P::smart), 3840, 2160);
    QualitySample local{12, 0, 0, 105000, 5900, 300, 4200}, decoded{11, 0, 1, 3100, 0, 300, 4200};
    for (int i = 0; i < 120; ++i) {
        auto fps = pipelined.target().fps;
        local.fps10 = decoded.fps10 = fps * 10;
        now += 1s;
        pipelined.update(now, decoded, local, 60);
    }
    assert(pipelined.target().height == 2160 && pipelined.target().fps == 60);
    local.fps10 = decoded.fps10 = 250;
    for (int i = 0; i < 6; ++i) {
        now += 1s;
        pipelined.update(now, decoded, local, 60);
    }
    assert(pipelined.target().fps < 60);
    AdaptiveVideo highLatency(P::preset(P::smart), 3840, 2160);
    local.codecUs = 130000;
    local.fps10 = decoded.fps10 = 300;
    for (int i = 0; i < 2; ++i) {
        now += 1s;
        highLatency.update(now, decoded, local, 60);
    }
    assert(highLatency.target().kbps < base.kbps);
    AdaptiveVideo busy(P::preset(P::smart), 3840, 2160);
    local.codecUs = 105000;
    local.busy = true;
    for (int i = 0; i < 2; ++i) {
        now += 1s;
        busy.update(now, decoded, local, 60);
    }
    assert(busy.target().kbps < base.kbps);
    AdaptiveVideo saturated(P::preset(P::smart), 3840, 2160);
    auto tight = QualitySample{12, 0, 0, 5000, 4500, 300, 4300};
    for (int i = 0; i < 120; ++i)
        step(saturated, tight);
    assert(saturated.target().height <= 1080);
    ReceiverBudget rb(P::smooth);
    auto recovered = good;
    recovered.fps10 = 240;
    for (int i = 0; i < 70; ++i)
        rb.observe(bad, true);
    assert(rb.observe(bad, true) == 650 && rb.observe(recovered, false) == 650);
    for (int i = 0; i < 70; ++i)
        rb.observe(recovered, true);
    assert(rb.observe(recovered, true) == 7000);
    std::cout << "PASS adaptive priority, bounded reports, overload, hysteresis, idle/background, fixed "
                 "bypass and 4K recovery\n";
}
