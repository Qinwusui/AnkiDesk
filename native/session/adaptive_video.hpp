#pragma once
#include "video_profile.hpp"
#include "relay_budget.hpp"
#include "video_metrics.hpp"
#include <algorithm>
#include <chrono>
#include <utility>

namespace ad::control {
// Policy is authenticated once by CPace. A receiver reports observations, not
// dimensions, bitrate commands or authority over any screen or input source.
struct QualitySample {
    int rtt = -1;
    unsigned lossPermille = 0, jitterMs = 0, codecUs = 0, availableKbps = 0;
    unsigned fps10 = 0, kbps = 0;
    bool overload = false, busy = false;
    bool valid() const {
        return rtt >= -1 && rtt <= 60000 && lossPermille <= 1000 && jitterMs <= 60000 && codecUs <= 1000000 &&
               availableKbps <= 2000000 && fps10 <= 2400 && kbps <= 2000000;
    }
};
// Local receive-side bandwidth request for an RTP receiver offering REMB.
// It is a ceiling, not a claim about measured link capacity. Bound probes,
// decrease on congestion and never feed the value back as measured bandwidth.
class ReceiverBudget {
    unsigned kbps = 3500, good = 0, maxKbps;

  public:
    explicit ReceiverBudget(unsigned mode) : maxKbps(mode == VideoProfile::smooth ? 7000 : 36000) {}
  public:
    void suspend() { good = 0; }
    unsigned observe(const QualitySample &sample, bool visible) {
        if (!visible || !sample.valid())
            return kbps;
        if (sample.overload || sample.rtt >= 180 || sample.jitterMs >= 45 || sample.lossPermille >= 35) {
            kbps = std::max(650u, kbps * 3 / 4);
            good = 0;
        } else if (sample.rtt >= 0 && sample.rtt < 100 && sample.jitterMs < 22 && sample.lossPermille < 10 &&
                   sample.fps10 >= 90) {
            if (++good >= 2) {
                kbps = std::min(maxKbps, kbps + std::clamp(kbps / 5, 350u, 3000u));
                good = 0;
            }
        } else
            good = 0;
        return kbps;
    }
};
struct VideoTarget {
    unsigned height, fps, kbps;
    bool operator==(const VideoTarget &) const = default;
};
class AdaptiveVideo {
    using Time = std::chrono::steady_clock::time_point;
    VideoProfile profile;
    unsigned top, current, bad = 0, good = 0, blocked = 0;
    unsigned nativeHeight;
    unsigned maxKbps = 0;
    unsigned healthyWindow = 0;
    Time last{}, cooldown{};
    // Adjacent stages change bitrate first, then cadence, then resolution.
    // Start at 1080p30 and probe upward after a stable window.
    static constexpr VideoTarget ladder[] = {
        {720, 15, 850},   {720, 15, 1500},   {720, 24, 2200},   {1080, 24, 2700},  {1080, 30, 4000},
        {1080, 30, 7000}, {1440, 30, 10500}, {1440, 60, 16500}, {2160, 30, 22000}, {2160, 60, 36000}};
    unsigned ceiling(unsigned w, unsigned h) const {
        if (profile.mode == VideoProfile::smooth)
            return 5;
        if (w <= 1920 && h <= 1080)
            return 6;
        if (w <= 2560 && h <= 1440)
            return 7;
        return 9;
    }

  public:
    AdaptiveVideo(VideoProfile p, unsigned w, unsigned h)
        : profile(p), top(ceiling(w, h)), current(5), nativeHeight(w <= 1920 && h <= 1080   ? 1080
                                                                   : w <= 2560 && h <= 1440 ? 1440
                                                                                            : 2160) {
        auth::require(p.valid());
    }
    std::pair<unsigned, unsigned> extent(unsigned width, unsigned height) const {
        return VideoProfile{target().height, 30}.fit(width, height);
    }
    bool enabled() const { return profile.mode != VideoProfile::fixed; }
    void limitKbps(unsigned value) { maxKbps = value; }
    VideoTarget target() const {
        auto t = uncappedTarget();
        t.kbps = capVideoKbps(t.kbps, maxKbps);
        return t;
    }

  private:
    VideoTarget uncappedTarget() const {
        if (!enabled())
            return {profile.height, profile.fps, 0};
        auto t = ladder[current];
        if (current == 6 && nativeHeight == 1080)
            t = {1080, 60, 10500};
        if (current == 7 && nativeHeight == 2160)
            t = {1440, 30, 16500};
        if (profile.mode == VideoProfile::detail && (current == 2 || current == 3)) {
            t.height = 1080;
            t.fps = current == 2 ? 15 : 24;
        }
        return t;
    }
  public:
    void suspend() {
        bad = good = healthyWindow = 0;
        last = {};
    }
    bool update(Time now, QualitySample sample, const QualitySample &host, unsigned demand,
                bool sharedReceiverEstimate = false) {
        sample.rtt = host.rtt;
        const auto t = target();
        // The codec may pipeline several frames. A frame's wall time is not
        // an inverse throughput bound. Retain the actual measurement in the
        // UI and use it here only alongside observed throughput or latency.
        const bool steady = host.fps10 >= t.fps * 9 && sample.fps10 >= t.fps * 9;
        const auto worst = std::max(host.codecUs, sample.codecUs);
        // At 4K this particular pipeline can have several frames in flight.
        // If both ends keep pace, retain a separate 125 ms latency guard and
        // never ignore an explicit overload signal. A latency-sensitive
        // interaction uses the tighter bound, even if throughput is healthy.
        const bool pipeline = steady && worst < (host.busy ? 80000u : 125000u);
        sample.codecUs = pipeline ? sample.codecUs : worst;
        sample.overload |= host.overload || worst >= 125000;
        sample.busy = host.busy;
        if (host.availableKbps && (!sample.availableKbps || host.availableKbps < sample.availableKbps))
            sample.availableKbps = host.availableKbps;
        // A receiver's shared estimate can lag a newly expanded layout.
        // Require local corroboration: both ends are delivering at least 20%
        // more than the assigned estimate AND at least 90% of target cadence.
        // Never override a local limit, late frames, or independent pressure.
        const bool conflicting = sharedReceiverEstimate && !host.availableKbps && sample.availableKbps &&
                                 steady && !sample.busy && sample.rtt >= 0 && sample.rtt < 100 &&
                                 !sample.lossPermille && sample.jitterMs < 22 &&
                                 uint64_t(std::min(host.kbps, sample.kbps)) * 5 >= uint64_t(sample.availableKbps) * 6;
        return decide(now, sample, demand, conflicting);
    }
    bool observe(Time now, const QualitySample &sample, unsigned demand) {
        return decide(now, sample, demand, false);
    }

