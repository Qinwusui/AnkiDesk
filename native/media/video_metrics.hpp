#pragma once
#include "../session/demand.hpp"
#include <array>
// Keep IPC small and local. No raw statistics, candidate addresses or SDP.
static std::optional<ad::control::QualitySample>
publishVideo(ad::videoStats::Meter &meter, const ad::videoStats::Counters &count, bool publish = true) {
    auto rates = meter.update(Clock::now(), count);
    if (!rates)
        return {};
    ad::control::QualitySample q;
    q.kbps = rates->kbps;
    q.fps10 = rates->tenths;
    q.rtt = count.rtt;
    q.availableKbps = count.availableKbps;
    q.jitterMs = count.jitterMs;
    q.codecUs = rates->codecUs;
    q.lossPermille = rates->lossPermille;
    q.overload = count.overloaded;
    if (!publish)
        return q;
    Json status{{"op", "video-stats"},
                {"width", count.width},
                {"height", count.height},
                {"fps10", q.fps10},
                {"kbps", q.kbps},
                {"rtt", q.rtt},
                {"codec", count.codec},
                {"engine", count.implementation},
                {"jitterMs", q.jitterMs},
                {"lossPermille", q.lossPermille},
                {"availableKbps", q.availableKbps},
                {"codecUs", q.codecUs},
                {"overloaded", q.overload}};
    if (count.efficient >= 0)
        status["efficient"] = bool(count.efficient);
    emit(status);
    return q;
}

// Publish the whole acknowledged layout atomically. A stale sample must
// never reappear as a current rate after a minimize or a resubscription.
class DisplayStats {
    using Time = Clock::time_point;
    struct Reading {
        Time at{};
        Json values;
    };
    std::array<Reading, 3> samples;
    Time next{};
    unsigned revision = 0, hidden = 0;

  public:
    void reset() {
        samples = {};
        next = {};
    }
    void record(unsigned slot, const ad::videoStats::Counters &c, const ad::control::QualitySample &q) {
        if (c.implementation.empty() || !q.valid())
            return;
        samples.at(slot) = {Clock::now(), Json{{"width", c.width},
                                               {"height", c.height},
                                               {"fps10", q.fps10},
                                               {"kbps", q.kbps},
                                               {"engine", c.implementation}}};
    }
    void publish(const ad::control::DisplaySession &state, unsigned count, unsigned minimized, int rtt) {
        const auto now = Clock::now();
        if (now < next && revision == state.revision() && hidden == minimized)
            return;
        revision = state.revision();
        hidden = minimized;
        next = now + std::chrono::seconds(1);
        Json rows = Json::array();
        for (unsigned i = 0; i < count; i++) {
            auto &s = samples.at(i);
            if (!(state.mask() & (1u << i)) || (hidden & (1u << i)) || now - s.at > std::chrono::seconds(4))
                s = {};
            rows.push_back(s.values);
        }
        emit({{"op", "display-stats"},
              {"mask", state.mask()},
              {"hidden", hidden},
              {"rtt", rtt},
              {"screens", rows}});
    }
};
