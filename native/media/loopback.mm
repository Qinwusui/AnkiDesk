// Disposable two-peer media/transport probe. No screen, microphone, camera,
// pasteboard or input APIs. No signaling service or external ICE servers.
#import <AppKit/AppKit.h>
#import "offer.h"
#import "RTCSSLAdapter.h"
#import "RTCPeerConnectionFactory.h"
#import "RTCPeerConnectionFactoryOptions.h"
#import "RTCPeerConnection.h"
#import "RTCConfiguration.h"
#import "RTCMediaConstraints.h"
#import "RTCSessionDescription.h"
#import "RTCDataChannel.h"
#import "RTCDataChannelConfiguration.h"
#import "RTCStatisticsReport.h"
#import "RTCVideoSource.h"
#import "RTCVideoTrack.h"
#import "RTCI420Buffer.h"
#import "RTCRtpReceiver.h"
#import "RTCRtpSender.h"
#import "RTCRtpEncodingParameters.h"
#import "RTCRtpParameters.h"
#import "RTCDefaultVideoEncoderFactory.h"
#import "RTCVideoCodecInfo.h"
#import "RTCDefaultVideoDecoderFactory.h"
#import "RTCMTLNSVideoView.h"
#import "sdk/objc/components/video_frame_buffer/RTCCVPixelBuffer.h"
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <libproc.h>
#include <memory>
#include <string_view>
#include <unistd.h>
using namespace std::chrono;
static double now() { return duration<double>(steady_clock::now().time_since_epoch()).count(); }
static void pump(double until) {
    while (now() < until) {
        @autoreleasepool {
            auto event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                            untilDate:[NSDate dateWithTimeIntervalSinceNow:0.002]
                                               inMode:NSDefaultRunLoopMode
                                              dequeue:YES];
            if (event)
                [NSApp sendEvent:event];
            [NSApp updateWindows];
        }
    }
}
static bool waitFor(auto predicate, double seconds = 6) {
    double end = now() + seconds;
    while (!predicate() && now() < end)
        pump(now() + 0.005);
    return bool(predicate());
}
@interface Receiver : NSObject <RTCPeerConnectionDelegate, RTCDataChannelDelegate, RTCVideoRenderer> {
  @public
    std::atomic_int decoded, wrongSize, changed;
    int lastY;
#ifdef AD_DISPLAY_PROBE
    unsigned display;
    std::atomic_int wrongDisplay;
#endif
}
@property(atomic, strong) RTCDataChannel *channel;
@property(atomic, strong) RTCVideoTrack *video;
#ifdef AD_DISPLAY_PROBE
@property(atomic, strong) NSMutableDictionary<NSString *, RTCVideoTrack *> *tracks;
#endif
@property(atomic, strong) NSData *received;
@property(atomic, strong) RTCMTLNSVideoView *view;
@end
@implementation Receiver
- (void)peerConnection:(RTCPeerConnection *)pc didChangeSignalingState:(RTCSignalingState)s {
}
- (void)peerConnectionShouldNegotiate:(RTCPeerConnection *)pc {
}
- (void)peerConnection:(RTCPeerConnection *)pc didChangeIceConnectionState:(RTCIceConnectionState)s {
}
- (void)peerConnection:(RTCPeerConnection *)pc didChangeIceGatheringState:(RTCIceGatheringState)s {
}
- (void)peerConnection:(RTCPeerConnection *)pc didGenerateIceCandidate:(RTCIceCandidate *)c {
}
- (void)peerConnection:(RTCPeerConnection *)pc didRemoveIceCandidates:(NSArray<RTCIceCandidate *> *)c {
}
- (void)peerConnection:(RTCPeerConnection *)pc didOpenDataChannel:(RTCDataChannel *)channel {
    if ([channel.label isEqualToString:@"ankidesk.lab"]) {
        channel.delegate = self;
        self.channel = channel;
    }
}
- (void)peerConnection:(RTCPeerConnection *)pc
        didAddReceiver:(RTCRtpReceiver *)receiver
               streams:(NSArray<RTCMediaStream *> *)streams {
#ifdef AD_DISPLAY_PROBE
    if (self.tracks && [receiver.track isKindOfClass:RTCVideoTrack.class]) {
        @synchronized(self) {
            self.tracks[receiver.track.trackId] = (RTCVideoTrack *)receiver.track;
        }
        return;
    }
#endif
    if ([receiver.track isKindOfClass:RTCVideoTrack.class])
        self.video = (RTCVideoTrack *)receiver.track;
}
- (void)dataChannelDidChangeState:(RTCDataChannel *)channel {
}
- (void)dataChannel:(RTCDataChannel *)channel didReceiveMessageWithBuffer:(RTCDataBuffer *)buffer {
#ifdef AD_CROSS_PROBE
    if (buffer.isBinary && buffer.data.length > 0 && buffer.data.length <= 128)
#else
    if (buffer.isBinary && buffer.data.length == 32)
#endif
        self.received = buffer.data;
}
- (void)setSize:(CGSize)size {
    [self.view setSize:size];
}
- (void)renderFrame:(RTCVideoFrame *)frame {
    if (!frame)
        return;
    if (frame.width != 1920 || frame.height != 1080)
        ++wrongSize;
    auto buf = [frame.buffer toI420];
    if (!buf)
        return;
#ifdef AD_DISPLAY_PROBE
    if (frame.width < 624 || frame.height < 80 ||
        abs(buf.dataY[buf.strideY * 32 + 592] - int(40 + 72 * display)) > 20)
        ++wrongDisplay;
#endif
    auto current = buf.dataY[0];
    if (abs(current - lastY) > 4)
        ++changed;
    lastY = current;
    [self.view renderFrame:frame];
    ++decoded;
}
@end
static bool negotiate(RTCPeerConnection *a, RTCPeerConnection *b, RTCMediaConstraints *constraints,
                      bool offer, std::function<void(std::string_view)> validate = {}) {
    // Wait for gathering before passing the SDP directly to the peer in this
    // process. No SDP or ICE endpoints are serialized to logs or to disk.
    auto result = std::make_shared<std::atomic_int>(0);
    auto created = ^(RTCSessionDescription *description, NSError *error) {
      if (error || ![description.sdp containsString:@"a=fingerprint:sha-256"]) {
          *result = -1;
          return;
      }
      RTCSessionDescription *local = description;
      if (offer) {
          NSString *sdp = labVideoOffer(description.sdp);
          if (![sdp isEqual:description.sdp])
              local = [[RTCSessionDescription alloc] initWithType:description.type sdp:sdp];
      }
      [a setLocalDescription:local
           completionHandler:^(NSError *e) {
             *result = e ? -1 : 1;
           }];
    };
    if (offer)
        [a offerForConstraints:constraints completionHandler:created];
    else
        [a answerForConstraints:constraints completionHandler:created];
    if (!waitFor([&] { return result->load() != 0; }) || *result != 1)
        return false;
    if (!waitFor([&] { return a.iceGatheringState == RTCIceGatheringStateComplete; }))
        return false;
    if (![a.localDescription.sdp containsString:@"a=candidate:"])
        return false;
    if (validate)
        validate(a.localDescription.sdp.UTF8String);
    [b setRemoteDescription:a.localDescription
          completionHandler:^(NSError *e) {
            *result = e ? -1 : 2;
          }];
    return waitFor([&] { return *result != 1; }) && *result == 2;
}
static bool check(RTCDataChannel *sender, Receiver *sink) {
    uint8_t value[32];
    arc4random_buf(value, sizeof(value));
    NSData *data = [NSData dataWithBytes:value length:sizeof(value)];
    if (![sender sendData:[[RTCDataBuffer alloc] initWithData:data isBinary:YES]])
        return false;
    return waitFor([&] { return [data isEqual:sink.received]; });
}
#include "../tests/pattern.hpp"
static NSDictionary *mediaStats(RTCPeerConnection *pc, NSString *type) {
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    __block NSDictionary *out = nil;
    [pc statisticsWithCompletionHandler:^(RTCStatisticsReport *report) {
      for (RTCStatistics *s in report.statistics.allValues) {
          if (![s.type isEqual:type] || ![s.values[@"kind"] isEqual:@"video"])
              continue;
          NSMutableDictionary *metrics = [NSMutableDictionary new];
          for (NSString *key in @[
                   @"framesEncoded",
                   @"framesDecoded",
                   @"framesDropped",
                   @"frameWidth",
                   @"frameHeight",
                   @"encoderImplementation",
                   @"decoderImplementation",
                   @"powerEfficientEncoder",
                   @"powerEfficientDecoder",
                   @"packetsLost",
                   @"bytesSent",
                   @"framesReceived",
                   @"packetsSent",
                   @"packetsReceived",
                   @"retransmittedPacketsSent",
                   @"nackCount",
                   @"pliCount",
                   @"keyFramesDecoded",
                   @"keyFramesEncoded",
                   @"jitterBufferEmittedCount",
                   @"bytesReceived"
               ])
              if (s.values[key])
                  metrics[key] = s.values[key];
          NSString *codec = (NSString *)s.values[@"codecId"];
          if (codec)
              metrics[@"codec"] = report.statistics[codec].values[@"mimeType"];
          out = metrics;
      }
      dispatch_semaphore_signal(done);
    }];
    if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)))
        return nil;
    return out;
}
#include "codecs_mac.hpp"
#ifdef AD_DISPLAY_PROBE
#include "../tests/display_streams_mac.hpp"
#ifdef AD_CROSS_PROBE
#include "../tests/display_cross_mac.hpp"
#endif
#else
static uint64_t footprint() {
    rusage_info_v0 info{};
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V0, reinterpret_cast<rusage_info_t *>(&info)) != 0)
        return 0;
    return info.ri_phys_footprint;
}

