// Standalone loopback, no external signaling, capture, input sink or user content.
// Build the actual pattern-only DesktopEndpoint and its recovery decoder, but
// do not invoke the worker entry point or load an Agent configuration.
#if !defined(AD_PATTERN_ONLY) || !defined(AD_TEST_ORIGIN)
#error Only available in a test-only executable
#endif
#define main patternWorkerMain
#include "../media/desktop_mac.mm"
#undef main

@interface RotationWindow : NSWindow
@end
@implementation RotationWindow
- (BOOL)isKeyWindow { return YES; }
@end

@interface RotationSink : RTCMTLNSVideoView {
  @public
    std::atomic_int angle, rawWidth, rawHeight;
    std::atomic_uint submitted;
}
@end
@implementation RotationSink
- (void)renderFrame:(RTCVideoFrame *)frame {
    if (frame) {
        angle = int(frame.rotation);
        rawWidth = frame.width;
        rawHeight = frame.height;
        [super renderFrame:frame];
        ++submitted;
    }
}
@end

namespace {
void exchangeDescription(RTCPeerConnection *from, RTCPeerConnection *to, RTCMediaConstraints *constraints,
                         bool offer, NSString *codec) {
    auto state = std::make_shared<std::atomic_int>(0);
    auto done = ^(RTCSessionDescription *desc, NSError *err) {
      if (!desc || err) {
          *state = -1;
          return;
      }
      [from setLocalDescription:desc completionHandler:^(NSError *error) { *state = error ? -1 : 1; }];
    };
    if (offer)
        [from offerForConstraints:constraints completionHandler:done];
    else
        [from answerForConstraints:constraints completionHandler:done];
    require(wait([&] { return *state != 0; }) && *state == 1);
    require(wait([&] { return from.iceGatheringState == RTCIceGatheringStateComplete; }));
    auto desc = from.localDescription;
    require([desc.sdp containsString:@"a=fingerprint:sha-256"] &&
            [desc.sdp containsString:[codec stringByAppendingString:@"/90000"]] &&
            [desc.sdp containsString:@"urn:3gpp:video-orientation"]);
    [to setRemoteDescription:desc completionHandler:^(NSError *error) { *state = error ? -1 : 2; }];
    require(wait([&] { return *state != 1; }) && *state == 2);
}
void exercise(NSString *codec) {
    auto sink = [DesktopEndpoint new];
    auto sourcePeer = [FileEndpoint new];
    auto encoder = [FormatEncoder new];
    auto decoder = [FormatDecoder new];
    encoder.formatName = decoder.formatName = codec;
    __weak DesktopEndpoint *target = sink;
    decoder.present = ^(RTCVideoFrame *frame, RTCVideoRotation rotation) { [target latest:frame rotation:rotation]; };
    auto factory = [[RTCPeerConnectionFactory alloc] initWithEncoderFactory:encoder decoderFactory:decoder];
    auto options = [RTCPeerConnectionFactoryOptions new];
    options.ignoreLoopbackNetworkAdapter = NO;
    options.ignoreWiFiNetworkAdapter = options.ignoreEthernetNetworkAdapter =
        options.ignoreCellularNetworkAdapter = options.ignoreVPNNetworkAdapter = YES;
    [factory setOptions:options];
    auto config = [RTCConfiguration new];
    config.sdpSemantics = RTCSdpSemanticsUnifiedPlan;
    config.iceServers = @[];
    auto constraints = [[RTCMediaConstraints alloc] initWithMandatoryConstraints:nil optionalConstraints:nil];
    auto from = [factory peerConnectionWithConfiguration:config constraints:constraints delegate:sourcePeer];
    auto to = [factory peerConnectionWithConfiguration:config constraints:constraints delegate:sink];
    auto source = [factory videoSourceForScreenCast:YES];
    auto capture = [[RTCVideoCapturer alloc] initWithDelegate:source];
    auto track = [factory videoTrackWithSource:source trackId:@"orientation-pattern"];
    require([from addTrack:track streamIds:@[ @"test" ]] != nil);
    // This test connects its two in-process peers directly, not an authenticated session.
    sink->verified = true;
    for (RTCRtpTransceiver *tx in from.transceivers)
        ad::macVideo::configure(factory, tx, ad::macVideo::format(codec));
    exchangeDescription(from, to, constraints, true, codec);
    exchangeDescription(to, from, constraints, false, codec);
    require(wait([&] { return sink.video && to.connectionState == RTCPeerConnectionStateConnected; }));
    auto window = [[RotationWindow alloc] initWithContentRect:NSMakeRect(0, 0, 800, 600)
                                                   styleMask:NSWindowStyleMaskTitled
                                                     backing:NSBackingStoreBuffered defer:NO];
    window.releasedWhenClosed = NO;
    auto view = [[RotationSink alloc] initWithFrame:window.contentView.bounds];
    auto area = [[ADViewport alloc] initWithFrame:window.contentView.bounds video:view];
    window.contentView = area;
    sink.view = view;
    sink.viewport = area;
    [sink.video addRenderer:sink];
    namespace i = ad::input;
    std::vector<i::Event> events;
    [area enableControl:[&](const i::Frame &packet) {
        events.push_back(i::decode(packet.pointer, packet.bytes));
        return true;
    } target:i::KeyTarget::android];
    int sequence = 0;
    auto stage = [&](int width, int height, RTCVideoRotation rotation, bool recover) {
        auto before = view->submitted.load();
        auto markers = sink->stampChanges.load();
        ProbePattern pattern(width, height);
        [source adaptOutputFormatToWidth:width height:height fps:30];
        if (recover) {
            std::lock_guard lock(sink->renderLock);
            sink->recoveryPath = true;
        }
        auto start = now();
        for (int j = 0; j < 45; ++j) {
            auto until = start + j / 30.;
            while (now() < until)
                pump(.003);
            require(pattern.feed(capture, ++sequence, rotation));
        }
        bool portrait = (height > width) != (rotation == 90 || rotation == 270);
        auto r = view.frame;
        bool fresh;
        {
            std::lock_guard lock(sink->renderLock);
            fresh = sink->latestPath;
        }
        std::cout << codec.UTF8String << " source=" << width << 'x' << height << " angle=" << int(rotation)
                  << " latest=" << fresh << " sink=" << view->rawWidth << 'x' << view->rawHeight
                  << " angle=" << view->angle << " viewport=" << r.size.width << 'x' << r.size.height
                  << " frames=" << view->submitted - before << " markers=" << sink->stampChanges - markers
                  << std::endl;
        require(!window.visible && !sink->failed && recover == fresh && view->submitted >= before + 15 &&
                sink->stampChanges >= markers + 15 && view->angle == rotation && view->rawWidth == width &&
                view->rawHeight == height);
        require(std::abs(r.size.width - (portrait ? 337.5 : 800.)) < .01 &&
                std::abs(r.size.height - (portrait ? 600. : 450.)) < .01);
        require(!area.controlling);
        [area toggleControl:nil];
        require(area.controlling);
        auto point = [&](double x, double y) {
            return [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:NSMakePoint(x, y)
                                 modifierFlags:0 timestamp:1 windowNumber:window.windowNumber
                                       context:nil eventNumber:0 clickCount:1 pressure:1];
        };
        size_t count = events.size();
        [area mouseDown:point(10, 10)];
        require(events.size() == count);
        [area mouseDown:point(400, 300)];
        require(events.size() == count + 1);
        auto b = std::get<i::Button>(events.back());
        require(b.down && b.point.x == .5f && b.point.y == .5f);
    };
    stage(1280, 720, RTCVideoRotation_0, false);
    stage(1280, 720, RTCVideoRotation_180, false);
    stage(1280, 720, RTCVideoRotation_90, false);
    stage(1280, 720, RTCVideoRotation_0, true);
    stage(1280, 720, RTCVideoRotation_270, true);
    stage(1280, 720, RTCVideoRotation_90, true);
    stage(1280, 720, RTCVideoRotation_0, true);
    stage(720, 1280, RTCVideoRotation_0, true);
    stage(1280, 720, RTCVideoRotation_0, true);
    [area disconnect];
    [sink.video removeRenderer:sink];
    [window close];
    [from close];
    [to close];
    require(events.size() == 18);
    for (size_t j = 0; j < events.size(); ++j)
        require(std::get<i::Button>(events[j]).down == (j % 2 == 0));
}
} // namespace
int main() {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
        if (!RTCInitializeSSL() || ![RTCMTLNSVideoView isMetalAvailable])
            return 2;
        try {
            for (NSString *codec in @[ @"H264", @"H265" ]) {
                @autoreleasepool { exercise(codec); }
            }
        } catch (...) {
            std::cerr << "FAIL WebRTC orientation" << std::endl;
            return 1;
        }
        RTCCleanupSSL();
        std::cout << "PASS H264 + H265 loopback orientation, recovery, bars, paired releases and focus gate\n";
    }
}
