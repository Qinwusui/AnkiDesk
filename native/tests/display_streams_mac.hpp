#pragma once
#include "../media/display_sender_mac.hpp"
#include <vector>
// Test-only peer pair: no user session, no screen/input APIs and no production
// signaling. Exchange the data-only SDP first, then pin both fingerprints.
// Inspect the actual encoder, not only whether a render callback was detached.
static uint64_t encoded(RTCPeerConnection *pc, RTCRtpSender *sender) {
    auto done = dispatch_semaphore_create(0);
    __block uint64_t total = 0;
    __block bool observed = false;
    [pc statisticsForSender:sender
          completionHandler:^(RTCStatisticsReport *report) {
            for (RTCStatistics *entry in report.statistics.allValues)
                if ([entry.type isEqual:@"outbound-rtp"] && [entry.values[@"kind"] isEqual:@"video"] &&
                    [entry.values[@"framesEncoded"] isKindOfClass:NSNumber.class]) {
                    observed = true;
                    total += [(NSNumber *)entry.values[@"framesEncoded"] unsignedLongLongValue];
                }
            dispatch_semaphore_signal(done);
          }];
    ad::auth::require(!dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC)));
    // A detached sender may not publish per-sender stats. Don't mistake
    // absent telemetry for a measured zero; mark it explicitly instead.
    return observed ? total : UINT64_MAX;
}
static int displayStreams(unsigned count) {
    using namespace ad::auth;
    auto encoder = [FormatEncoder new];
    encoder.formatName = @"H264";
    auto decoder = [FormatDecoder new];
    decoder.formatName = @"H264";
    auto factory = [[RTCPeerConnectionFactory alloc] initWithEncoderFactory:encoder decoderFactory:decoder];
    auto options = [RTCPeerConnectionFactoryOptions new];
    options.ignoreLoopbackNetworkAdapter = NO;
    options.ignoreWiFiNetworkAdapter = options.ignoreVPNNetworkAdapter =
        options.ignoreCellularNetworkAdapter = options.ignoreEthernetNetworkAdapter = YES;
    [factory setOptions:options];
    auto config = [RTCConfiguration new];
    config.iceServers = @[];
    config.sdpSemantics = RTCSdpSemanticsUnifiedPlan;
    auto constraints = [[RTCMediaConstraints alloc] initWithMandatoryConstraints:nil optionalConstraints:nil];
    auto a = [Receiver new], b = [Receiver new];
    b.tracks = [NSMutableDictionary new];
    auto host = [factory peerConnectionWithConfiguration:config constraints:constraints delegate:a];
    auto viewer = [factory peerConnectionWithConfiguration:config constraints:constraints delegate:b];
    b.channel = [viewer dataChannelForLabel:@"ankidesk.lab" configuration:[RTCDataChannelConfiguration new]];
    b.channel.delegate = b;
    int stage = 1;
    try {
        require(negotiate(viewer, host, constraints, true) && negotiate(host, viewer, constraints, false));
        require(waitFor([&] {
            return a.channel && a.channel.readyState == RTCDataChannelStateOpen &&
                   b.channel.readyState == RTCDataChannelStateOpen;
        }));
        require(check(a.channel, b) && check(b.channel, a));
        auto hostFP = dataFingerprint(host.localDescription.sdp.UTF8String);
        auto viewFP = dataFingerprint(viewer.localDescription.sdp.UTF8String);
        require(hostFP != viewFP && !host.receivers.count && !viewer.receivers.count);
        auto hostChannel = a.channel, viewChannel = b.channel;
        stage = 2;
        ad::control::DisplayTracks layout(count);
        std::vector<std::unique_ptr<DisplaySender>> senders;
        for (unsigned i = 0; i < count; i++)
            senders.push_back(std::make_unique<DisplaySender>(factory, host, layout, i, 1920, 1080));
        require(
            negotiate(host, viewer, constraints, true, [&](const auto &sdp) { layout.offer(sdp, hostFP); }));
        stage = 3;
        require(negotiate(viewer, host, constraints, false,
                          [&](const auto &sdp) { layout.answer(sdp, viewFP); }));
        require(layout.ready() && waitFor([&] {
                    @synchronized(b) {
                        return b.tracks.count == count;
                    }
                }));
        stage = 4;
        NSMutableArray<Receiver *> *sinks = [NSMutableArray new];
        NSMutableArray<RTCVideoTrack *> *videos = [NSMutableArray new];
        std::vector<std::unique_ptr<ProbePattern>> patterns(count);
        for (unsigned i = 0; i < count; i++) {
            auto track = displayReceiver(viewer, layout, i);
            require(![videos containsObject:track]);
            [videos addObject:track];
            auto sink = [Receiver new];
            sink->display = i;
            [sinks addObject:sink];
        }
        unsigned previous = 0, serial = 0;
        for (unsigned mask : {1u, (1u << count) - 1, 2u, 1u, (1u << count) - 1, 0u}) {
            ++stage;
            for (unsigned i = 0; i < count; i++) {
                bool enabled = mask & (1u << i);
                if (!enabled && patterns[i]) {
                    [videos[i] removeRenderer:sinks[i]];
                    patterns[i].reset();
                }
                senders[i]->setActive(factory, enabled);
                if (enabled && !patterns[i]) {
                    patterns[i] = std::make_unique<ProbePattern>();
                    patterns[i]->textured = true;
                    patterns[i]->display = int(i);
                    [videos[i] addRenderer:sinks[i]];
                }
                require(bool(senders[i]->capturer()) == enabled);
            }
            auto before = now();
            std::array<int, 3> start{};
            std::array<uint64_t, 3> sent{};
            auto sample = now();
            const int steps = mask ? 120 : 60;
            for (int n = 0; n < steps; n++) {
                @autoreleasepool {
                    if (n == 30) {
                        for (unsigned i = 0; i < count; i++) {
                            sent[i] = encoded(host, senders[i]->transport());
                            start[i] = sinks[i]->changed.load();
                        }
                        sample = now();
                    }
                    for (unsigned i = 0; i < count; i++)
                        if (patterns[i])
                            require(patterns[i]->feed(senders[i]->capturer(), int(serial + i * 3)));
                    ++serial;
                    pump(before + (n + 1) / 30.0);
                }
            }
            double elapsed = now() - sample;
            bool valid = true;
            printf("mask=%u previous=%u seconds=%.3f", mask, previous, elapsed);
            for (unsigned i = 0; i < count; i++) {
                int delta = sinks[i]->changed.load() - start[i];
                auto total = encoded(host, senders[i]->transport());
                bool measured = total != UINT64_MAX && sent[i] != UINT64_MAX;
                auto sentFrames = measured ? int64_t(total) - int64_t(sent[i]) : -1;
                printf(" display%u=%d/%.2f encoded=%lld wrong=%d", i + 1, delta, delta / elapsed,
                       (long long)sentFrames, sinks[i]->wrongSize.load() + sinks[i]->wrongDisplay.load());
                if (sinks[i]->wrongSize || sinks[i]->wrongDisplay ||
                    ((mask & (1u << i)) ? (delta < 30 || sentFrames < 30)
                                        : (delta != 0 || (measured && sentFrames != 0))))
                    valid = false;
            }
            puts("");
            fflush(stdout);
            require(valid && a.channel == hostChannel && b.channel == viewChannel && check(a.channel, b) &&
                    check(b.channel, a));
            previous = mask;
        }
        [host close];
        [viewer close];
        puts("PASS same-peer H.264 synthetic display tracks, detach, switch and reopen; no OS input or "
             "capture");
        return 0;
    } catch (const std::exception &) {
        fprintf(stderr, "display stream failure stage %d\n", stage);
        [host close];
        [viewer close];
        return 10 + stage;
    }
}
