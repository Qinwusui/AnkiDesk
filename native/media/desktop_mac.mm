#import <AppKit/AppKit.h>
#include "rtc_signal_mac.hpp"
#include "role_gate.hpp"
#include "agent_proof.hpp"
#include "video_metrics_mac.hpp"
#include "../session/display_demand.hpp"
#include "../session/pulse.hpp"
#include "../session/ice_restart.hpp"
#include "clipboard.hpp"
#include "../session/input_session.hpp"
#import "RTCDefaultVideoDecoderFactory.h"
#import "RTCDefaultVideoEncoderFactory.h"
#include "codecs_mac.hpp"
#include "codec_selection_mac.hpp"
#include "../session/codec_recovery.hpp"
#import "RTCVideoSource.h"
#import "RTCVideoTrack.h"
#import "RTCMTLNSVideoView.h"
#import "RTCRtpReceiver.h"
#import "RTCRtpSender.h"
#import "RTCRtpTransceiver.h"
#import "RTCRtpParameters.h"
#import "RTCRtpEncodingParameters.h"
#import "RTCI420Buffer.h"
#import "sdk/objc/components/video_frame_buffer/RTCCVPixelBuffer.h"
#include <cmath>
#include "turn_tls.hpp"
#include "../agent/proxy_json.hpp"
#include "viewport_mac.hpp"
#include "display_sender_mac.hpp"
namespace ctl = ad::control;
namespace wire = ad::wire;
using auth::require;
#ifdef AD_PATTERN_ONLY
static double now() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }
#include "../tests/pattern.hpp"
#include "../tests/input_probe.hpp"
#include "../tests/codec_input_probe.hpp"
#else
#include "share_mac.hpp"
#include "control_mac.hpp"
#endif

#include "relay_video_mac.hpp"
#include "ice_restart_mac.hpp"

struct RoutedInput {
    unsigned slot;
    bool pointer;
    std::string payload;
};
@interface DesktopEndpoint : FileEndpoint <RTCVideoRenderer> {
  @public
    ad::input::Inbox incoming;
    // Keep all display IPC on the owning thread. The RTC callback only
    // hands off bounded event bytes and never looks up a live NSWindow.
    std::atomic_uint multiCount, receivedTracks;
    std::unique_ptr<ctl::DisplaySession> subscription;
    std::unique_ptr<ctl::DisplayRates> displayRates;
    std::optional<unsigned> displayRequest;
    std::deque<RoutedInput> displayInput;
    std::mutex routeLock;
    unsigned routeMask, routeRevision;
    bool resetDisplays, codecSwitching, budgetRelay; // owner thread only
    ad::exchange::Clipboard exchange;
    ctl::VideoDemand demand;
    ctl::Pulse pulse;
    std::unique_ptr<MacIceRestart> restart;
    unsigned requestedFps, maxFps;
    bool adaptive;
    std::optional<ctl::QualitySample> feedback;
    std::atomic<int64_t> interactionMs;
    std::atomic_bool minimized;
    std::atomic_uint frames, changes, fullFrames;
    std::atomic_bool verified, failed, pathChanged;
    std::atomic_bool allowRecovery;
    Inbox videoMessages;
    int last, lastStamp;
    std::atomic_uint stampChanges, stamped, marked4k;
    std::mutex renderLock;
    bool recoveryPath, latestPath, pauseForHandoff;
    int lastWidth, lastHeight, lastRotation;
#ifdef AD_PATTERN_ONLY
    fixture::InputProbe probe;
    bool backgroundFixture, losePulse, pressureFixture;
    unsigned displayPressure, displayHidden;
    std::atomic_uint draws;
#endif
}
- (void)latest:(RTCVideoFrame *)frame rotation:(RTCVideoRotation)rotation;
- (void)present:(RTCVideoFrame *)frame;
@property(atomic, strong) RTCVideoTrack *video;
@property(atomic, strong) RTCDataChannel *pointer;
@property(atomic, strong) RTCDataChannel *keys;
@property(atomic, strong) RTCDataChannel *clip;
@property(atomic, strong) RTCDataChannel *videoRecovery;
@property(atomic, strong) RTCMTLNSVideoView *view;
@property(atomic, strong) ADViewport *viewport;
@property(nonatomic, assign) BOOL host;
@end
@implementation DesktopEndpoint
- (void)peerConnection:(RTCPeerConnection *)pc
        didChangeLocalCandidate:(RTCIceCandidate *)local
                remoteCandidate:(RTCIceCandidate *)remote
                 lastReceivedMs:(int)lastDataReceivedMs
                   changeReason:(NSString *)reason {
    pathChanged = true;
}
- (void)peerConnection:(RTCPeerConnection *)pc didOpenDataChannel:(RTCDataChannel *)channel {
    if ([channel.label isEqual:@"video-recovery-v1"]) {
        if (!self.host || !verified || !allowRecovery || !channel.isOrdered || self.videoRecovery) {
            [channel close];
            return;
        }
        self.videoRecovery = channel;
        channel.delegate = self;
        return;
    }
    if ([channel.label isEqual:@"exchange-v1"]) {
        if (!self.host || !verified || !channel.isOrdered || self.clip || !exchange.pending.allowed()) {
            [channel close];
            return;
        }
        self.clip = channel;
        channel.delegate = self;
        return;
    }
    if (!self.host) {
        failed = true;
        [channel close];
        return;
    }
    if ([channel.label isEqual:@"control"] && channel.isOrdered && !self.channel) {
        self.channel = channel;
        channel.delegate = self;
    } else if ([channel.label isEqual:@"input"] && channel.isOrdered && !self.keys) {
        self.keys = channel;
        channel.delegate = self;
    } else if ([channel.label isEqual:@"pointer"] && !channel.isOrdered && !self.pointer) {
        self.pointer = channel;
        channel.delegate = self;
    } else
        [channel close];
}
- (void)peerConnection:(RTCPeerConnection *)pc
        didAddReceiver:(RTCRtpReceiver *)receiver
               streams:(NSArray<RTCMediaStream *> *)streams {
    if (!self.host && verified && multiCount && [receiver.track isKindOfClass:RTCVideoTrack.class]) {
        if (++receivedTracks > multiCount)
            failed = true;
        return;
    }
    if (self.host || !verified || self.video || ![receiver.track isKindOfClass:RTCVideoTrack.class]) {
        failed = true;
        return;
    }
    self.video = (RTCVideoTrack *)receiver.track;
}
- (void)dataChannelDidChangeState:(RTCDataChannel *)channel {
    if (channel == self.videoRecovery) {
        // The optional extension may be declined. Its closing alone does not
        // invalidate a healthy source. A pending switch still fails closed.
        return;
    }
    if (channel == self.clip) {
        if (channel.readyState == RTCDataChannelStateClosed)
            exchange.pending.fail();
        return;
    }
    [super dataChannelDidChangeState:channel];
}
- (void)dataChannel:(RTCDataChannel *)channel didReceiveMessageWithBuffer:(RTCDataBuffer *)buffer {
    if (channel == self.videoRecovery) {
        if (!verified || !allowRecovery || !buffer.isBinary || buffer.data.length > 16100)
            videoMessages.fail();
        else
            videoMessages.push(buffer.data);
        return;
    }
    if (channel == self.clip) {
        if (!buffer.isBinary)
            exchange.pending.fail();
        else
            exchange.pending.push(buffer.data.bytes, buffer.data.length);
        return;
    }
    if (self.host && verified && (channel == self.pointer || channel == self.keys)) {
        if (!buffer.isBinary || !buffer.data.length || buffer.data.length > (multiCount ? 4222u : 4217u)) {
            failed = true;
            return;
        }
        // Serialize epoch validation with revocation and queue clearing. A
        // callback delayed across a pause must not insert an old packet after
        // the replacement input gate has reopened.
        std::lock_guard guard(routeLock);
        auto payload = pulse.unwrap({static_cast<const char *>(buffer.data.bytes), buffer.data.length});
#ifdef AD_PATTERN_ONLY
        if (payload.empty() && channel == self.keys && allowRecovery && !pulse.suspended())
            std::cerr << "codec-input-old-epoch" << std::endl;
#endif
        if (!payload.empty()) {
            if (multiCount) {
                unsigned index = 0;
                if (!ctl::DisplaySession::decodeInput(payload, routeRevision, routeMask, index))
                    return;
                if (displayInput.size() >= 256 || payload.size() > 4200) {
                    failed = true;
                    return;
                }
                displayInput.push_back({index, channel == self.pointer, std::string(payload)});
            } else
                incoming.push(channel == self.pointer, payload);
            interactionMs =
                std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
                    .count();
        }
        return;
    }
    if (channel != self.channel)
        return;
    if (!buffer.isBinary) {
        failed = true;
        inbox.fail();
        return;
    }
    inbox.push(buffer.data);
}
- (void)setSize:(CGSize)size {
    // Size notifications still arrive from the paced pre-outage renderer.
    // Derive geometry only from the frames selected for presentation below.
}
- (void)renderFrame:(RTCVideoFrame *)frame {
    std::lock_guard guard(renderLock);
    if (!latestPath)
        [self present:frame];
}
- (void)latest:(RTCVideoFrame *)frame rotation:(RTCVideoRotation)rotation {
    std::lock_guard guard(renderLock);
    if (!recoveryPath || !frame || !self.view || pulse.suspended() || !verified || failed)
        return;
    latestPath = true;
    auto pts = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
    auto fresh = [[RTCVideoFrame alloc] initWithBuffer:frame.buffer rotation:rotation timeStampNs:pts];
    fresh.timeStamp = frame.timeStamp;
    [self present:fresh];
}
- (void)present:(RTCVideoFrame *)frame {
    if (!frame || self.host || !verified || failed)
        return;
    auto size = ad::display::orientedSize({double(frame.width), double(frame.height)}, int(frame.rotation));
    if (lastWidth != size.x || lastHeight != size.y || lastRotation != frame.rotation) {
        const bool changed = lastRotation != frame.rotation ||
                             ad::display::remapped({double(lastWidth), double(lastHeight)}, size);
        lastWidth = int(size.x);
        lastHeight = int(size.y);
        lastRotation = int(frame.rotation);
        auto extent = CGSizeMake(size.x, size.y);
        auto target = self.view;
        [self.viewport enqueueVideoSize:extent remapped:changed forSurface:target];
        [target setSize:extent];
    }
#ifdef AD_PATTERN_ONLY
    // Reading a single marker must not require a 4K NV12 → I420 allocation.
    // Never run this code against a live capture or in the preview variant.
    int y = -1, stamp = -1;
    const auto inspect = [&](const uint8_t *luma, size_t stride) {
        if (!luma || frame.width < 640 || frame.height < 80 || stride < 640)
            return;
        y = luma[0];
        const auto *row = luma + 32 * stride;
        if (row[96] < 180 || row[128] > 72)
            return;
        unsigned value = 0, inverse = 0;
        for (unsigned bit = 0; bit < 12; ++bit) {
            value |= unsigned(row[168 + bit * 32] > 128) << bit;
            inverse |= unsigned(row[184 + bit * 32] > 128) << bit;
        }
        if ((value ^ inverse) == 4095)
            stamp = int(value);
    };
    if ([frame.buffer isKindOfClass:[RTCCVPixelBuffer class]]) {
        auto buffer = (RTCCVPixelBuffer *)frame.buffer;
        CVPixelBufferRef raw = buffer.pixelBuffer;
        if (raw && CVPixelBufferGetPlaneCount(raw) == 2 && CVPixelBufferGetHeightOfPlane(raw, 0) >= 80 &&
            CVPixelBufferLockBaseAddress(raw, kCVPixelBufferLock_ReadOnly) == kCVReturnSuccess) {
            inspect(static_cast<const uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(raw, 0)),
                    CVPixelBufferGetBytesPerRowOfPlane(raw, 0));
            CVPixelBufferUnlockBaseAddress(raw, kCVPixelBufferLock_ReadOnly);
        }
    }
    if (y < 0) {
        auto image = [frame.buffer toI420];
        if (image)
            inspect(image.dataY, image.strideY);
    }
    if (stamp >= 0 && !minimized && !pulse.suspended()) {
        ++stamped;
        if (stamp != lastStamp) {
            ++stampChanges;
            if (frame.width == 3840 && frame.height == 2160)
                ++marked4k;
        }
        lastStamp = stamp;
    }
    if (y >= 0 && abs(y - last) > 4) {
        ++changes;
        if (frame.width == 1920 && frame.height == 1080)
            ++fullFrames;
    }
    last = y;
