#pragma once
#include "demand.hpp"
#include <array>
#include <bit>
#include <cstdio>

namespace ad::control {
// Desktop extension of VideoDemand (control tag 10), negotiated in BOTH CPace
// messages. Field 3 is a DisplayScope {uint32 revision=1; uint32 slot=2;}.
// Revision zero is omitted; slot is one-based. Scope cannot grant a subscription.
struct DisplayReport {
    unsigned revision, slot;
    DemandReport demand;
    Bytes encode() const {
        require(slot < 3 && demand.fps <= 30);
        auto scope = (revision ? number(1, revision) : Bytes{}) + number(2, slot + 1);
        auto base = demand.feedback ? qualityDemand(demand.fps, *demand.feedback) : videoDemand(demand.fps);
        return data(10, Bytes(body(base, 10)) + data(3, scope));
    }
    static DisplayReport parse(View payload, const DisplaySession &state, unsigned policy) {
        require(policy && policy <= VideoProfile::smooth + 1 && !state.waiting() && payload.size() <= 80);
        auto scope = single(payload, 2, 3).bytes;
        auto slot = single(scope, 0, 2).value;
        require(slot && slot <= 3 && (state.mask() & (1u << (slot - 1))));
        auto suffix = data(3, scope);
        require(payload.ends_with(suffix));
        auto report = readReport(payload.substr(0, payload.size() - suffix.size()), policy > 1);
        DisplayReport result{state.revision(), unsigned(slot - 1), report};
        require(result.encode() == data(10, payload));
        return result;
    }
};

// A separate cadence and quality ladder for each authorized slot. Changing
// window state or a slow decoder must not throttle the other visible screens.
class DisplayRates {
    using Time = std::chrono::steady_clock::time_point;
    struct Lane {
        AdaptiveVideo video{VideoProfile{}, 1920, 1080};
        unsigned demand = 30;
        QualitySample local;
        Time next{}, observed{};
    };
    std::array<Lane, 3> lanes;
    unsigned policy;
    unsigned maxKbps = 0;

