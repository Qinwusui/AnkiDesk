#pragma once
#include <set>
#include "stitched_display.hpp"
// Multi-display is deliberately separate from the one-track path. This code
// runs after the Agent has verified CPace, before any media grant or capture.
// One Agent lease, one peer connection, one ordered control channel and a
// single input authority for the device, regardless of the number of windows.
namespace displays {
constexpr unsigned limit = 3;
struct Sources {
    ctl::DisplayLayout layout;
    std::array<unsigned, limit> width{}, height{}, counts{};
#ifdef AD_PATTERN_ONLY
    std::array<std::unique_ptr<ProbePattern>, limit> patterns;
    std::array<unsigned, limit> sequence{};
#else
    NSMutableArray<LocalShare *> *selected = [NSMutableArray new];
    std::array<ad::input::MacSink, limit> sinks;
    ~Sources() {
        for (LocalShare *source in selected)
            [source end];
    }
#endif
    bool approve(DesktopEndpoint *ep, RTCPeerConnection *pc, unsigned count, bool control, const Json &init) {
#ifdef AD_PATTERN_ONLY
        require(init.value("loopback", false) || init.contains("labTurnCA") ||
                (init.value("displayFixture", false) && init.value("inputProbe", false) && control));
        for (unsigned i = 0; i < count; i++) {
            width[i] = 1920;
            height[i] = 1080;
            layout.push_back({i * 1920, 0, 1920, 1080});
        }
#else
        BOOL denied = NO;
        NSArray<LocalShare *> *list = [LocalShare selectDisplays:count
                                                            pump:^{ pump(); }
                                                permissionDenied:&denied];
        if (!open(ep, pc))
            return false;
        if (denied || !list || list.count < count) {
            emit({{"op", "permission-denied"}, {"kind", "screen"}});
            return false;
        }
        CGFloat left = CGFLOAT_MAX, top = CGFLOAT_MAX;
        for (unsigned i = 0; i < count; i++) {
            auto share = list[i];
            [selected addObject:share];
            auto bounds = share.displayBounds;
            require(!CGRectIsEmpty(bounds) && !CGRectIsInfinite(bounds));
            left = std::min(left, bounds.origin.x);
            top = std::min(top, bounds.origin.y);
        }
        for (unsigned i = 0; i < count; i++) {
            auto share = selected[i];
            auto rect = share.displayBounds;
            require([share validSelection] && rect.origin.x >= left && rect.origin.y >= top &&
                    rect.origin.x - left < 65536 && rect.origin.y - top < 65536 &&
                    rect.size.width >= 16 && rect.size.height >= 16 && rect.size.width <= 16384 &&
                    rect.size.height <= 16384);
            layout.push_back({unsigned(rect.origin.x - left), unsigned(rect.origin.y - top),
                              unsigned(rect.size.width), unsigned(rect.size.height)});
            auto scale = share.displayScale;
            std::tie(width[i], height[i]) =
                ctl::VideoProfile{}.fit(rect.size.width * scale, rect.size.height * scale);
            if (control) {
                if (!sinks[i].configureDisplay(share.displayID)) {
                    emit({{"op", "permission-denied"}, {"kind", "accessibility"}});
                    return false;
                }
                if (i)
                    sinks[i].sharePressedWith(sinks[0]);
            }
        }
#endif
        ctl::validateLayout(layout, count);
        return true;
    }
    bool permitted(bool control) const {
#ifndef AD_PATTERN_ONLY
        for (unsigned i = 0; i < layout.size(); i++)
            if (![selected[i] validSelection] || (control && !sinks[i].ready()))
                return false;
#endif
        return true;
    }
    void change(unsigned i, bool active, DisplaySender &sender, RTCPeerConnectionFactory *factory) {
        if (!active) {
#ifdef AD_PATTERN_ONLY
            patterns[i].reset();
#else
            [selected[i] releaseStream];
#endif
            sender.setActive(factory, false);
            return;
        }
        sender.setActive(factory, true);
#ifdef AD_PATTERN_ONLY
        patterns[i] = std::make_unique<ProbePattern>();
        patterns[i]->display = int(i);
        patterns[i]->textured = true;
#else
        auto share = selected[i];
        require([share validSelection] && !share.stream);
        share.suspended = NO;
        [share start:sender.capturer() width:width[i] height:height[i] fps:30];
#endif
    }
};
static void report(DesktopEndpoint *ep, const std::array<unsigned, limit> &counts) {
#ifdef AD_PATTERN_ONLY
    const auto &state = *ep->subscription;
    Json values = Json::array();
    for (unsigned i = 0; i < ep->multiCount; i++)
        values.push_back(counts[i]);
    Json rates = Json::array();
    for (unsigned i = 0; i < ep->multiCount; ++i)
        rates.push_back(state.mask() & (1u << i) ? ep->displayRates->target(i).fps : 0);
    emit({{"op", "test-displays"},
          {"mask", state.mask()},
          {"serial", state.revision()},
          {"counts", values},
          {"rates", rates}});
#endif
}
static void host(Json &init, DesktopEndpoint *ep, RTCPeerConnection *pc, RTCPeerConnectionFactory *factory,
                 FormatEncoder *encoder, RTCMediaConstraints *constraints, ctl::Grant &proof,
                 const std::string &mine, const std::string &theirs) {
    auto &state = *ep->subscription;
    const unsigned count = ep->multiCount;
    const bool control = init.value("allowControl", false);
    require(proof.verified() && proof.pulseSupported());
    Sources sources;
    if (!sources.approve(ep, pc, count, control, init))
        return;
    require(open(ep, pc) && sources.permitted(control));
    releaseViewers(init);
    require(open(ep, pc) && sources.permitted(control));
    ep->verified = true;
    ep->exchange.pending.authorize();
    const auto policy = init.at("displayPolicy").get<unsigned>();
    ep->displayRates = std::make_unique<ctl::DisplayRates>(policy, ctl::relayVideoKbps(init.value("budgetRelay", false), count));
    auto &rates = *ep->displayRates;
    DisplayStats stats;
    std::array<unsigned, limit> priorRates{};
    std::array<MacVideoMetrics, limit> meters;
    ctl::DisplayTracks tracks(count);
    std::vector<std::unique_ptr<DisplaySender>> senders;
    for (unsigned i = 0; i < count; i++)
        senders.push_back(
            std::make_unique<DisplaySender>(factory, pc, tracks, i, sources.width[i], sources.height[i],
                                            ctl::relayVideoKbps(init.value("budgetRelay", false), count)));
    if (init.value("macVideo", false))
        for (RTCRtpTransceiver *tx in pc.transceivers)
            ad::macVideo::configure(factory, tx, ctl::video::avc);
    send(ep, proof.viewGrant(sources.width[0], sources.height[0], control, sources.layout));
    send(ep, localMedia(pc, constraints, true, mine, &tracks, 0, useDisplayEstimate(init)));
    setRemoteMedia(pc, ep, false, theirs, &tracks);
    require(tracks.ready() && open(ep, pc) && sources.permitted(control));
    ep->pulse.start(true, true, Clock::now());
    unsigned target = 0;
    ad::input::HostInput input(ep->incoming);
    bool started = false, active = false, holding = false, handoff = false;
    auto gate = [&](bool enable) {
        std::lock_guard guard(ep->routeLock);
        ep->routeMask = enable && control ? state.mask() : 0;
        ep->routeRevision = state.revision();
        ep->displayInput.clear();
    };
    auto pause = [&] {
        gate(false);
        input.stop();
        rates.pause();
        stats.reset();
        for (auto &m : meters)
            m = {};
    };
#ifdef AD_PATTERN_ONLY
    ep->probe.authorized = control && init.value("inputProbe", false);
    unsigned lastProbe = 0;
#endif
    auto play = [&] {
        if (!control)
            return;
        if (started)
            input.resume();
        else {
            input.start([&](const ad::input::Event &event, bool cleanup) {
#ifdef AD_PATTERN_ONLY
                if (cleanup)
                    return true;
                if (state.revision()) {
                    auto text = std::get_if<ad::input::Text>(&event);
                    require(text && text->content == "screen-check" && lastProbe != state.revision() &&
                            target == std::countr_zero(state.mask()));
                    lastProbe = state.revision();
                    emit({{"op", "test-screen-input"}, {"serial", state.revision()}, {"target", target}});
                    return true;
                }
                auto frame = ad::input::encode(event);
                ep->probe.accept(frame.pointer, frame.bytes);
                return !ep->probe.invalid;
#else
                return sources.sinks[target](event, cleanup);
#endif
            });
            started = true;
        }
        gate(true);
    };
    auto apply = [&](unsigned before, unsigned mask) {
        // Revoke old slots before activating any replacement. Even a failed
        // activation must never result in two captures for an exclusive switch.
        for (unsigned i = 0; i < count; i++)
            if (!(mask & (1u << i)) && (!before || (before & (1u << i))))
                sources.change(i, false, *senders[i], factory);
        for (unsigned i = 0; i < count; i++)
            if ((mask & ~before) & (1u << i))
                sources.change(i, true, *senders[i], factory);
    };
    apply(0, 1);
    auto sample = Clock::now(), deadline = sample + 9s;
    bool switching = false;
    auto lastSwitch = Clock::time_point{};
    while (viable(ep, pc) && sources.permitted(control)) {
        @autoreleasepool {
            consume(ep, pc);
            if (!pulseTick(ep, pc, holding, [&](bool hold) {
                    pause();
                    if (!hold && !handoff && active && !state.waiting()) {
                        play();
                        [encoder requestRefresh];
                    }
                }))
                break;
            if (active)
                serviceClipboard(ep);
            if (handoff != ep->pauseForHandoff) {
                handoff = ep->pauseForHandoff;
                pause();
                ep->exchange.suspend(holding || handoff);
                if (!handoff) {
                    ep->pulse.rotateInput();
                    if (!holding && !state.waiting())
                        play();
                    [encoder requestRefresh];
                }
#ifndef AD_PATTERN_ONLY
                for (LocalShare *share in sources.selected)
                    [share freeze:holding || handoff];
#endif
                emit({{"op", handoff ? "handoff-paused" : "handoff-resumed"}});
            }
#ifndef AD_PATTERN_ONLY
            for (LocalShare *share in sources.selected)
                if (share.suspended != (holding || handoff))
                    [share freeze:holding || handoff];
#endif
            if (holding || handoff) {
                if (switching || !active)
                    deadline = Clock::now() + 9s;
                pump();
                continue;
            }
            require(open(ep, pc));
            if (active && state.waiting() && !switching) {
                pause();
                if (Clock::now() - lastSwitch < 150ms) {
                    pump();
                    continue;
                }
                rates.reset(state.requested());
                apply(state.mask(), state.requested());
                [encoder requestRefresh];
                switching = true;
                lastSwitch = Clock::now();
                deadline = lastSwitch + 9s;
            }
            auto mask = switching ? state.requested() : state.mask();
            bool ready = true;
            for (unsigned i = 0; i < count; ++i)
                if (mask & (1u << i)) {
                    auto &sender = *senders[i];
                    if (active && !switching) {
                        if (auto sample = meters[i].tick(pc, true, ep->pulse.rttMs(), false, false,
                                                         sender.transport(), nil, &stats, i)) {
                            rates.load(i, *sample);
                        }
                    }
                    auto target = rates.target(i);
                    auto [w, h] = rates.extent(i, sources.width[i], sources.height[i]);
                    if (priorRates[i] == 1 && target.fps > 1)
                        [encoder requestRefresh];
                    priorRates[i] = target.fps;
                    sender.configure(w, h, target.kbps);
#ifdef AD_PATTERN_ONLY
                    auto &pattern = sources.patterns[i];
                    require(bool(pattern));
                    if (pattern->width != int(w) || pattern->height != int(h)) {
                        pattern = std::make_unique<ProbePattern>(w, h);
                        pattern->display = int(i);
                        pattern->textured = true;
                    }
                    if (rates.due(i, Clock::now())) {
                        require(pattern->feed(sender.capturer(), int(sources.sequence[i])));
                        sources.sequence[i] = (sources.sequence[i] + 1) % 1000000;
                        ++sources.counts[i];
                    }
                    ready = ready && sources.counts[i] > 0;
#else
                    auto source = sources.selected[i];
                    [source updateRate:target.fps width:w height:h];
                    ready = ready && source.submitted;
#endif
                }
            if (!sources.permitted(control))
                break;
            if ((!active || switching) && !ready) {
                require(Clock::now() < deadline);
                pump();
                continue;
            }
            if (!active) {
                active = true;
                play();
                emit({{"op", "active"}, {"control", control}, {"canPause", true}});
            } else if (switching) {
                auto ack = state.acknowledge();
                switching = false;
                play();
                send(ep, ack);
            }
            if (active && !state.waiting())
                stats.publish(state, count, 0, ep->pulse.rttMs());
            if (control && !state.waiting()) {
                for (unsigned step = 0; step < 32; step++) {
                    RoutedInput packet;
                    {
                        std::lock_guard guard(ep->routeLock);
                        if (ep->displayInput.empty())
                            break;
                        packet = std::move(ep->displayInput.front());
                        ep->displayInput.pop_front();
                    }
                    // One Pressed state for the device. A move to another
                    // authorized surface must not synthesize a button release.
                    target = packet.slot;
                    ep->incoming.push(packet.pointer, packet.payload);
                    require(input.drain([&] { return open(ep, pc) && sources.permitted(true); }));
                }
            }
#ifdef AD_PATTERN_ONLY
            require(!ep->probe.invalid);
            if (ep->probe.ready())
                emit({{"op", "input-probe"}});
            if (Clock::now() >= sample && !state.waiting()) {
                report(ep, sources.counts);
                sample = Clock::now() + 500ms;
            }
#endif
            pump(.003);
        }
    }
    pause();
}
} // namespace displays