static int test(NSString *requested, bool textured, int seconds) {
    auto encoder = [FormatEncoder new];
    encoder.formatName = requested;
    auto decoder = [FormatDecoder new];
    decoder.formatName = requested;
    if (!encoder.supportedCodecs.count || !decoder.supportedCodecs.count)
        return 9;
    auto factory = [[RTCPeerConnectionFactory alloc] initWithEncoderFactory:encoder decoderFactory:decoder];
    if (!factory || ![RTCMTLNSVideoView isMetalAvailable])
        return 2;
    auto options = [RTCPeerConnectionFactoryOptions new];
    options.ignoreLoopbackNetworkAdapter = NO;
    options.ignoreWiFiNetworkAdapter = YES;
    options.ignoreVPNNetworkAdapter = YES;
    options.ignoreCellularNetworkAdapter = YES;
    options.ignoreEthernetNetworkAdapter = YES;
    [factory setOptions:options];
    auto config = [RTCConfiguration new];
    config.iceServers = @[];
    config.sdpSemantics = RTCSdpSemanticsUnifiedPlan;
    auto constraints = [[RTCMediaConstraints alloc] initWithMandatoryConstraints:nil optionalConstraints:nil];
    auto source = [factory videoSourceForScreenCast:YES];
    [source adaptOutputFormatToWidth:1920 height:1080 fps:30];
    auto capture = [[RTCVideoCapturer alloc] initWithDelegate:source];
    auto a = [Receiver new], b = [Receiver new];
    auto sender = [factory peerConnectionWithConfiguration:config constraints:constraints delegate:a];
    auto viewer = [factory peerConnectionWithConfiguration:config constraints:constraints delegate:b];
    auto track = [factory videoTrackWithSource:source trackId:@"lab-pattern"];
    auto senderTrack = [sender addTrack:track streamIds:@[ @"lab" ]];
    if (!senderTrack)
        return 3;
    a.channel = [sender dataChannelForLabel:@"ankidesk.lab" configuration:[RTCDataChannelConfiguration new]];
    a.channel.delegate = a;
    if (!negotiate(sender, viewer, constraints, true))
        return 4;
    if (!negotiate(viewer, sender, constraints, false))
        return 5;
    if (!waitFor([&] {
            return b.video && a.channel.readyState == RTCDataChannelStateOpen &&
                   b.channel.readyState == RTCDataChannelStateOpen;
        }))
        return 6;
    auto params = senderTrack.parameters;
    params.degradationPreference = @(RTCDegradationPreferenceMaintainFramerateAndResolution);
    for (RTCRtpEncodingParameters *layer in params.encodings) {
        layer.maxFramerate = @30;
        layer.minBitrateBps = @2000000;
        layer.maxBitrateBps = @8000000;
        layer.numTemporalLayers = @1;
    }
    senderTrack.parameters = params;
    if (!check(a.channel, b) || !check(b.channel, a))
        return 7;
    auto window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 800, 450)
                                              styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    window.title = @"AnkiDesk Lab · 本机 WebRTC 测试图（不采集屏幕）";
    window.releasedWhenClosed = NO;
    b.view = [[RTCMTLNSVideoView alloc] initWithFrame:window.contentView.bounds];
    window.contentView = b.view;
    [window center];
    [window orderFront:nil];
    [b.video addRenderer:b];
    // Keep the six-second smoke test by default; allow longer local regression runs.
    // Frames that the encoder discards while adapting are never called rendered.
    ProbePattern pattern;
    pattern.textured = textured;
    auto warmup = now();
    for (int i = 0; i < 90 && window.visible; i++) {
        pump(warmup + i / 30.0);
        if (!pattern.feed(capture, i))
            return 10;
    }
    pump(warmup + 3.0);
    int before = b->decoded.load(), changes = b->changed.load();
    const auto baseline = footprint();
    auto peak = baseline;
    constexpr uint64_t growthLimit = 384ULL * 1024 * 1024;
    int lastChanged = changes;
    bool healthy = baseline != 0;
    auto start = now();
    int sent = 0;
    for (int i = 0; i < seconds * 30 && window.visible && healthy; ++i) {
        pump(start + i / 30.0);
        if (!pattern.feed(capture, i))
            return 10;
        sent++;
        if (sent % (5 * 30) == 0 || sent == seconds * 30) {
            const auto sample = footprint();
            peak = std::max(peak, sample);
            const int changed = b->changed.load();
            healthy = sample != 0 && peak - baseline < growthLimit && changed > lastChanged;
            lastChanged = changed;
        }
    }
    pump(start + sent / 30.0);
    double elapsed = now() - start;
    int steadyDecoded = b->decoded.load() - before, steadyChanged = b->changed.load() - changes;
    pump(now() + 0.6);
    auto out = mediaStats(sender, @"outbound-rtp"), in = mediaStats(viewer, @"inbound-rtp");
    [b.video removeRenderer:b];
    [window close];
    [a.channel close];
    [b.channel close];
    [sender close];
    [viewer close];
    bool ok = healthy && sent == seconds * 30 && steadyDecoded >= seconds * 25 && b->wrongSize == 0 &&
              steadyChanged >= seconds * 25 &&
              [out[@"framesEncoded"] intValue] >= steadyDecoded &&
              [in[@"framesDecoded"] intValue] >= steadyDecoded && [out[@"codec"] isEqual:in[@"codec"]];
    ok = ok && [out[@"codec"] isEqual:[@"video/" stringByAppendingString:requested]];
    auto report = @{
        @"requested" : requested,
        @"hevc_rtx_workaround" : @([requested isEqual:@"H265"]),
        @"source_format" : @"NV12",
        @"synthetic" : @YES,
        @"pattern" : textured ? @"grid" : @"stripe",
        @"two_way_data" : @YES,
        @"source_frames" : @(90 + sent),
        @"steady_source_frames" : @(sent),
        @"steady_seconds" : @(elapsed),
        @"steady_callbacks" : @(steadyDecoded),
        @"steady_changed" : @(steadyChanged),
        @"steady_callback_fps" : @(steadyDecoded / elapsed),
        @"footprint_baseline_bytes" : @(baseline),
        @"footprint_peak_bytes" : @(peak),
        @"footprint_growth_limit_bytes" : @(growthLimit),
        @"progress_and_memory_ok" : @(healthy),
        @"full_acceptance" : @NO,
        @"renderer_callbacks" : @(b->decoded.load()),
        @"changing_frames" : @(b->changed.load()),
        @"resized" : @(b->wrongSize.load()),
        @"send" : out ?: @{},
        @"receive" : in ?: @{},
        @"smoke_passed" : @(ok)
    };
    auto json = [NSJSONSerialization dataWithJSONObject:report
                                                options:NSJSONWritingPrettyPrinted
                                                  error:nullptr];
    fwrite(json.bytes, 1, json.length, stdout);
    puts("");
    return ok ? 0 : 8;
}
#endif
int main(int argc, char **argv) {
    @autoreleasepool {
#ifdef AD_DISPLAY_PROBE
#ifdef AD_CROSS_PROBE
        if ((argc != 2 && (argc != 3 || strcmp(argv[2], "--estimate"))) ||
            (strcmp(argv[1], "2") && strcmp(argv[1], "3")))
#else
        if (argc != 2 || (strcmp(argv[1], "2") && strcmp(argv[1], "3")))
#endif
            return 64;
#else
        NSString *requested = argc >= 2 ? [NSString stringWithUTF8String:argv[1]] : @"VP8";
        int seconds = 6;
        if (const auto *duration = std::getenv("ANKIDESK_SCREEN_SECONDS")) {
            const auto *end = duration + strlen(duration);
            const auto parsed = std::from_chars(duration, end, seconds);
            if (parsed.ec != std::errc{} || parsed.ptr != end || seconds < 6 || seconds > 3600)
                return 64;
        }
        if (argc > 3 || (argc == 3 && strcmp(argv[2], "grid") != 0) ||
            ![@[ @"VP8", @"H264", @"H265", @"AV1" ] containsObject:requested])
            return 64;
#endif
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [NSApp finishLaunching];
        if (!RTCInitializeSSL())
            return 1;
        int result;
        @autoreleasepool {
#ifdef AD_CROSS_PROBE
            result = cross::run(unsigned(argv[1][0] - '0'), argc == 3);
#elif defined(AD_DISPLAY_PROBE)
            result = displayStreams(unsigned(argv[1][0] - '0'));
#else
            result = test(requested, argc == 3, seconds);
#endif
        }
        RTCCleanupSSL();
        if (result)
            fprintf(stderr, "RTC probe failed: stage %d\n", result);
        return result;
    }
}