  public:
    explicit DisplayRates(unsigned value, unsigned ceiling = 0) : policy(value), maxKbps(ceiling) {
        require(policy <= VideoProfile::smooth + 1);
        // Multi-track video has its own authenticated 1080p30 ceiling. Detail
        // mode keeps the higher resolution longer, never raises this ceiling.
        for (auto &lane : lanes)
            lane.video = AdaptiveVideo(
                policy > 1 ? VideoProfile::preset(VideoProfile::smooth) : VideoProfile{}, 1920, 1080);
    }
    void reset(unsigned mask) {
        for (unsigned i = 0; i < lanes.size(); i++) {
            auto &lane = lanes[i];
            if (!(mask & (1u << i)))
                lane.video = AdaptiveVideo(
                    policy > 1 ? VideoProfile::preset(VideoProfile::smooth) : VideoProfile{}, 1920, 1080);
            lane.demand = 30;
            lane.next = {};
            lane.video.suspend();
            lane.local = {};
            lane.observed = {};
        }
    }
    void pause() {
        for (auto &lane : lanes) {
            lane.video.suspend();
            lane.local = {};
            lane.observed = {};
            lane.next = {};
        }
    }
    void load(unsigned i, QualitySample sample, Time now = std::chrono::steady_clock::now()) {
        auto &lane = lanes.at(i);
        lane.local = sample;
        lane.observed = now;
    }
    // WebRTC reports the selected ICE pair's budget, not a budget per MID.
    // Reserve the measured traffic first. Split spare capacity by the
    // requested frame rates: using only historical traffic starves a reduced
    // track on recovery, while equal shares waste a minimized track's budget.
    // If the link is saturated, divide the loss by utilization. Never use
    // partial or stale samples to infer pressure on a different track.
    unsigned share(unsigned i, unsigned mask, unsigned capacity, Time now) const {
        if (i >= lanes.size() || !(mask & (1u << i)) || !capacity || !lanes.at(i).local.kbps)
            return 0;
        uint64_t total = 0, weight = 0;
        for (unsigned j = 0; j < lanes.size(); j++)
            if (mask & (1u << j)) {
                const auto &lane = lanes[j];
                if (lane.observed == Time{} || now - lane.observed > std::chrono::seconds(4))
                    return 0;
                total += lane.local.kbps;
                weight += lane.demand;
            }
        if (capacity >= total)
            return lanes[i].local.kbps + unsigned((capacity - total) * lanes[i].demand / weight);
        return std::max(1u, unsigned(uint64_t(capacity) * lanes[i].local.kbps / total));
    }
    VideoTarget target(unsigned i) const {
        const auto &lane = lanes.at(i);
        auto t = lane.video.target();
        if (policy == VideoProfile::detail + 1 && t.height == 720 && t.kbps >= 1500)
            t.height = 1080;
        t.kbps = capVideoKbps(t.kbps, maxKbps);
        t.fps = std::min(t.fps, lane.demand);
        return t;
    }
    std::pair<unsigned, unsigned> extent(unsigned i, unsigned w, unsigned h) const {
        auto size = VideoProfile{target(i).height, 30}.fit(w, h);
        if (size.first < 16 || size.second < 16)
            return {w, h};
        return size;
    }
    // Only invoked by the Host on the ordered channel. Even a scoped refresh
    // cannot wake an unselected source, change the mask or extend a lease.
    void receive(View bytes, const DisplaySession &state, Time now, int rtt, bool paused) {
        require(!state.waiting());
        auto update = [&](unsigned i, const DemandReport &r) {
            if (paused)
                return;
            auto &lane = lanes[i];
            auto before = target(i);
            lane.demand = std::min(30u, r.fps);
            if (lane.demand < 30)
                lane.video.suspend();
            else if (r.feedback) {
                auto local = lane.local;
                if (now - lane.observed > std::chrono::seconds(4))
                    local = {};
                auto feedback = *r.feedback;
                local.rtt = rtt;
                local.availableKbps = share(i, state.mask(), local.availableKbps, now);
                feedback.availableKbps = share(i, state.mask(), feedback.availableKbps, now);
                const bool shared = std::popcount(state.mask()) > 1 && lane.observed != Time{} &&
                                    now >= lane.observed && now - lane.observed <= std::chrono::seconds(2);
                lane.video.update(now, feedback, local, r.fps, shared);
#if defined(AD_PATTERN_ONLY) && defined(AD_TEST_ORIGIN)
                // Numeric lab telemetry only. Capture both ends of this
                // sample, before and after the shared route is apportioned.
                auto after = target(i);
                std::fprintf(stderr, "dc-display-feedback-budget %u %u %u %u %u %u %u %u %u\n",
                             state.revision(), i, state.mask(), lane.demand, lane.local.availableKbps,
                             local.availableKbps, r.feedback->availableKbps, feedback.availableKbps,
                             unsigned(shared));
                std::fprintf(stderr, "dc-display-feedback %u %u %u %u %u %u %u %u %u %u %u %u %u %u %d %u %u %u\n",
                             state.revision(), i, before.height, before.fps, before.kbps,
                             local.fps10, local.kbps, local.codecUs, local.availableKbps,
                             feedback.fps10, feedback.kbps, feedback.codecUs, feedback.jitterMs,
                             feedback.lossPermille, rtt, unsigned(local.overload), unsigned(feedback.overload),
                             after.kbps);
#endif
            }
            if (target(i) != before)
                lane.next = {};
        };
        if (policy) {
            auto message = DisplayReport::parse(bytes, state, policy);
            update(message.slot, message.demand);
        } else {
            auto r = readReport(bytes, false);
            for (unsigned i = 0; i < lanes.size(); ++i)
                if (state.mask() & (1u << i))
                    update(i, r);
        }
    }
    bool due(unsigned i, Time now) {
        auto &n = lanes.at(i).next;
        if (now < n)
            return false;
        const auto interval = std::chrono::microseconds(1000000 / target(i).fps);
        n = n == Time{} || now - n > interval ? now + interval : n + interval;
        return true;
    }
    Time next(unsigned i) const { return lanes.at(i).next; }
};
class DisplayDemand {
    using Time = std::chrono::steady_clock::time_point;
    struct Report {
        unsigned rate = 0;
        Time last{};
    };
    std::array<Report, 3> sent{};
    unsigned revision = 0;

  public:
    void clear() { sent = {}; }
    void update(const DisplaySession &state, unsigned slot, unsigned fps, std::optional<QualitySample> stats,
                Time now, auto send) {
        require(slot < 3 && (state.mask() & (1u << slot)) && !state.waiting());
        if (revision != state.revision()) {
            clear();
            revision = state.revision();
        }
        auto &last = sent[slot];
        if ((last.rate == fps && !stats) || (last.rate && now - last.last < std::chrono::milliseconds(100)))
            return;
        send(DisplayReport{revision, slot, {fps, stats}}.encode());
        last = {fps, now};
    }
};
} // namespace ad::control
