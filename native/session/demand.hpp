#pragma once
#include "control.hpp"
#include "adaptive_video.hpp"
#include <chrono>

namespace ad::control {
// No capability means no new messages on the control channel, including on
// Android. A rate hint can only reduce the host's local capture ceiling.
inline bool backgroundRate(uint64_t fps) { return fps == 5 || fps == 10 || fps == 15 || fps == 30; }
inline bool validRate(uint64_t fps) { return fps == 1 || fps == 24 || fps == 60 || backgroundRate(fps); }
inline Bytes videoDemand(unsigned fps) {
    require(validRate(fps));
    return data(10, number(1, fps));
}
inline unsigned readDemand(View msg) {
    auto f = single(msg, 0);
    require(f.tag == 1 && validRate(f.value));
    return unsigned(f.value);
}
struct DemandReport {
    unsigned fps;
    std::optional<QualitySample> feedback;
};
inline Bytes qualityDemand(unsigned fps, const QualitySample &q) {
    require(validRate(fps) && q.valid());
    auto field = [](unsigned tag, unsigned n) { return n ? number(tag, n) : Bytes{}; };
    auto summary = field(1, q.fps10) + field(2, q.kbps) + field(3, q.lossPermille) + field(4, q.jitterMs) +
                   field(5, q.codecUs) + field(6, q.overload) + field(7, q.availableKbps);
    return data(10, number(1, fps) + data(2, summary));
}
inline DemandReport readReport(View msg, bool negotiated) {
    require(msg.size() <= 64);
    auto fps = single(msg, 0, 1).value;
    require(validRate(fps));
    DemandReport result{unsigned(fps), {}};
    if (msg == number(1, fps))
        return result;
    require(negotiated);
    QualitySample sample;
    Reader r(single(msg, 2, 2).bytes);
    while (auto f = r.next()) {
        require(f->type == 0 && f->value <= 2000000);
        unsigned n = unsigned(f->value);
        switch (f->tag) {
        case 1:
            sample.fps10 = n;
            break;
        case 2:
            sample.kbps = n;
            break;
        case 3:
            sample.lossPermille = n;
            break;
        case 4:
            sample.jitterMs = n;
            break;
        case 5:
            sample.codecUs = n;
            break;
        case 6:
            sample.overload = n != 0;
            break;
        case 7:
            sample.availableKbps = n;
            break;
        default:
            throw auth::Invalid{};
        }
    }
    // Reject duplicates, overflow, out-of-order fields and non-canonical values.
    require(sample.valid() && body(qualityDemand(result.fps, sample), 10) == msg);
    result.feedback = sample;
    return result;
}
class VideoDemand {
    using Clock = std::chrono::steady_clock;
    unsigned sent = 30;
    Clock::time_point last{};

  public:
    unsigned background = 10, foreground = 30;
    void start(unsigned fps) {
        require(fps == 15 || fps == 24 || fps == 30 || fps == 60);
        sent = foreground = fps;
    }
    unsigned rate(bool active, bool minimized) const {
        return minimized ? 1 : active ? foreground : std::min(background, foreground);
    }
    void report(bool active, bool minimized, QualitySample sample, Clock::time_point now, auto send) {
        const auto next = rate(active, minimized);
        if (now - last < std::chrono::milliseconds(100))
            return;
        send(qualityDemand(next, sample));
        last = now;
        sent = next;
    }
    bool update(bool supported, bool active, bool minimized, Clock::time_point now, auto send) {
        auto next = rate(active, minimized);
        if (!supported || sent == next || now - last < std::chrono::milliseconds(100))
            return false;
        send(videoDemand(next));
        last = now;
        sent = next;
        return true;
    }
};
} // namespace ad::control