#endif
    if (!minimized && !pulse.suspended()) {
        [self.view renderFrame:frame];
#ifdef AD_PATTERN_ONLY
        ++draws;
#endif
    }
    ++frames;
}
@end

static bool agentAlive() {
    pollfd fd{0, POLLIN, 0};
    int n = poll(&fd, 1, 0);
    if (n < 0)
        return errno == EINTR;
    if (fd.revents & (POLLHUP | POLLERR | POLLNVAL))
        return false;
    if (fd.revents & POLLIN) {
        char b;
        return recv(0, &b, 1, MSG_PEEK | MSG_DONTWAIT) > 0;
    }
    return true;
}
static void pump(double seconds = 0.006) {
    @autoreleasepool {
        auto event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                        untilDate:[NSDate dateWithTimeIntervalSinceNow:seconds]
                                           inMode:NSDefaultRunLoopMode
                                          dequeue:YES];
        if (event)
            [NSApp sendEvent:event];
        [NSApp updateWindows];
    }
}
static bool open(DesktopEndpoint *ep, RTCPeerConnection *pc) {
    return agentAlive() && !ep->failed && pc.connectionState == RTCPeerConnectionStateConnected &&
           ep.channel.readyState == RTCDataChannelStateOpen;
}
static void send(DesktopEndpoint *ep, const std::string &frame) {
    require(!frame.empty() && frame.size() <= 16400 && ep.channel.readyState == RTCDataChannelStateOpen);
    auto bytes = [NSData dataWithBytes:frame.data() length:frame.size()];
    require([ep.channel sendData:[[RTCDataBuffer alloc] initWithData:bytes isBinary:YES]]);
}
static std::string receive(DesktopEndpoint *ep) {
    auto message = ep->inbox.take();
    return std::string(ctl::raw(message));
}
static bool useDisplayEstimate(const Json &init) {
    return init.value("displays", 1u) > 1 && init.value("displayPolicy", 0u) > 1 &&
           !init.value("mobile", false) && !init.value("macVideo", false);
}
static std::string localMedia(RTCPeerConnection *pc, RTCMediaConstraints *constraints, bool offer,
                              const std::string &fp, ctl::DisplayTracks *tracks = nullptr,
                              unsigned selected = 0, bool displayEstimate = false) {
    require(!displayEstimate || (tracks && offer));
    auto stage = std::make_shared<std::atomic_int>(0);
    auto created = ^(RTCSessionDescription *sdp, NSError *error) {
      if (error || !sdp) {
          *stage = -1;
          return;
      }
      if (displayEstimate)
          sdp = displayEstimateOffer(sdp);
      [pc setLocalDescription:sdp
            completionHandler:^(NSError *e) {
              *stage = e ? -1 : 1;
            }];
    };
    if (offer)
        [pc offerForConstraints:constraints completionHandler:created];
    else
        [pc answerForConstraints:constraints completionHandler:created];
    require(wait([&] { return *stage != 0 || !agentAlive(); }) && *stage == 1);
    auto description = pc.localDescription.sdp;
    require(description.length);
    std::string sdp = description.UTF8String;
#ifdef AD_PATTERN_ONLY
    sdp = testLink(sdp);
#endif
    if (selected)
        ctl::video::validateDescription(sdp, selected, offer);
    if (tracks) {
        if (offer)
            tracks->offer(sdp, fp);
        else
            tracks->answer(sdp, fp);
    } else
        require(auth::descriptionFingerprint(sdp, true) == fp);
    return ctl::description(offer, sdp);
}
static void setRemoteMedia(RTCPeerConnection *pc, DesktopEndpoint *ep, bool offer, const std::string &fp,
                           ctl::DisplayTracks *tracks = nullptr, unsigned selected = 0) {
    for (unsigned i = 0; i < 12; ++i) {
        auto frame = receive(ep);
        auto msg = wire::single(frame, 2);
        if (msg.tag == 7 && offer)
            continue;
        std::string sdp;
        if (tracks) {
            auto b = ctl::body(frame, 5);
            require(wire::single(b, 0, 1).value == (offer ? 1u : 2u));
            sdp = wire::single(b, 2, 2).bytes;
            require(frame == ctl::description(offer, sdp));
            if (offer)
                tracks->offer(sdp, fp);
            else
                tracks->answer(sdp, fp);
        } else
            sdp = ctl::readDescription(frame, offer, fp);
#ifdef AD_PATTERN_ONLY
        if (!offer) {
            std::cerr << "media-answer video " << (sdp.find("m=video 0 ") == sdp.npos) << " h264 "
                      << (sdp.find(" H264/") != sdp.npos) << " vp8 " << (sdp.find(" VP8/") != sdp.npos)
                      << std::endl;
        }
#endif
        if (selected)
            ctl::video::validateDescription(sdp, selected, offer);
        auto desc = [[RTCSessionDescription alloc] initWithType:offer ? RTCSdpTypeOffer : RTCSdpTypeAnswer
                                                            sdp:ns(sdp)];
        auto stage = std::make_shared<std::atomic_int>(0);
        [pc setRemoteDescription:desc
               completionHandler:^(NSError *e) {
                 *stage = e ? -1 : 1;
               }];
        require(wait([&] { return *stage != 0; }) && *stage == 1);
        capRelayVideo(pc, ep->budgetRelay);
        if (ep->restart)
            ep->restart->negotiatedRemote(sdp);
        return;
    }
    throw auth::Invalid{};
}
static void serviceClipboard(DesktopEndpoint *ep) {
    auto dc = ep.clip;
    bool opened = dc && dc.readyState == RTCDataChannelStateOpen;
    ep->exchange.tick(opened, [dc](ad::transfer::View v) {
        if (!dc || dc.readyState != RTCDataChannelStateOpen || dc.bufferedAmount > 65536)
            return false;
        auto bytes = [NSData dataWithBytes:v.data() length:v.size()];
        return bool([dc sendData:[[RTCDataBuffer alloc] initWithData:bytes isBinary:YES]]);
    });
    pollfd fd{0, POLLIN, 0};
    if (input.find('\n') != input.npos || (poll(&fd, 1, 0) > 0 && (fd.revents & POLLIN))) {
        auto decision = command(Clock::now() + 1s);
        if (decision.at("op") == "focus-view" && !ep.host && ep.viewport.window) {
            NSWindow *viewer = ep.viewport.window;
            if (viewer.miniaturized)
                [viewer deminiaturize:nil];
            [NSApp activateIgnoringOtherApps:YES];
            [viewer makeKeyAndOrderFront:nil];
#ifdef AD_PATTERN_ONLY
            emit({{"op", "focused"}});
#endif
        } else if (decision.at("op") == "relay-update") {
            require(ep->restart && ep->verified);
            ep->restart->relayUpdate(decision);
            ad::media::wipeRelayIce(decision);
        } else if (decision.at("op") == "restart-ice") {
            if (ep->restart && ep->restart->usesInBand())
                return;
            require(ep->restart && ep->verified && !ep->codecSwitching && !ep->pauseForHandoff);
            ep->restart->command(ep->pulse, decision);
        } else if (ep.host && decision.at("op") == "handoff-pause") {
            require(ep->pulse.supported());
            ep->pauseForHandoff = decision.at("paused").get<bool>();
        } else if (!ep.host && decision.at("op") == "background-fps") {
            auto fps = decision.at("fps").get<unsigned>();
            require(ctl::backgroundRate(fps));
            ep->demand.background = fps;
#ifdef AD_PATTERN_ONLY
        } else if (!ep.host && decision.at("op") == "test-displays" && ep->subscription) {
            ep->displayRequest = decision.at("mask").get<unsigned>();
        } else if (!ep.host && decision.at("op") == "test-quality-pressure") {
            ep->pressureFixture = decision.at("pressure").get<bool>();
            ep->displayPressure = decision.value("slot", 0u);
        } else if (decision.at("op") == "test-pulse-loss") {
            ep->losePulse = decision.at("loss").get<bool>();
        } else if (!ep.host && decision.at("op") == "test-window-state") {
            auto slot = decision.value("slot", 0u);
            require(slot < 3);
            if (ep->subscription) {
                ep->backgroundFixture = decision.at("mode") == "inactive";
                if (decision.at("mode") == "minimized")
                    ep->displayHidden |= 1u << slot;
                else
                    ep->displayHidden &= ~(1u << slot);
            } else {
                ep->backgroundFixture = decision.at("mode") != "active";
                ep->minimized = decision.at("mode") == "minimized";
            }
#endif
        } else if (decision.at("op") != "ice") {
            if (decision.at("op") == "clipboard-auto" && !ep.host && ep.viewport)
                [ep.viewport updateClipboardState:decision.at("enabled").get<bool>()];
            ep->exchange.action(decision);
        }
    }
}
static bool viable(DesktopEndpoint *ep, RTCPeerConnection *pc) {
    return agentAlive() && !ep->failed && ep.channel.readyState == RTCDataChannelStateOpen &&
           (pc.connectionState == RTCPeerConnectionStateConnected ||
            ((ep->pulse.supported() || ep->pulse.suspended()) && pc.connectionState == RTCPeerConnectionStateDisconnected) ||
            (ep->restart && ep->restart->busy() &&
             pc.connectionState == RTCPeerConnectionStateConnecting));
}
static bool pulseTick(DesktopEndpoint *ep, RTCPeerConnection *pc, bool &wasHolding, auto changed) {
    if (ep->restart && !ep->codecSwitching && !ep->pauseForHandoff)
        ep->restart->rotate(ep->pulse);
    if (!viable(ep, pc) ||
        !ep->pulse.tick(Clock::now(), pc.connectionState != RTCPeerConnectionStateConnected,
                        [&](const auto &message) { send(ep, message); }))
        return false;
    if (ep->restart)
        ep->restart->tick(ep->pulse, [&](const auto &frame) { send(ep, frame); });
    bool hold = ep->pulse.suspended();
    if (hold != wasHolding) {
        Json status{{"op", hold ? "transport-hold" : "transport-back"}};
        if (!hold && ep->restart && ep->restart->checking())
            status["relay"] = ep->restart->confirm();
        ep->exchange.suspend(hold || ep->pauseForHandoff || ep->codecSwitching);
        changed(hold);
        emit(status);
        wasHolding = hold;
    }
    if (!hold && ep->restart && !ep->restart->busy() && !ep->codecSwitching)
        ep->restart->observe(ep->pathChanged.exchange(false));
    if (ep->restart && !ep->codecSwitching && !ep->pauseForHandoff)
        ep->restart->startInBand(ep->pulse);
    return true;
}
static void consume(DesktopEndpoint *ep, RTCPeerConnection *pc) {
    for (unsigned i = 0; i < 16; i++) {
        t::Bytes frame;
        {
            std::lock_guard lock(ep->inbox.mutex);
            if (ep->inbox.failed) {
                ep->failed = true;
                return;
            }
            if (ep->inbox.packets.empty())
                return;
            frame = std::move(ep->inbox.packets.front());
            ep->inbox.packets.pop_front();
        }
        auto msg = wire::single(ctl::raw(frame), 2);
        if (msg.tag == 5 && ep->restart && ep->restart->usesInBand()) {
            ep->restart->inBandDescription(ep->pulse, ctl::raw(frame));
            continue;
        }
        if (msg.tag == 11) {
#ifdef AD_PATTERN_ONLY
            if (ep->losePulse)
                continue;
#endif
            if (open(ep, pc))
                ep->pulse.read(
                    msg.bytes, Clock::now(), [&](const auto &message) { send(ep, message); },
                    [&] {
                        if (ep->subscription)
                            ep->resetDisplays = true;
                        else
                            [ep.viewport setSuspended:ep->pulse.suspended() || ep->codecSwitching];
                    });
            continue;
        }
        if (msg.tag == 12 && ep->subscription) {
            ep->subscription->read(msg.bytes);
            continue;
        }
        if (msg.tag == 8) {
            ep->failed = true;
            return;
        }
        if (ep.host && msg.tag == 10) {
            if (ep->subscription) {
                require(bool(ep->displayRates));
                ep->displayRates->receive(msg.bytes, *ep->subscription, Clock::now(), ep->pulse.rttMs(),
                                          ep->pulse.suspended() || ep->pauseForHandoff);
                continue;
            }
            auto report = ctl::readReport(msg.bytes, ep->adaptive);
            ep->requestedFps = std::min(ep->maxFps, report.fps);
            ep->feedback = report.feedback;
            continue;
        }
        if (msg.tag == 6) {
            auto ice = wire::single(msg.bytes, 2, 1).bytes;
            require(ice.size() < 4096);
            std::string mid;
            uint64_t index = 0;
            wire::Reader r(msg.bytes);
            while (auto f = r.next()) {
                if (f->tag == 2)
                    mid = f->bytes;
                if (f->tag == 3)
                    index = f->value;
            }
            require(index <= std::max(1u, ep->multiCount.load()) && mid.size() <= 64);
            auto candidate = [[RTCIceCandidate alloc] initWithSdp:ns(std::string(ice))
                                                    sdpMLineIndex:int(index)
                                                           sdpMid:ns(mid)];
            if (ep->restart && ep->restart->usesInBand())
                ep->restart->inBandCandidate(candidate);
            else
                [pc addIceCandidate:candidate completionHandler:^(NSError *) {}];
        } else
            require(!ep.host && (msg.tag == 7 || msg.tag == 9));
    }
}
static NSWindow *viewerWindow(DesktopEndpoint *ep) {
    require([RTCMTLNSVideoView isMetalAvailable]);
    auto w =
        [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 960, 540)
                                    styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                              NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable
                                      backing:NSBackingStoreBuffered
                                        defer:NO];
    w.title = @"AnkiDesk · 远程控制";
    w.releasedWhenClosed = NO;
    ep.view = [[RTCMTLNSVideoView alloc] initWithFrame:w.contentView.bounds];
    ep.viewport = [[ADViewport alloc] initWithFrame:w.contentView.bounds video:ep.view];
    w.contentView = ep.viewport;