// Only a sample that arrives on the negotiated receiver makes that window
// eligible for input. Reopening creates a new surface and a fresh F8 gate.
@interface DisplayRenderer : NSObject <RTCVideoRenderer> {
  @public
    std::atomic_uint frames;
    std::atomic_bool failed, paused;
    std::atomic_int lastWidth, lastHeight, lastRotation;
    unsigned index;
#ifdef AD_PATTERN_ONLY
    bool dynamicSize;
    int last;
    std::atomic_uint changed;
#endif
}
@property(atomic, strong) RTCMTLNSVideoView *surface;
@property(atomic, strong) ADViewport *area;
@end
@implementation DisplayRenderer
- (void)setSize:(CGSize)size {
    // Use the actual frame and its orientation, including on a reattached track.
}
- (void)renderFrame:(RTCVideoFrame *)frame {
    @autoreleasepool {
        if (!frame || paused || failed)
            return;
        if (frame.width < 2 || frame.height < 2 || frame.width > 1920 || frame.height > 1080) {
            failed = true;
            return;
        }
        // A renderer attached to an already flowing track may miss the
        // original size notification. Never route input using a guessed 16:9.
        auto size = ad::display::orientedSize({double(frame.width), double(frame.height)}, int(frame.rotation));
        if (size.x != lastWidth || size.y != lastHeight || lastRotation != frame.rotation) {
            bool changedMapping = lastRotation != frame.rotation ||
                                  ad::display::remapped({double(lastWidth), double(lastHeight)}, size);
            lastWidth = int(size.x);
            lastHeight = int(size.y);
            lastRotation = int(frame.rotation);
            auto target = self.surface;
            auto extent = CGSizeMake(size.x, size.y);
            [self.area enqueueVideoSize:extent remapped:changedMapping forSurface:target];
            [target setSize:extent];
        }
#ifdef AD_PATTERN_ONLY
        // A per-screen identity plus a complementary 12-bit source sequence
        // rejects a repeated decode, wrong slot or unreadable synthetic frame.
        if (!((frame.width == 1920 && frame.height == 1080) ||
              (dynamicSize && frame.width == 1280 && frame.height == 720))) {
            failed = true;
            return;
        }
        auto inspect = [&](const uint8_t *row) {
            if (!row || std::abs(int(row[592]) - int(40 + 72 * index)) > 20 || row[96] < 180 || row[128] > 72)
                return -1;
            unsigned value = 0, inverse = 0;
            for (unsigned bit = 0; bit < 12; bit++) {
                value |= unsigned(row[168 + bit * 32] > 128) << bit;
                inverse |= unsigned(row[184 + bit * 32] > 128) << bit;
            }
            return ((value ^ inverse) == 4095) ? int(value) : -1;
        };
        int marker = -1;
        if ([frame.buffer isKindOfClass:[RTCCVPixelBuffer class]]) {
            auto raw = ((RTCCVPixelBuffer *)frame.buffer).pixelBuffer;
            if (raw && CVPixelBufferGetPlaneCount(raw) == 2 && CVPixelBufferGetHeightOfPlane(raw, 0) >= 80 &&
                CVPixelBufferGetBytesPerRowOfPlane(raw, 0) >= 640 &&
                CVPixelBufferLockBaseAddress(raw, kCVPixelBufferLock_ReadOnly) == kCVReturnSuccess) {
                auto plane = static_cast<const uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(raw, 0));
                if (plane)
                    marker = inspect(plane + 32 * CVPixelBufferGetBytesPerRowOfPlane(raw, 0));
                CVPixelBufferUnlockBaseAddress(raw, kCVPixelBufferLock_ReadOnly);
            }
        } else {
            auto buf = [frame.buffer toI420];
            if (buf && buf.strideY >= 640)
                marker = inspect(buf.dataY + 32 * buf.strideY);
        }
        if (marker < 0) {
            failed = true;
            return;
        }
        if (marker != last)
            ++changed;
        last = marker;
#endif
        [self.surface renderFrame:frame];
        ++frames;
    }
}
@end
namespace displays {
static bool sendInput(DesktopEndpoint *ep, unsigned slot, const ad::input::Frame &packet) {
    auto &state = *ep->subscription;
    if (!ep->verified || state.waiting() || !(state.mask() & (1u << slot)) || ep->pulse.suspended())
        return true;
    auto channel = packet.pointer ? ep.pointer : ep.keys;
    if (channel.readyState != RTCDataChannelStateOpen)
        return false;
    if (channel.bufferedAmount > 65536)
        return packet.pointer;
    auto value = ep->pulse.wrap(ctl::DisplaySession::inputHeader(state.revision(), slot) + packet.bytes);
    if (value.empty())
        return true;
    auto payload = [NSData dataWithBytes:value.data() length:value.size()];
    return [channel sendData:[[RTCDataBuffer alloc] initWithData:payload isBinary:YES]];
}
struct ScreenWindow {
    RTCVideoTrack *track = nil;
    NSWindow *window = nil;
    DisplayRenderer *renderer = nil;
    bool enabled = false;
    bool ownsWindow = true, detached = false, awaitingFrame = false;
    Clock::time_point minimizedAt{}, restoreUntil{};
    bool ready() const { return !detached && !awaitingFrame && renderer && renderer->frames.load(); }
    // Detach only the selected receiver's renderer. Keep the NSWindow and
    // action routing alive, but require an actual new frame before rearming.
    void detach() {
        require(!detached && window && renderer);
        renderer->paused = true;
        [track removeRenderer:renderer];
        renderer.surface = nil;
        detached = true;
        awaitingFrame = true;
    }
    void attach(RTCMTLNSVideoView *surface) {
        require(detached && surface && !renderer.surface);
        renderer.surface = surface;
        renderer->frames = 0;
        renderer->lastWidth = 0;
        renderer->lastHeight = 0;
        detached = false;
        restoreUntil = Clock::now() + 10s;
        [track addRenderer:renderer];
    }
    bool visible() const { return window && (window.visible || window.miniaturized); }
    void close() {
        if (!window)
            return;
        if (renderer)
            renderer->paused = true;
        if (ownsWindow)
            [renderer.area disconnect];
        if (renderer && !detached)
            [track removeRenderer:renderer];
        renderer.area = nil;
        renderer.surface = nil;
        if (ownsWindow)
            [window close];
        window = nil;
        ownsWindow = true;
        minimizedAt = {};
        detached = awaitingFrame = false;
        renderer = nil;
        enabled = false;
    }
    ~ScreenWindow() { close(); }
    void joined(ScreenWindow &first, unsigned index, bool adaptive) {
        require(first.window && track && !window);
        ownsWindow = false;
        window = first.window;
        renderer = [DisplayRenderer new];
        renderer->index = index;
        renderer.surface = [[RTCMTLNSVideoView alloc] initWithFrame:window.contentView.bounds];
        require(renderer.surface != nil);
        renderer.area = first.renderer.area;
#ifdef AD_PATTERN_ONLY
        renderer->dynamicSize = adaptive;
#endif
        [track addRenderer:renderer];
    }
    void show(DesktopEndpoint *ep, unsigned index, unsigned count, bool adaptive) {
        require(track && !window && [RTCMTLNSVideoView isMetalAvailable]);
        window =
            [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 880, 495)
                                        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                  NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable
                                          backing:NSBackingStoreBuffered
                                            defer:NO];
        require(window != nil);
        window.releasedWhenClosed = NO;
        window.title = [NSString stringWithFormat:@"AnkiDesk · 屏幕 %u", index + 1];
        window.minSize = NSMakeSize(510, 240);
        renderer = [DisplayRenderer new];
        renderer->index = index;
        renderer.surface = [[RTCMTLNSVideoView alloc] initWithFrame:window.contentView.bounds];
        require(renderer.surface != nil);
        renderer.area = [[ADViewport alloc] initWithFrame:window.contentView.bounds video:renderer.surface];
        require(renderer.area != nil);
        window.contentView = renderer.area;
        [window makeFirstResponder:renderer.area];
#ifndef AD_PATTERN_ONLY
        [renderer.area enableLocalDisplays];
        [renderer.area displayMenu:count
                             index:index
                            choose:[ep](unsigned mask) {
                                if (!ep->subscription->waiting() && !ep->pulse.suspended())
                                    ep->displayRequest = mask;
                            }];
        [renderer.area setDropFiles:[](const std::vector<std::string> &paths) {
            emit({{"op", "drop-files"}, {"paths", paths}});
        }];
        [renderer.area setClipboardToggle:[ep](bool enabled) {
            ep->exchange.action({{"op", "clipboard-auto"}, {"enabled", enabled}});
        }
                                    initial:YES];
        [renderer.area setFilePaste:[] {
            if (![NSPasteboard.generalPasteboard.types containsObject:NSPasteboardTypeFileURL])
                return false;
            emit({{"op", "paste-request"}});
            return true;
        }];
#endif
        [window center];
        auto origin = window.frame.origin;
        [window setFrameOrigin:NSMakePoint(origin.x + index * 35, origin.y - index * 34)];
#ifdef AD_PATTERN_ONLY
        renderer->dynamicSize = adaptive;
        [window orderFront:nil];
#else
        [window makeKeyAndOrderFront:nil];
#endif
        [track addRenderer:renderer];
    }
    void allow(DesktopEndpoint *ep, unsigned slot, bool control, ad::input::KeyTarget target,
               std::shared_ptr<ad::display::StitchedDisplay> mosaic) {
        if (!control || enabled || !renderer || !renderer->frames.load() || renderer->paused || !ownsWindow)
            return;
#ifndef AD_PATTERN_ONLY
        [renderer.area enableControl:[ep, slot, mosaic](const ad::input::Frame &packet) {
            if (mosaic)
                return mosaic->route(packet, [ep](unsigned target, const auto &local) {
                    return sendInput(ep, target, local);
                });
            return sendInput(ep, slot, packet);
        }
                              target:target];
#endif
        enabled = true;
    }
};
static void viewer(Json &init, DesktopEndpoint *ep, RTCPeerConnection *pc, RTCMediaConstraints *constraints,
                   ctl::Grant &proof, const std::string &mine, const std::string &theirs) {
    auto &state = *ep->subscription;
    const unsigned count = ep->multiCount;
    const bool control = proof.verifyServer(receive(ep), count);
    require(proof.verified() && proof.displays().size() == count && proof.pulseSupported() && open(ep, pc));
    ep->verified = true;
    ctl::DisplayTracks tracks(count);
    setRemoteMedia(pc, ep, true, theirs, &tracks);
    send(ep, localMedia(pc, constraints, false, mine, &tracks));
    require(tracks.ready() && wait([&] { return ep->receivedTracks == count; }) && open(ep, pc));
    std::array<ScreenWindow, limit> windows;
    std::array<MacVideoMetrics, limit> meters;
    ctl::DisplayDemand requests;
#if defined(AD_PATTERN_ONLY) && defined(AD_TEST_ORIGIN)
    // Only a private synthetic Mac receiver can replay the cold bandwidth
    // estimate. Do not modify payload, measured FPS, loss, jitter or latency.
    const bool coldBudget = count == 3 && !access("fixture-only", F_OK) &&
                            !access("profile/fixture-cold-budget", F_OK);
    std::array<unsigned, limit> reports{};
#endif
    DisplayStats stats;
    const auto policy = init.at("displayPolicy").get<unsigned>();
    NSMutableArray<RTCRtpReceiver *> *receivers = [NSMutableArray new];
    for (unsigned i = 0; i < count; ++i) {
        auto receiver = displayTransport(pc, tracks, i);
        [receivers addObject:receiver];
        windows[i].track = (RTCVideoTrack *)receiver.track;
    }
    std::shared_ptr<ad::display::StitchedDisplay> mosaic;
    bool joinRequested = false;
    auto apply = [&](unsigned mask) {
        ep.viewport = nil;
        if (bool(mosaic) != joinRequested) {
            for (auto &pane : windows)
                pane.close();
            mosaic.reset();
            if (joinRequested) {
                require(mask == (1u << count) - 1);
                mosaic = std::make_shared<ad::display::StitchedDisplay>(proof.displays());
            }
        }
        for (unsigned i = 0; i < count; i++)
            if (!(mask & (1u << i)))
                windows[i].close();
        for (unsigned i = 0; i < count; i++)
            if (mask & (1u << i)) {
                if (!windows[i].window) {
                    if (mosaic && i)
                        windows[i].joined(windows[0], i, policy > 1);
                    else
                        windows[i].show(ep, i, count, policy > 1);
                }
                if (!ep.viewport)
                    ep.viewport = windows[i].renderer.area;
            }
        if (mosaic) {
            auto size = mosaic->size();
            NSMutableArray *surfaces = [NSMutableArray new];
            NSMutableArray *frames = [NSMutableArray new];
            for (unsigned i = 0; i < count; i++) {
                [surfaces addObject:windows[i].renderer.surface];
                auto r = mosaic->area(i, {0, 0, 1, 1});
                [frames addObject:[NSValue valueWithRect:NSMakeRect(r.x, r.y, r.w, r.h)]];
            }
            [ep.viewport stitch:surfaces frames:frames extent:CGSizeMake(size.x, size.y)];
        }
    };
    apply(1);
    auto deadline = Clock::now() + 10s;
    while (!windows[0].renderer->frames && open(ep, pc) && windows[0].visible() && Clock::now() < deadline)
        pump();
    require(open(ep, pc) && windows[0].visible() && windows[0].renderer->frames &&
            !windows[0].renderer->failed);
    if (control)
        require(wait([&] {
            return ep.keys.readyState == RTCDataChannelStateOpen &&
                   ep.pointer.readyState == RTCDataChannelStateOpen;
        }));
    ep->pulse.start(true, false, Clock::now());
    emit({{"op", "active"}, {"control", control}, {"videoDemand", true}});
    ep->exchange.pending.authorize();
    ep.clip = [pc dataChannelForLabel:@"exchange-v1" configuration:[RTCDataChannelConfiguration new]];
    ep.clip.delegate = ep;
#ifdef AD_PATTERN_ONLY
    if (init.value("inputProbe", false)) {
        require(control);
        fixture::InputProbe::send([&](auto packet) { require(sendInput(ep, 0, packet)); });
    }
#endif
    // Restore a presentation preference only on an explicitly requested and
    // freshly approved multi-display session. Single-screen always starts on
    // the first approved (preferably primary) screen, never a stale index.
    auto remembered = init.value("displayMode", 0u);
    if (remembered == 1)
        ep->displayRequest = (1u << count) - 1;
    if (remembered == 2)
        ep->displayRequest = ad::display::joinScreens;
    auto suspend = [&](bool paused) {
        requests.clear();
        stats.reset();
        for (auto &m : meters)
            m = {};
        for (auto &pane : windows)
            if (pane.window) {
                [pane.renderer.area setSuspended:paused || pane.awaitingFrame];
                pane.renderer->paused = paused || pane.detached || pane.window.miniaturized;
            }
    };
    bool holding = false, focused = false;
    unsigned recorded = 0;
#ifdef AD_PATTERN_ONLY
    auto sample = Clock::now();
    std::array<unsigned, limit> totals{}, last{};
#endif
    while (viable(ep, pc)) {
        @autoreleasepool {
            bool pending = state.waiting();
            consume(ep, pc);
            if (!pulseTick(ep, pc, holding, [&](bool hold) { suspend(hold || state.waiting()); }))
                break;
            if (ep->resetDisplays) {
                suspend(holding || state.waiting());
                ep->resetDisplays = false;
            }
            if (pending && !state.waiting()) {
                apply(state.mask());
                suspend(holding);
#ifdef AD_PATTERN_ONLY
                if (control && init.value("inputProbe", false)) {
                    // All three travel on the same reliable ordered channel.
                    // A stale revision or an inactive target reaching the
                    // fixed checker fails the session before the valid sample.
                    unsigned target = std::countr_zero(state.mask());
                    auto probe = [&](unsigned revision, unsigned slot, const char *text) {
                        auto bytes = ep->pulse.wrap(ctl::DisplaySession::inputHeader(revision, slot) +
                                                    ad::input::encode(ad::input::Text{text}).bytes);
                        require(!bytes.empty() &&
                                [ep.keys sendData:[[RTCDataBuffer alloc]
                                                      initWithData:[NSData dataWithBytes:bytes.data()
                                                                                  length:bytes.size()]
                                                          isBinary:YES]]);
                    };
                    probe(state.revision() - 1, target, "stale");
                    for (unsigned i = 0; i < count; i++)
                        if (!(state.mask() & (1u << i)))
                            probe(state.revision(), i, "hidden");
                    probe(state.revision(), target, "screen-check");
                }
#endif
                deadline = Clock::now() + 10s;
            }
            serviceClipboard(ep);
            pump(.004);
            unsigned visible = 0, hidden = 0;
            bool key = false, allMini = true;
            for (unsigned i = 0; i < count; i++) {
                auto &pane = windows[i];
                if (!pane.window) {
#ifdef AD_PATTERN_ONLY
                    last[i] = 0;
#endif
                    continue;
                }
                require(!pane.renderer->failed && pane.renderer.area.remoteHealthy);
                if (!pane.visible())
                    continue;
                visible |= 1u << i;
                if (pane.window.keyWindow) {
                    key = true;
                    ep.viewport = pane.renderer.area;
                }
                bool mini = pane.window.miniaturized;
#ifdef AD_PATTERN_ONLY
                mini |= bool(ep->displayHidden & (1u << (mosaic ? 0 : i)));
#endif
                if (!mini)
                    allMini = false;
                else
                    hidden |= 1u << i;
                if (pane.ownsWindow && !holding && !state.waiting()) {
                    const auto end = mosaic ? count : i + 1;
                    if (mini) {
                        if (pane.minimizedAt == Clock::time_point{})
                            pane.minimizedAt = Clock::now();
                        if (!pane.detached && Clock::now() - pane.minimizedAt >= 5s) {
                            for (unsigned j = i; j < end; ++j)
                                windows[j].detach();
                            [pane.renderer.area releaseSurfaces];
                        }
                    } else {
                        pane.minimizedAt = {};
                        if (pane.detached) {
                            NSMutableArray *surfaces = [NSMutableArray new];
                            for (unsigned j = i; j < end; ++j) {
                                auto display =
                                    [[RTCMTLNSVideoView alloc] initWithFrame:pane.window.contentView.bounds];
                                require(display != nil);
                                [surfaces addObject:display];
                            }
                            require([pane.renderer.area restoreSurfaces:surfaces]);
                            for (unsigned j = i; j < end; ++j)
                                windows[j].attach(surfaces[j - i]);
                        }
                        if (pane.awaitingFrame) {
                            bool fresh = true;
                            for (unsigned j = i; j < end; ++j)
                                fresh = fresh && windows[j].renderer->frames.load();
                            if (fresh) {
                                for (unsigned j = i; j < end; ++j)
                                    windows[j].awaitingFrame = false;
                                [pane.renderer.area setSuspended:NO];
                            } else
                                require(Clock::now() < pane.restoreUntil);
                        }
                    }
                }
                pane.renderer->paused = holding || state.waiting() || mini || pane.detached;
                if (!holding && !state.waiting()) {
                    require(pane.renderer->frames || pane.awaitingFrame || mini || Clock::now() < deadline);
                    if (!mosaic && pane.ready())
                        pane.allow(ep, i, control, ad::input::keyTarget(false, init.value("peerMac", false), false, proof.secureAttentionAllowed()), {});
                }
#ifdef AD_PATTERN_ONLY
                auto now = pane.renderer->changed.load();
                if (now >= last[i])
                    totals[i] += now - last[i];
                last[i] = now;
#endif
            }
#ifdef AD_PATTERN_ONLY
            // Exercise native close notifications, not an equivalent mask set
            // by the fixture. Only the window list can remove subscriptions.
            if (ep->displayRequest && !state.waiting() &&
                (*ep->displayRequest == 0 || *ep->displayRequest == 512)) {
                bool all = *ep->displayRequest == 0;
                ep->displayRequest.reset();
                for (unsigned i = 0; i < count; i++)
                    if (windows[i].visible()) {
                        [windows[i].window performClose:nil];
                        if (!all)
                            break;
                    }
                continue;
            }
#endif
            if (!visible)
                break;
            if (!holding && !state.waiting() && visible == state.mask()) {
                bool ready = true;
                for (unsigned i = 0; i < count; i++)
                    if (visible & (1u << i))
                        ready = ready && windows[i].ready();
                if (ready && mosaic)
                    windows[0].allow(ep, 0, control, ad::input::keyTarget(false, init.value("peerMac", false), false, proof.secureAttentionAllowed()), mosaic);
                if (ready && recorded != state.revision()) {
                    recorded = state.revision();
                    unsigned mode = mosaic ? 2 : std::popcount(visible) > 1 ? 1 : 0;
                    emit({{"op", "display-mode"}, {"mode", mode}});
                }
            }
            if (holding) {
                if (state.waiting())
                    deadline = Clock::now() + 12s;
                continue;
            }
            if (state.waiting()) {
                require(Clock::now() < deadline);
                continue;
            }
            auto request = ep->displayRequest;
            ep->displayRequest.reset();
            joinRequested = request ? (*request == ad::display::joinScreens) : bool(mosaic);
            auto next = joinRequested ? ((1u << count) - 1) : request.value_or(visible);
            if (next != state.mask() || joinRequested != bool(mosaic)) {
                suspend(true);
                for (auto &pane : windows)
                    if (pane.ownsWindow && pane.window)
                        pane.window.title = @"AnkiDesk · 正在切换屏幕";
                send(ep, state.request(next));
                deadline = Clock::now() + 12s;
                continue;
            }
#ifdef AD_PATTERN_ONLY
            key = !ep->backgroundFixture;
            if (Clock::now() >= sample) {
                unsigned windowCount = 0;
                for (auto &pane : windows)
                    if (pane.ownsWindow && pane.visible())
                        ++windowCount;
                require(windowCount == (mosaic ? 1u : unsigned(std::popcount(visible))));
                Json sizes = Json::array();
                for (unsigned i = 0; i < count; i++)
                    sizes.push_back(windows[i].ready() ? windows[i].renderer->lastHeight.load() : 0);
                emit({{"op", "test-displays"},
                      {"sizes", sizes},
                      {"mask", state.mask()},
                      {"serial", state.revision()},
                      {"counts", std::vector<unsigned>(totals.begin(), totals.begin() + count)},
                      {"micros",
                       std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch())
                           .count()},
                      {"windows", windowCount},
                      {"joined", bool(mosaic)}});
                sample = Clock::now() + 500ms;
            }
#else
            if (key && !focused)
                emit({{"op", "focused"}});
            focused = key;
#endif
            auto post = [&](const auto &v) { send(ep, v); };
            if (!policy)
                ep->demand.update(true, key, allMini, Clock::now(), post);
            else
                for (unsigned i = 0; i < count; i++)
                    if (visible & (1u << i)) {
                        bool mini = hidden & (1u << i);
                        auto sample = meters[i].tick(pc, false, ep->pulse.rttMs(), mini, false, nil,
                                                     receivers[i], &stats, i);
                        if (policy == 1)
                            sample.reset();
#ifdef AD_PATTERN_ONLY
#ifdef AD_TEST_ORIGIN
                        if (coldBudget && sample && state.revision() == 1 && state.mask() == 7 &&
                            !ep->pressureFixture && !mini && reports[i] < 5) {
                            sample->availableKbps = 8400;
                            ++reports[i];
                        }
#endif
                        if (sample && ep->pressureFixture && ep->displayPressure == i)
                            sample->lossPermille = 90;
#endif
                        requests.update(state, i, ep->demand.rate(key, mini), sample, Clock::now(), post);
                    }
            if (policy)
                stats.publish(state, count, hidden, ep->pulse.rttMs());
        }
    }
    ep->verified = false;
    ep.viewport = nil;
    for (auto &pane : windows)
        pane.close();
}
} // namespace displays
static void runDisplays(Json &init, DesktopEndpoint *ep, RTCPeerConnection *pc,
                        RTCPeerConnectionFactory *factory, FormatEncoder *encoder,
                        RTCMediaConstraints *constraints, ctl::Grant &proof, const std::string &mine,
                        const std::string &theirs) {
    unsigned count = init.at("displays").get<unsigned>();
    ep->subscription = std::make_unique<ctl::DisplaySession>(ep.host, count);
    ep->multiCount = count;
    if (ep.host)
        displays::host(init, ep, pc, factory, encoder, constraints, proof, mine, theirs);
    else
        displays::viewer(init, ep, pc, constraints, proof, mine, theirs);
}
