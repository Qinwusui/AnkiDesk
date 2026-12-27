#pragma once
#include "adaptive_video.hpp"
#include <array>
#include <optional>

namespace ad::control {
// All active MIDs share one transport. Each visible lane contributes one
// receive-side ceiling; do not let one lossy screen repeatedly cut the
// allowance of all its siblings. Per-track quality stays in DisplayDemand.
class DisplayBandwidth {
    using Time = std::chrono::steady_clock::time_point;
    struct Lane {
        ReceiverBudget budget{VideoProfile::smooth};
        QualitySample sample{};
        Time observed{};
    };
    std::array<Lane, 3> lanes{};
    unsigned visible = 0, ready = 0;
    Time last{};

    void clearSamples() {
        ready = 0;
        last = {};
        for (auto &lane : lanes)
            lane.budget.suspend();
    }

  public:
    void reset() { *this = {}; }
    void mask(unsigned next) {
        auth::require(next < 8);
        if (next == visible)
            return;
        clearSamples();
        for (unsigned i = 0; i < lanes.size(); ++i)
            if (!(next & (1u << i)))
                lanes[i] = {};
        visible = next;
    }
    void observe(unsigned slot, const QualitySample &sample, Time now) {
        auth::require(slot < lanes.size());
        if (!sample.valid() || !(visible & (1u << slot)))
            return;
        auto &lane = lanes[slot];
        lane.sample = sample;
        lane.observed = now;
        ready |= 1u << slot;
    }
    std::optional<unsigned> request(Time now) {
        if (!visible || ready != visible || (last != Time{} && now - last < std::chrono::milliseconds(850)))
            return {};
        for (unsigned i = 0; i < lanes.size(); ++i) {
            if (!(visible & (1u << i)))
                continue;
            auto stamp = lanes[i].observed;
            if (now < stamp || now - stamp > std::chrono::seconds(3)) {
                clearSamples();
                return {};
            }
        }
        if (last != Time{} && now - last > std::chrono::seconds(4))
            clearSamples();
        ready = 0;
        last = now;
        unsigned kbps = 0;
        for (unsigned i = 0; i < lanes.size(); ++i)
            if (visible & (1u << i))
                kbps += lanes[i].budget.observe(lanes[i].sample, true);
        return kbps;
    }
};
} // namespace ad::control
