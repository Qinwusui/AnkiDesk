#pragma once
#include "video_metrics.hpp"
// WebRTC callbacks run outside the UI thread. Only the owner thread writes
// to the IPC stream. A slow statistics callback must never block media/input.
class MacVideoMetrics {
    struct Sample {
        std::atomic<bool> done{false};
        ad::videoStats::Counters count;
    };
    std::shared_ptr<Sample> pending;
    Clock::time_point next{};
    ad::videoStats::Meter meter;
    std::string expected;
    bool advancing = false;
    std::optional<uint64_t> lastFrames;

  public:
    void restart(const char *codec) {
        pending.reset();
        next = {};
        meter.reset();
        expected = codec;
        advancing = false;
        lastFrames.reset();
    }
    bool confirmed() const { return advancing; }
    // Snapshot the old RTP counters while the sender is still waiting for
    // the answer. A first new frame arriving before our first stats request
    // would otherwise disappear into the baseline on static desktops.
    bool baseline(RTCPeerConnection *pc, auto valid) {
        tick(pc, false, -1, false, true);
        if (!wait([&] { return pending->done.load() || !valid(); }) || !valid())
            return false;
        lastFrames = pending->count.frames;
        pending.reset();
        return true;
    }
    std::optional<ad::control::QualitySample> tick(RTCPeerConnection *pc, bool host, int channelRtt,
                                                   bool paused, bool verifying = false,
                                                   RTCRtpSender *sender = nil, RTCRtpReceiver *receiver = nil,
                                                   DisplayStats *stats = nullptr, unsigned slot = 0) {
        std::optional<ad::control::QualitySample> reportReady;
        if (paused) {
            pending.reset();
            meter.reset();
            return reportReady;
        }
        if (pending && pending->done.load()) {
            auto &count = pending->count;
            if (channelRtt >= 0)
                count.rtt = channelRtt;
            if (expected.empty() || count.codec == expected) {
                if (!verifying)
                    reportReady = publishVideo(meter, count, !sender && !receiver);
                if (stats && reportReady)
                    stats->record(slot, count, *reportReady);
                // A stationary screen may only deliver one new key frame. Count
                // actual decodes, not a rounded bitrate or a repeated display.
                if (verifying && lastFrames && count.frames > *lastFrames && count.bytes)
                    advancing = true;
            }
            if (verifying)
                lastFrames = count.frames;
            pending.reset();
        }
        if (pending || Clock::now() < next)
            return reportReady;
        next = Clock::now() + std::chrono::milliseconds(verifying ? 180 : 1050);
        auto result = std::make_shared<Sample>();
        pending = result;
        RTCStatisticsCompletionHandler completion = ^(RTCStatisticsReport *report) {
          auto &sample = result->count;
          uint64_t maxBytes = 0;
          for (RTCStatistics *s in report.statistics.allValues) {
              NSDictionary *v = s.values;
              if ([s.type isEqual:@"transport"]) {
                  NSString *pairID = (NSString *)v[@"selectedCandidatePairId"];
                  if (!pairID)
                      continue;
                  auto pair = report.statistics[pairID];
                  NSNumber *rtt = (NSNumber *)pair.values[@"currentRoundTripTime"];
                  if (rtt && rtt.doubleValue >= 0 && rtt.doubleValue < 60)
                      sample.rtt = int(std::lround(rtt.doubleValue * 1000));
                  NSNumber *bw =
                      (NSNumber *)
                          pair.values[host ? @"availableOutgoingBitrate" : @"availableIncomingBitrate"];
                  if (bw && bw.doubleValue > 0 && bw.doubleValue < 2e9)
                      sample.availableKbps = unsigned(bw.doubleValue / 1000);
                  continue;
              }
              if (![s.type isEqual:(host ? @"outbound-rtp" : @"inbound-rtp")] ||
                  ![v[@"kind"] isEqual:@"video"])
                  continue;
              auto bytes = [(NSNumber *)v[host ? @"bytesSent" : @"bytesReceived"] unsignedLongLongValue];
              auto width = [(NSNumber *)v[@"frameWidth"] unsignedIntValue],
                   height = [(NSNumber *)v[@"frameHeight"] unsignedIntValue];
              if (!width || !height || bytes <= maxBytes)
                  continue;
              NSString *codec = (NSString *)v[@"codecId"];
              if (!codec)
                  continue;
              NSString *name = (NSString *)report.statistics[codec].values[@"mimeType"];
              if (!name)
                  continue;
              auto upper = name.uppercaseString;
              const char *format = [upper isEqual:@"VIDEO/H264"]   ? "H264"
                                   : [upper isEqual:@"VIDEO/VP8"]  ? "VP8"
                                   : [upper isEqual:@"VIDEO/H265"] ? "HEVC"
                                   : [upper isEqual:@"VIDEO/AV1"]  ? "AV1"
                                                                   : nullptr;
              if (!format)
                  continue;
              maxBytes = bytes;
              sample.width = width;
              sample.height = height;
              sample.bytes = bytes;
              sample.frames =
                  [(NSNumber *)v[host ? @"framesEncoded" : @"framesDecoded"] unsignedLongLongValue];
              NSNumber *timing = (NSNumber *)v[host ? @"totalEncodeTime" : @"totalDecodeTime"];
              if (timing && timing.doubleValue >= 0 && timing.doubleValue < 1e10)
                  sample.codecMicros = uint64_t(timing.doubleValue * 1e6);
              if (!host) {
                  sample.packets = [(NSNumber *)v[@"packetsReceived"] unsignedLongLongValue];
                  sample.lost = uint64_t(std::max(0LL, [(NSNumber *)v[@"packetsLost"] longLongValue]));
                  auto jitter = [(NSNumber *)v[@"jitter"] doubleValue];
                  if (jitter > 0 && jitter < 60)
                      sample.jitterMs = unsigned(std::lround(jitter * 1000));
              } else
                  sample.overloaded = [v[@"qualityLimitationReason"] isEqual:@"cpu"];
              sample.codec = format;
              NSNumber *efficient = (NSNumber *)v[host ? @"powerEfficientEncoder" : @"powerEfficientDecoder"];
              sample.efficient = efficient ? int(efficient.boolValue) : -1;
              NSString *impl = (NSString *)v[host ? @"encoderImplementation" : @"decoderImplementation"];
              sample.implementation =
                  ([impl localizedCaseInsensitiveContainsString:@"VideoToolbox"] || [impl hasPrefix:@"VT"])
                      ? "VideoToolbox"
                  : [impl localizedCaseInsensitiveContainsString:@"libvpx"] ? "libvpx"
                  : [impl localizedCaseInsensitiveContainsString:@"libaom"] ? "libaom"
                  : [impl localizedCaseInsensitiveContainsString:@"dav1d"]  ? "dav1d"
                                                                            : "WebRTC";
              // The pinned ObjC bridge marks every non-native-handle encoder
              // as accelerated. The desktop libaom path is always CPU-only.
              if (host && sample.implementation == "libaom")
                  sample.efficient = -1;
          }
          result->done = true;
        };
        // The selector is the sender or receiver for a verified MID. Never
        // guess the slot by SSRC order or by the largest byte counter.
        if (sender)
            [pc statisticsForSender:sender completionHandler:completion];
        else if (receiver)
            [pc statisticsForReceiver:receiver completionHandler:completion];
        else
            [pc statisticsWithCompletionHandler:completion];
        return reportReady;
    }
};