#ifndef AD_PATTERN_ONLY
    [ep.viewport enableLocalDisplays];
#endif
    [w makeFirstResponder:ep.viewport];
    [w center];
#ifndef AD_PATTERN_ONLY
    [NSApp activateIgnoringOtherApps:YES];
#endif
    [w makeKeyAndOrderFront:nil];
    [ep.video addRenderer:ep];
    return w;
}
#include "display_session_mac.hpp"
#include "codec_recovery_mac.hpp"
// A backgrounded viewer still has a time-critical, one-second peer heartbeat.
// Avoid App Nap only while the authenticated session runs. Never inhibit user
// idle sleep, display sleep, screen locking or explicit system sleep.
struct SessionActivity {
    id token =
        [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep
                                                     reason:@"AnkiDesk active remote session"];
    ~SessionActivity() { [NSProcessInfo.processInfo endActivity:token]; }
};
static void run(Json &init) {
    const bool host = init.at("host").get<bool>(), relay = init.at("relay").get<bool>();
    require(!init.value("budgetRelay", false) || relay);
    auto sid = init.at("sid").get<std::string>(), local = init.at("local").get<std::string>(),
         peer = init.at("peer").get<std::string>();
    require(init.at("op") == "start-view" && auth::uuid(sid) && auth::uuid(local) && auth::uuid(peer) &&
            local != peer);

    std::unique_ptr<ad::turn::Relay> tls;
    std::string bridgeOrigin, bridgeCert;
    ad::proxy::WireProxy wireProxy;
    if (init.contains("proxy")) {
        wireProxy = ad::proxy::fromJson(init.at("proxy"));
        ad::proxy::wipeJsonPassword(init);
    }
    if (wireProxy.active()
#ifdef AD_PATTERN_ONLY
        || init.contains("labTurnCA")
#endif
    ) {
        auto &urls = init.at("ice");
#ifdef AD_PATTERN_ONLY
        const bool mixed = init.value("mixedLabIce", false);
        require(urls.is_array() && (mixed ? (!relay && init.at("loopback").get<bool>() && urls.size() == 2)
                                          : ((relay || init.value("routeProbe", false)) && urls.size() == 1)));
#else
        require(urls.is_array() && relay && urls.size() == 1);
#endif
        auto &url = urls.back().at("url");
        bridgeOrigin = url.get<std::string>();
#ifdef AD_PATTERN_ONLY
        bridgeCert = init.value("labTurnCA", "");
#endif
        tls = std::make_unique<ad::turn::Relay>(bridgeOrigin, bridgeCert, wireProxy);
        url = tls->url();
    }
    auto encoder = [FormatEncoder new];
    bool flexible = init.value("macVideo", false);
    encoder.formatName = init.value("mobile", false) ? @"H264+VP8" : flexible ? @"desktop" : @"H264";
    auto decoder = [FormatDecoder new];
    decoder.formatName = encoder.formatName;
    // The factory snapshots supported formats before creating a connection.
    // Advertise a bounded desktop ceiling, not a fabricated current size.
    if (!init.value("mobile", false)) {
        encoder.levelID = @"34";
        decoder.levelID = @"34";
    }

    require(encoder.supportedCodecs.count && decoder.supportedCodecs.count);
    auto failures = std::make_shared<ad::media::CodecFailures>();
    if (flexible) {
        auto report = ^(NSString *name, NSInteger result, BOOL start) {
#ifdef AD_PATTERN_ONLY
          if (result < 0)
              std::cerr << "codec-error " << result << std::endl;
#endif
          const bool fatal = result == WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE ||
                             result == WEBRTC_VIDEO_CODEC_ENCODER_FAILURE ||
                             result == WEBRTC_VIDEO_CODEC_UNINITIALIZED ||
                             result == WEBRTC_VIDEO_CODEC_MEMORY;
          failures->observe(ad::macVideo::format(name), host, result, start, fatal);
        };
        if (host)
            encoder.status = report;
        else
            decoder.status = report;
    }
    auto factory = [[RTCPeerConnectionFactory alloc] initWithEncoderFactory:encoder decoderFactory:decoder];
    auto options = [RTCPeerConnectionFactoryOptions new];
    if (tls)
        options.ignoreLoopbackNetworkAdapter = NO;
    if (tls && relay) {
        options.ignoreWiFiNetworkAdapter = YES;
        options.ignoreEthernetNetworkAdapter = YES;
        options.ignoreVPNNetworkAdapter = YES;
        options.ignoreCellularNetworkAdapter = YES;
    }
#ifdef AD_PATTERN_ONLY
    if (init.at("loopback").get<bool>()) {
        options.ignoreLoopbackNetworkAdapter = NO;
        options.ignoreWiFiNetworkAdapter = YES;
        options.ignoreEthernetNetworkAdapter = YES;
        options.ignoreVPNNetworkAdapter = YES;
        options.ignoreCellularNetworkAdapter = YES;
    }
#else
    require(!init.at("loopback").get<bool>());
#endif
    [factory setOptions:options];
    auto cfg = [RTCConfiguration new];
    cfg.sdpSemantics = RTCSdpSemanticsUnifiedPlan;
    NSMutableArray *ice = [NSMutableArray new];
    for (const auto &entry : init.at("ice")) {
        [ice addObject:[[RTCIceServer alloc] initWithURLStrings:@[ ns(entry.at("url")) ]
                                                       username:ns(entry.at("username"))
                                                     credential:ns(entry.at("credential"))]];
    }
    cfg.iceServers = ice;
    if (relay)
        cfg.iceTransportPolicy = RTCIceTransportPolicyRelay;
    auto constraints = [[RTCMediaConstraints alloc] initWithMandatoryConstraints:nil optionalConstraints:nil];
    auto ep = [DesktopEndpoint new];
    ep->budgetRelay = init.value("budgetRelay", false);
    if (!host && init.value("requestedDisplays", 1u) == 1) {
        __weak DesktopEndpoint *target = ep;
        decoder.present = ^(RTCVideoFrame *frame, RTCVideoRotation rotation) {
          [target latest:frame rotation:rotation];
        };
    }
    bool inputProbe = false;
#ifdef AD_PATTERN_ONLY
    inputProbe = init.value("inputProbe", false);
#endif
    ep.host = host;
    auto pc = [factory peerConnectionWithConfiguration:cfg constraints:constraints delegate:ep];
    require(pc != nil);
    std::string mine, theirs;
    if (host) {
        theirs = remoteDescription(pc, true);
        mine = localDescription(pc, constraints, false, {true, relay});
    } else {
        ep.channel = [pc dataChannelForLabel:@"control" configuration:[RTCDataChannelConfiguration new]];
        ep.channel.delegate = ep;
        ep.keys = [pc dataChannelForLabel:@"input" configuration:[RTCDataChannelConfiguration new]];
        auto unordered = [RTCDataChannelConfiguration new];
        unordered.isOrdered = NO;
        unordered.maxRetransmits = 0;
        ep.pointer = [pc dataChannelForLabel:@"pointer" configuration:unordered];
        mine = localDescription(pc, constraints, true, {true, relay});
        theirs = remoteDescription(pc, false);
    }
    awaitChannel(ep, pc, relay);
    require(open(ep, pc) && !pc.receivers.count && !ep.video);
    auto [l, r] = selectedTypes(pc);
    require(ctl::ice::PathObservation::known(l) && ctl::ice::PathObservation::known(r));
    bool relayed = l == "relay" || r == "relay";
    require(!relay || relayed);
    if (flexible) {
        auto caps = ad::macVideo::capabilities(factory, host);
        init["videoCaps"] = caps.pack();
    }
#ifndef AD_PATTERN_ONLY
    if (host)
        init["hostDisplays"] = [LocalShare activeDisplayCount];
#endif
    ep->exchange.configure(init.value("autoClipboard", true), init.value("mobile", false), init.at("relay").get<bool>());
    auto proof =
        proveDesktop(init, [&](const std::string &frame) { send(ep, frame); }, [&] { return receive(ep); });
    if (host)
        require(proof.verified() && open(ep, pc));
    SessionActivity activity;
    emit({{"op", "verified"}, {"relay", relayed}});
    if (init.at("restartIce").get<bool>() || init.value("budgetRelay", false)) {
        require(!init.at("mobile").get<bool>() || init.value("budgetRelay", false));
        ep->restart = std::make_unique<MacIceRestart>(pc, constraints, host, relay,
                                                     init.at("displays").get<unsigned>(), mine, theirs,
                                                     host && useDisplayEstimate(init), relayed,
                                                     !init.at("peerMac").get<bool>(), init.value("budgetRelay", false),
                                                     init.value("mobile", false));
    }
    if (tls && ep->restart)
        ep->restart->setRelay(bridgeOrigin, bridgeCert, wireProxy);
#ifdef AD_PATTERN_ONLY
    if (init.value("routeProbe", false)) {
        require(ep->restart && !relay && !relayed && !init.value("mobile", true) &&
                (init.at("loopback").get<bool>() || (inputProbe && init.value("displayFixture", false))));
        ep->restart->testMigration();
    }
#endif
    const auto selectedCodec = init.at("selectedCodec").get<unsigned>();
    ctl::video::Recovery recovery(host, init.at("commonCodecs").get<unsigned>(), selectedCodec);
    ep->allowRecovery = host && bool(recovery.next()) && proof.pulseSupported();
    MacVideoMetrics metrics;
    MacCodecRecovery fallback(ep, pc, constraints, recovery, metrics, failures, mine, theirs);
    ctl::VideoProfile profile{init.at("maxHeight").get<unsigned>(), init.at("maxFps").get<unsigned>(),
                              init.at("qualityMode").get<unsigned>()};
    require(profile.valid());
    ep->adaptive = profile.mode != ctl::VideoProfile::fixed;
    ep->maxFps = profile.fps;
    ep->demand.start(profile.fps);
    ep->inbox.deadline = 52s;
    if (init.value("displays", 1u) > 1) {
        require(!profile.mode && profile.height == 1080 && profile.fps == 30);
        runDisplays(init, ep, pc, factory, encoder, constraints, proof, mine, theirs);
        [pc close];
        return;
    }
    if (host) {
        bool control = init.value("allowControl", false);
        unsigned width = profile.width(), height = profile.height;
#ifndef AD_PATTERN_ONLY
        BOOL denied = NO;
        NSArray<LocalShare *> *picked = [LocalShare selectDisplays:1
                                                              pump:^{ pump(); }
                                                  permissionDenied:&denied];
        if (!open(ep, pc)) {
            [pc close];
            return;
        }
        if (denied || !picked || !picked.count) {
            emit({{"op", "permission-denied"}, {"kind", "screen"}});
            [pc close];
            return;
        }
        LocalShareScope localShare(picked.firstObject);
        auto sharing = localShare.share;
        ad::input::MacSink sink;
        if ((control && !sink.configureDisplay(sharing.displayID)) || ![sharing validSelection]) {
            [sharing end];
            emit({{"op", "permission-denied"}, {"kind", "accessibility"}});
            [pc close];
            return;
        }
        auto size = sharing.displayBounds.size;
        auto scale = sharing.displayScale;
        require(size.width >= 2 && size.height >= 2 && scale > 0);
        auto extent = profile.fit(size.width * scale, size.height * scale);
        width = extent.first;
        height = extent.second;
#endif
        require(open(ep, pc) && proof.verified());
        releaseViewers(init);
        require(open(ep, pc));
        ep->verified = true;
        ep->exchange.pending.authorize();
        ep->requestedFps = profile.fps;
        const auto sourceWidth = width, sourceHeight = height;
        ctl::AdaptiveVideo adaptive(profile, sourceWidth, sourceHeight);
        adaptive.limitKbps(ctl::relayVideoKbps(init.value("budgetRelay", false)));
        ctl::QualitySample localLoad;
        auto target = adaptive.target();
        std::tie(width, height) = adaptive.extent(sourceWidth, sourceHeight);
        send(ep, proof.viewGrant(width, height, control));
        // All negotiated formats share the same authorized screen track.
        // The AV1 encoder selects desktop content independently of WebRTC's source adapter.
        auto source = [factory videoSourceForScreenCast:YES];
        [source adaptOutputFormatToWidth:width height:height fps:target.fps];
        auto capture = [[RTCVideoCapturer alloc] initWithDelegate:source];
        auto track = [factory videoTrackWithSource:source trackId:@"desktop"];
        auto tx = [RTCRtpTransceiverInit new];
        tx.direction = RTCRtpTransceiverDirectionSendOnly;
        tx.streamIds = @[ @"screen" ];
        auto outbound = [pc addTransceiverWithTrack:track init:tx];
        auto sender = outbound.sender;
        require(sender != nil);
        if (flexible)
            ad::macVideo::configure(factory, outbound, selectedCodec ? selectedCodec : ctl::video::avc);
        send(ep, localMedia(pc, constraints, true, mine, nullptr, selectedCodec));
        setRemoteMedia(pc, ep, false, theirs, nullptr, selectedCodec);
        auto configureVideo = [&](ctl::VideoTarget state) {
            auto params = sender.parameters;
            params.degradationPreference = @(RTCDegradationPreferenceMaintainFramerateAndResolution);
            require(params.encodings.count == 1);
            state.kbps = ctl::capVideoKbps(state.kbps, ctl::relayVideoKbps(init.value("budgetRelay", false)));
            for (RTCRtpEncodingParameters *layer in params.encodings) {
                layer.maxFramerate = @(state.fps);
                layer.numTemporalLayers = @1;
                layer.minBitrateBps = @(state.kbps ? 250000 : 2000000);
                layer.maxBitrateBps =
                    @(state.kbps
                          ? state.kbps * 1000
                          : (profile.height > 1080 ? (profile.fps > 30 ? 40000000 : 24000000) : 8000000));
            }
            sender.parameters = params;
        };
        configureVideo(target);
        require(open(ep, pc));
#ifdef AD_PATTERN_ONLY
        const bool textured = !init.at("loopback").get<bool>() || access("fixture-low-motion", F_OK) != 0;
        if (!textured)
            std::cerr << "media-pattern sparse" << std::endl;
        auto pattern = std::make_unique<ProbePattern>(width, height);
        pattern->textured = textured;
        ep->probe.authorized = inputProbe;
        int tick = 0;
        unsigned stillFrames = 0;
        auto next = Clock::now();
        auto previousFrame = next;
        unsigned fps = target.fps;
#else
        if (![sharing validSelection] || (control && !sink.ready())) {
            [sharing end];
            [pc close];
            return;
        }
        [sharing start:capture width:width height:height fps:target.fps];
        auto deadline = Clock::now() + 6s;
        while (!sharing.submitted && [sharing validSelection] && open(ep, pc) && Clock::now() < deadline)
            pump();
        if (!sharing.submitted || ![sharing validSelection]) {
            [sharing end];
            [pc close];
            return;
        }
#endif
#ifdef AD_PATTERN_ONLY
        fixture::CodecInputProbe codecInput;
        bool checkEpoch = false;
#endif
        ad::input::HostInput incoming(ep->incoming);
#ifdef AD_PATTERN_ONLY
        // Even in an authorized lab session the only sink is a fixed vector checker.
        if (inputProbe)
            incoming.start([&](const ad::input::Event &e, bool cleanup) {
                if (checkEpoch)
                    return codecInput.consume(e, cleanup);
                if (cleanup)
                    return true;
                auto frame = ad::input::encode(e);
                ep->probe.accept(frame.pointer, frame.bytes);
                return !ep->probe.invalid;
            });
#else
        if (control)
            incoming.start(std::ref(sink));
#endif
        emit({{"op", "active"}, {"control", control}, {"canPause", proof.pulseSupported()}});
        ep->pulse.start(proof.pulseSupported(), true, Clock::now());
        bool holding = false, pausedForHandoff = false;
        auto freezeMedia = [&](bool freeze) {
#ifndef AD_PATTERN_ONLY
            [sharing freeze:freeze];
#else
            (void)freeze;
            next = Clock::now();
#endif
        };
        auto refreshAt = Clock::time_point::max();
        unsigned priorRate = target.fps;
        while (viable(ep, pc)) {
            @autoreleasepool {
                consume(ep, pc);
                if (!pulseTick(ep, pc, holding, [&](bool hold) {
                        if (hold || ep->pauseForHandoff || fallback.pending())
                            incoming.stop();
                        else {
                            incoming.resume();
                            [encoder requestRefresh];
                            // An old burst in the transport can discard the first IDR.
                            refreshAt = Clock::now() + 650ms;
                        }
#ifdef AD_PATTERN_ONLY
                        next = Clock::now();
#else
                    sharing.suspended = hold || ep->pauseForHandoff || fallback.mediaPaused();
#endif
                    }))
                    break;
                serviceClipboard(ep);
                if (ep->pauseForHandoff != pausedForHandoff) {
                    pausedForHandoff = ep->pauseForHandoff;
                    ep->exchange.suspend(holding || pausedForHandoff || fallback.pending());
                    incoming.stop();
#ifndef AD_PATTERN_ONLY
                    sharing.suspended = holding || pausedForHandoff || fallback.mediaPaused();
#endif
                    if (!pausedForHandoff) {
                        std::lock_guard guard(ep->routeLock);
                        ep->pulse.rotateInput();
                        if (!holding && !fallback.pending())
                            incoming.resume();
                        [encoder requestRefresh];
#ifdef AD_PATTERN_ONLY
                        next = Clock::now();
#endif
                    }
                    emit({{"op", pausedForHandoff ? "handoff-paused" : "handoff-resumed"}});
                }
#ifndef AD_PATTERN_ONLY
                if (![sharing validSelection] || (control && !sink.ready()))
                    break;
#endif
                fallback.checkDeadline();
                if (!holding && !pausedForHandoff && open(ep, pc)) {
                    fallback.host(
                        factory, outbound,
                        [&] {
                            incoming.stop();
                            ep->exchange.suspend(true);
                            freezeMedia(true);
                            adaptive.suspend();
                            ep->feedback.reset();
                        },
                        [&] {
#ifndef AD_PATTERN_ONLY
                            require([sharing validSelection] && (!control || sink.ready()));
#endif
                            configureVideo(target);
                            [encoder requestRefresh];
                            freezeMedia(false);
                        },
                        [&] {
                            std::lock_guard guard(ep->routeLock);
                            incoming.resume();
                            ep->exchange.suspend(false);
                        });
                    if (fallback.mediaPaused()) {
                        pump();
                        continue;
                    }
                }
                if (auto meter = metrics.tick(pc, true, ep->pulse.rttMs(),
                                              holding || pausedForHandoff || fallback.pending()))
                    localLoad = *meter;
                if (holding || pausedForHandoff) {
                    adaptive.suspend();
                    ep->feedback.reset();
                    pump();
                    continue;
                }
                if (!open(ep, pc))
                    continue;
                if (fallback.pending())
                    ep->feedback.reset();
                if (ep->feedback) {
                    auto sample = *ep->feedback;
                    ep->feedback.reset();
                    auto now = Clock::now();
                    localLoad.busy =
                        (std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch())
                             .count() -
                         ep->interactionMs.load()) < 1500;
                    if (adaptive.update(now, sample, localLoad, ep->requestedFps)) {
                        target = adaptive.target();
                        auto [newWidth, newHeight] = adaptive.extent(sourceWidth, sourceHeight);
                        if (width != newWidth || height != newHeight) {
                            width = newWidth;
                            height = newHeight;
#ifdef AD_PATTERN_ONLY
                            pattern = std::make_unique<ProbePattern>(width, height);
                            pattern->textured = textured;
#endif
                        }
                        [source adaptOutputFormatToWidth:width height:height fps:target.fps];
                        configureVideo(target);
                        [encoder requestRefresh];
#ifdef AD_PATTERN_ONLY
                        emit({{"op", "quality-step"},
                              {"height", target.height},
                              {"fps", target.fps},
                              {"kbps", target.kbps}});
#endif
                    }
                }
                const auto currentRate = std::min(ep->requestedFps, target.fps);
                if (currentRate > priorRate || Clock::now() >= refreshAt) {
                    [encoder requestRefresh];
                    refreshAt = Clock::time_point::max();
                }
                priorRate = currentRate;
#ifdef AD_PATTERN_ONLY
                require(incoming.drain([&] { return open(ep, pc); }) && !ep->probe.invalid);
                if (ep->probe.ready()) {
                    checkEpoch = ep->allowRecovery && unlink("fixture-codec-input") == 0;
                    emit({{"op", "input-probe"}, {"commitParts", ep->probe.commitParts()}});
                }
                const auto at = Clock::now();
                if (fps != currentRate) {
                    fps = currentRate;
                    next = at;
                    emit({{"op", "host-rate"}, {"fps", fps}});
                }
                if (at >= next) {
                    // A late frame must not be followed by a burst of catch-up frames.
                    if (at - previousFrame > std::chrono::microseconds(3000000 / fps))
                        next = at;
                    previousFrame = at;
                    if (fallback.pending() && access("fixture-codec-static", F_OK) == 0) {
                        if (stillFrames++ == 0) {
                            require(pattern->feed(capture, tick++));
                            std::cerr << "codec-static-keyframe" << std::endl;
                        }
                    } else
                        require(pattern->feed(capture, tick++));
                    next += std::chrono::microseconds(1000000 / fps);
                }
                auto remaining = std::chrono::duration<double>(next - Clock::now()).count();
                pump(std::clamp(remaining, 0., .008));
#else
                [sharing updateRate:currentRate width:width height:height];
                if (![sharing validSelection] || (control && !sink.ready()))
                    break;
                require(
                    incoming.drain([&] { return open(ep, pc) && [sharing validSelection] && sink.ready(); }));
                pump();
#endif
            }
        }
        incoming.stop();
    } else {
        bool remoteInput = proof.verifyServer(receive(ep));
        const bool android = init.value("mobile", false);
        const auto keyTarget = ad::input::keyTarget(android, init.value("peerMac", false), proof.navigationAllowed(android),
                                                    proof.secureAttentionAllowed());
        require(!inputProbe || remoteInput);
        require(proof.verified() && open(ep, pc));
        ep->verified = true;
        setRemoteMedia(pc, ep, true, theirs, nullptr, selectedCodec);
        send(ep, localMedia(pc, constraints, false, mine, nullptr, selectedCodec));
        require(wait([&] { return ep.video != nil; }) && open(ep, pc));
        ep->allowRecovery = bool(recovery.next()) && proof.pulseSupported();
        if (ep->allowRecovery) {
            ep.videoRecovery = [pc dataChannelForLabel:@"video-recovery-v1"
                                         configuration:[RTCDataChannelConfiguration new]];
            ep.videoRecovery.delegate = ep;
        }
        auto w = viewerWindow(ep);
        ep->pulse.start(proof.pulseSupported(), false, Clock::now());
        auto until = Clock::now() + 10s;
        while ((!ep->frames || fallback.pending() || ep->pulse.suspended()) && open(ep, pc) && w.visible &&
               (Clock::now() < until || fallback.pending())) {
            @autoreleasepool {
                consume(ep, pc);
                // The very first encoder can fail before any decoded frame.
                // Keep the authenticated pulse alive even before “active”.
                require(ep->pulse.tick(Clock::now(), false, [&](const auto &msg) { send(ep, msg); }));
                if (!ep->pulse.suspended())
                    fallback.viewer(true);
                else
                    fallback.checkDeadline();
                pump();
            }
        }
        require(open(ep, pc) && w.visible && ep->frames > 0 && !fallback.pending() && !ep->pulse.suspended());
#ifdef AD_PATTERN_ONLY
        emit({{"op", "active"}, {"control", remoteInput}, {"videoDemand", proof.demandSupported()}});
        if (inputProbe) {
            require(wait([&] {
                return ep.keys.readyState == RTCDataChannelStateOpen &&
                       ep.pointer.readyState == RTCDataChannelStateOpen;
            }));
            fixture::InputProbe::send([&](auto packet) {
                auto channel = packet.pointer ? ep.pointer : ep.keys;
                auto value = ep->pulse.wrap(packet.bytes);
                require(!value.empty());
                auto payload = [NSData dataWithBytes:value.data() length:value.size()];
                require([channel sendData:[[RTCDataBuffer alloc] initWithData:payload isBinary:YES]]);
            }, keyTarget);
        }
#endif
#ifndef AD_PATTERN_ONLY
        [ep.viewport setDropFiles:[](const std::vector<std::string> &paths) {
            emit({{"op", "drop-files"}, {"paths", paths}});
        }];
        [ep.viewport setClipboardToggle:[ep](bool enabled) {
            ep->exchange.action({{"op", "clipboard-auto"}, {"enabled", enabled}});
        }
                                initial:init.value("autoClipboard", true)];
        [ep.viewport setFilePaste:[] {
            if (![NSPasteboard.generalPasteboard.types containsObject:NSPasteboardTypeFileURL])
                return false;
            emit({{"op", "paste-request"}});
            return true;
        }];
        if (remoteInput) {
            require(wait([&] {
                return ep.keys.readyState == RTCDataChannelStateOpen &&
                       ep.pointer.readyState == RTCDataChannelStateOpen;
            }));
            auto keys = ep.keys, pointer = ep.pointer;
            auto pulse = &ep->pulse;
            [ep.viewport enableControl:[keys, pointer, pulse](const ad::input::Frame &packet) {
                auto channel = packet.pointer ? pointer : keys;
                if (channel.readyState != RTCDataChannelStateOpen)
                    return false;
                if (channel.bufferedAmount > 65536)
                    return packet.pointer;
                auto value = pulse->wrap(packet.bytes);
                if (value.empty())
                    return true;
                auto payload = [NSData dataWithBytes:value.data() length:value.size()];
                return bool([channel sendData:[[RTCDataBuffer alloc] initWithData:payload isBinary:YES]]);
            }
                                target:keyTarget];
            [NSApp activateIgnoringOtherApps:YES];
            [w makeKeyAndOrderFront:nil];
            [ep.viewport gainedFocus:nil];
        }
        emit({{"op", "active"}, {"control", remoteInput}, {"videoDemand", proof.demandSupported()}});
#endif
        ep->exchange.pending.authorize();
        ep.clip = [pc dataChannelForLabel:@"exchange-v1" configuration:[RTCDataChannelConfiguration new]];
        ep.clip.delegate = ep;
#ifdef AD_PATTERN_ONLY
        fixture::CodecInputProbe codecInput;
        unsigned previous = 0;
        auto reportTime = Clock::now();
#else
        bool focused = false;
#endif
        bool holding = false;
        auto lastIteration = Clock::now();
        while (viable(ep, pc) && ep.viewport.remoteHealthy && (w.visible || w.miniaturized)) {
            @autoreleasepool {
                auto now = Clock::now();
                if (now - lastIteration >= 3s)
                    NSLog(
                        @"AnkiDesk viewer loop delayed %lld ms",
                        (long long)std::chrono::duration_cast<std::chrono::milliseconds>(now - lastIteration)
                            .count());
                lastIteration = now;
                consume(ep, pc);
                if (!pulseTick(ep, pc, holding, [&](bool hold) {
                        [ep.viewport setSuspended:hold || ep->codecSwitching];
                        if (!hold) {
                            std::lock_guard lock(ep->renderLock);
                            ep->recoveryPath = true;
                        }
                    }))
                    break;
                serviceClipboard(ep);
                pump();
                fallback.checkDeadline();
                if (!holding && open(ep, pc))
                    fallback.viewer(false);
                if (fallback.pending())
                    continue;
                auto sample = metrics.tick(pc, false, ep->pulse.rttMs(), holding);
                if (holding)
                    continue;
#ifdef AD_PATTERN_ONLY
                if (inputProbe && ep->allowRecovery)
                    codecInput.tick(ep->pulse, recovery.revision(), [&](const std::string &bytes) {
                        require(!bytes.empty() && ep.keys.readyState == RTCDataChannelStateOpen);
                        auto data = [NSData dataWithBytes:bytes.data() length:bytes.size()];
                        require([ep.keys sendData:[[RTCDataBuffer alloc] initWithData:data isBinary:YES]]);
                    });
                const bool key = !ep->backgroundFixture;
                unsigned n = ep->changes.load();
                if (n >= previous + 15 || (n != previous && Clock::now() - reportTime >= 1s)) {
                    Json counters;
                    {
                        // All fixture counters must describe the same submitted
                        // frame, not a mixture of two render callbacks.
                        std::lock_guard lock(ep->renderLock);
                        reportTime = Clock::now();
                        n = ep->changes.load();
                        counters = {{"op", "frame"},
                                    {"count", n},
                                    {"full", ep->fullFrames.load()},
                                    {"draws", ep->draws.load()},
                                    {"unique", ep->stampChanges.load()},
                                    {"valid", ep->stamped.load()},
                                    {"uhd", ep->marked4k.load()},
                                    {"micros", std::chrono::duration_cast<std::chrono::microseconds>(
                                                   reportTime.time_since_epoch())
                                                   .count()}};
                    }
                    emit(counters);
                    previous = n;
                }
#else
                ep->minimized = w.miniaturized;
                const bool key = w.keyWindow && !ep->minimized;
                if (key && !focused)
                    emit({{"op", "focused"}});
                focused = key;
#endif
                if (open(ep, pc) && sample && ep->adaptive && proof.demandSupported()) {
#ifdef AD_PATTERN_ONLY
                    if (ep->pressureFixture)
                        sample->lossPermille = 90;
#endif
                    ep->demand.report(key, ep->minimized, *sample, Clock::now(),
                                      [&](const auto &msg) { send(ep, msg); });
                }
#ifndef AD_PATTERN_ONLY
                if (sample) {
                    const int rtt = ep->pulse.rttMs();
                    NSString *summary = [NSString stringWithFormat:@"%dp %.0ffps", std::max(0, ep->lastHeight),
                                                                   sample->fps10 / 10.0];
                    if (rtt >= 0)
                        summary = [summary stringByAppendingFormat:@" · %dms", rtt];
                    [ep.viewport updateToolbarMetrics:summary];
                }
#endif
                if (open(ep, pc))
                    ep->demand.update(proof.demandSupported(), key, ep->minimized, Clock::now(),
                                      [&](const auto &msg) { send(ep, msg); });
            }
        }
        NSLog(@"AnkiDesk viewer end: pulseExpired=%d channel=%ld connection=%ld inputOK=%d visible=%d "
              @"endpointFailed=%d",
              int(ep->pulse.expired()), long(ep.channel.readyState), long(pc.connectionState),
              int(ep.viewport.remoteHealthy), int(w.visible || w.miniaturized), int(ep->failed.load()));
        ep->verified = false;
        [ep.viewport disconnect];
        [ep.video removeRenderer:ep];
        [w close];
    }
    [pc close];
}
int main(int argc, char **argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--worker-info") {
#ifdef AD_PATTERN_ONLY
        puts("lab-pattern-only");
#else
        puts("direct-capture-unattended");
#endif
        return 0;
    }
    @autoreleasepool {
        if (argc != 1 || sodium_init() < 0 || !RTCInitializeSSL())
            return 64;
        signal(SIGPIPE, SIG_IGN);
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [NSApp finishLaunching];
        int status = 0;
        @autoreleasepool {
            try {
                auto init = command(Clock::now() + 10s);
                run(init);
            } catch (const std::exception &) {
                status = 3;
            }
            // The agent can retire the socket while we are closing the peer.
            // Never retry a failed status write with a second write to the
            // same dead socket: that exception escaped main and aborted.
            if (agentAlive()) {
                if (status)
                    std::cerr << "desktop session failed" << std::endl;
                try {
                    emit({{"op", status ? "failed" : "stopped"}});
                } catch (const std::exception &) {
                    status = 4;
                }
            }
        }
        RTCCleanupSSL();
        return status;
    }
}
