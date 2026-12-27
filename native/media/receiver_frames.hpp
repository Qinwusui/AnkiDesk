#pragma once
#include "channel_windows.hpp"
#include "display_queue.hpp"

// Callback state outlives rtcCleanup. No frame is accepted until the peer proves
// the account secret and grants a view with the original certificate binding.
struct Frames {
    std::atomic_bool invalid{false}, needKeyframe{false};
    std::atomic_int track{-1};
    bool vp8 = false;
    bool subscribed = true;
    std::atomic<uint64_t> bytes{0};
    std::atomic_bool overloaded{false};
    std::atomic_uint jitterMs{0};
    Clock::time_point previous{};
    uint32_t priorTimestamp = 0;
    double jitter = 0;
    std::mutex mutex;
    ad::media::DisplayQueue queue;
    std::atomic_bool waitingForIdr{false};
    static void frame(int tr, const char *p, int n, const rtcFrameInfo *info, void *ctx) noexcept {
        auto &f = *static_cast<Frames *>(ctx);
        // Padding-only and incomplete fragment groups can yield empty frames.
        if (n == 0)
            return;
        if (f.invalid || tr != f.track || !p || n < 0 || n > 4194304) {
            f.invalid = true;
            return;
        }
        try {
            std::lock_guard guard(f.mutex);
            if (!f.subscribed)
                return;
            if (info) {
                auto now = Clock::now();
                if (f.previous != Clock::time_point{}) {
                    double transit = std::chrono::duration<double, std::milli>(now - f.previous).count();
                    double expected = uint32_t(info->timestamp - f.priorTimestamp) / 90.;
                    if (expected < 2000 && transit < 2000) {
                        f.jitter += (std::abs(transit - expected) - f.jitter) / 16.;
                        f.jitterMs = unsigned(std::lround(f.jitter));
                    } else
                        f.jitterMs = 0;
                }
                f.previous = now;
                f.priorTimestamp = info->timestamp;
            }
            auto outcome = f.queue.push({reinterpret_cast<const uint8_t *>(p), size_t(n)});
            if (outcome == ad::media::DisplayQueue::reset) {
                f.overloaded = true;
                f.needKeyframe = true;
#ifdef AD_PATTERN_ONLY
                std::cerr << "display-queue-reset" << std::endl;
#endif
            }
            f.waitingForIdr = f.queue.waiting();
            f.bytes += uint64_t(n);
        } catch (...) {
            f.invalid = true;
        }
    }
    static void attach(int, int tr, void *ctx) noexcept {
        auto &f = *static_cast<Frames *>(ctx);
        int none = -1;
        rtcDirection direction{};
        if (!f.track.compare_exchange_strong(none, tr) || rtcGetTrackDirection(tr, &direction) < 0 ||
            direction != RTC_DIRECTION_RECVONLY) {
            f.invalid = true;
            return;
        }
        rtcSetUserPointer(tr, ctx);
        if ((f.vp8 ? rtcSetVP8Depacketizer(tr)
                   : rtcSetH264Depacketizer(tr, RTC_NAL_SEPARATOR_LONG_START_SEQUENCE)) < 0 ||
            rtcChainRtcpReceivingSession(tr) < 0 || rtcSetFrameCallback(tr, frame) < 0)
            f.invalid = true;
    }
    void subscribe(bool value) {
        std::lock_guard guard(mutex);
        subscribed = value;
        queue.resetForDisplay();
        waitingForIdr = value;
        previous = {};
        jitter = 0;
        jitterMs = 0;
        overloaded = false;
        needKeyframe = value;
    }
    t::Bytes pop() {
        std::lock_guard guard(mutex);
        return queue.pop();
    }
};