  private:
    // Consume one distinct observation per second at most. A pause, loss of
    // feedback or minimized window cannot build up recovery credit.
    bool decide(Time now, const QualitySample &sample, unsigned demand, bool conflicting) {
        if (!enabled() || !sample.valid())
            return false;
        if (demand < profile.fps) {
            suspend();
            return false;
        }
        if (last != Time{} && now - last < std::chrono::milliseconds(850))
            return false;
        if (last != Time{} && now - last > std::chrono::seconds(4))
            suspend();
        last = now;
        if (now < cooldown)
            return false;
        auto t = target();
        bool compute = sample.overload || (sample.busy && sample.fps10 < t.fps * 7) ||
                       (sample.codecUs && uint64_t(sample.codecUs) * t.fps >= 900000);
        if (conflicting && !compute) {
            // Inconsistent evidence is neither congestion nor spare capacity.
            // Keep cooldown and blocked probes intact; consume this sample.
            good = bad = healthyWindow = 0;
            return false;
        }
        bool scarce = sample.availableKbps && sample.availableKbps < t.kbps * 7 / 10 &&
                      (sample.kbps * 10 >= sample.availableKbps * 9 ||
                       (sample.kbps * 10 >= sample.availableKbps * 7 &&
                        (sample.availableKbps < 2000 || sample.rtt >= 100 || sample.jitterMs >= 22 ||
                         sample.lossPermille >= 10 || sample.fps10 < t.fps * 8)));
        bool strained =
            compute || scarce || sample.lossPermille >= 35 || sample.jitterMs >= 45 || sample.rtt >= 180;
        bool healthy = !strained && sample.rtt >= 0 && sample.rtt < 100 && sample.lossPermille < 10 &&
                       sample.jitterMs < 22 && (!sample.codecUs || uint64_t(sample.codecUs) * t.fps < 650000);
        if (strained) {
            healthyWindow = 0;
            good = 0;
            if (++bad < 2 || !current) {
                bad = std::min(bad, 2u);
                return false;
            }
            --current;
            blocked = compute ? 16 : 8;
            cooldown = now + std::chrono::seconds(2);
        } else {
            bad = 0;
            if (blocked)
                --blocked;
            // Do not infer spare bandwidth or throughput from a static screen.
            bool moving = sample.busy || sample.fps10 >= t.fps * 7;
            if (!healthy || !moving || blocked || current >= top) {
                good = healthyWindow = 0;
                return false;
            }
            auto next = ladder[current + 1];
            if (current == 5 && nativeHeight == 1080)
                next.fps = 60;
            if (current == 6 && nativeHeight == 2160)
                next.fps = 30;
            // The bitrate ceiling is not a bandwidth requirement. A sender
            // that is application-limited cannot grow its bandwidth estimate
            // past the old cap. Probe one rung if there is headroom relative
            // to observed payload and the next rung's expected pixel rate.
            auto projected = uint64_t(sample.kbps) * next.height * next.height * next.fps /
                             (uint64_t(t.height) * t.height * t.fps);
            auto required = std::min<uint64_t>(next.kbps, std::max<uint64_t>(850, projected * 5 / 4));
            // A bandwidth estimate can stagnate below the next rung on a
            // sender-limited stream. Allow a bounded probe only after a long
            // stable interval with headroom, not while saturating the link.
            const bool headroom = sample.availableKbps && sample.availableKbps >= 1500 &&
                                  sample.availableKbps * 10 >= sample.kbps * 12 &&
                                  sample.fps10 >= t.fps * 9 && sample.rtt < 55 && sample.lossPermille < 5 &&
                                  sample.jitterMs < 12;
            healthyWindow = headroom ? std::min(healthyWindow + 1, 20u) : 0;
            const bool probe = healthyWindow >= (profile.mode == VideoProfile::detail ? 8u : 12u);
            if ((sample.availableKbps && sample.availableKbps < required && !probe) ||
                (sample.codecUs && uint64_t(sample.codecUs) * next.fps >= 850000)) {
                good = 0;
                return false;
            }
            if (++good < (profile.mode == VideoProfile::detail ? 4u : 6u))
                return false;
            ++current;
            cooldown = now + std::chrono::seconds(3);
        }
        good = bad = healthyWindow = 0;
        return true;
    }
};
} // namespace ad::control
