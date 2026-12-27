#pragma once
// Two isolated mixed-stack loopback pairs. Only the synthetic WebRTC source
// produces pixels. Return the depacketized Annex B to a separate receiver via
// the Windows transport code and verify its decoded per-display identity.
#include "../media/ice_restart_dc.hpp"
#include "../media/display_offer_mac.hpp"
#include <mutex>
#include <deque>
#include <iostream>
namespace cross {
using ad::auth::require;
namespace m = ad::media;
namespace c = ad::control;
struct NativePeer {
    int pc = -1;
    std::atomic_int dc{-1};
    std::atomic_bool failed = false;
    struct Slot {
        std::atomic_int track{-1};
        std::mutex lock;
        std::deque<std::vector<uint8_t>> queue;
        std::atomic_bool invalid{false};
        void pop(auto consume) {
            std::vector<uint8_t> packet;
            {
                std::lock_guard guard(lock);
                if (queue.empty())
                    return;
                packet = std::move(queue.front());
                queue.pop_front();
            }
            consume(packet);
        }
    };
    std::array<Slot, 3> slots;
    c::DisplayTracks layout;
    NativePeer(unsigned count) : layout(count) {
        rtcConfiguration config{};
        config.disableAutoNegotiation = true;
        config.forceMediaTransport = true;
        config.bindAddress = "127.0.0.1";
        pc = rtcCreatePeerConnection(&config);
        require(pc >= 0);
        rtcSetUserPointer(pc, this);
        require(rtcSetDataChannelCallback(
                    pc, [](int, int id, void *ctx) { static_cast<NativePeer *>(ctx)->dc = id; }) >= 0);
        require(rtcSetTrackCallback(pc, [](int, int id, void *ctx) {
                    auto &peer = *static_cast<NativePeer *>(ctx);
                    try {
                        auto &slot = peer.slots.at(m::offeredSlot(id, peer.layout));
                        require(slot.track < 0);
                        rtcSetUserPointer(id, &slot);
                        require(rtcSetH264Depacketizer(id, RTC_NAL_SEPARATOR_LONG_START_SEQUENCE) >= 0 &&
                                rtcChainRtcpReceivingSession(id) >= 0 &&
                                rtcSetFrameCallback(
                                    id, [](int, const char *p, int n, const rtcFrameInfo *, void *ctx) {
                                        auto &s = *static_cast<Slot *>(ctx);
                                        if (!n)
                                            return;
                                        std::lock_guard guard(s.lock);
                                        if (!p || n < 0 || n > 4194304 || s.queue.size() >= 64) {
                                            s.invalid = true;
                                            return;
                                        }
                                        s.queue.emplace_back(p, p + n);
                                    }) >= 0);
                        slot.track = id;
                    } catch (...) {
                        peer.failed = true;
                    }
                }) >= 0);
    }
    std::string local(bool offer) {
        require(rtcSetLocalDescription(pc, offer ? "offer" : "answer") >= 0);
        char buf[16385]{};
        require(waitFor([&] {
            return rtcGetLocalDescription(pc, buf, sizeof(buf)) > 0 &&
                   std::string_view(buf).find("a=candidate:") != std::string_view::npos;
        }));
        return buf;
    }
    void set(const std::string &sdp, bool offer) {
        require(rtcSetRemoteDescription(pc, sdp.c_str(), offer ? "offer" : "answer") >= 0);
    }
    void close() {
        for (auto &s : slots)
            if (s.track >= 0)
                rtcDeleteTrack(s.track);
        if (dc >= 0)
            rtcDeleteDataChannel(dc);
        if (pc >= 0)
            rtcDeletePeerConnection(pc);
    }
};
static std::string local(RTCPeerConnection *pc, RTCMediaConstraints *constraints, bool offer,
                         bool estimate = false) {
    auto stage = std::make_shared<std::atomic_int>(0);
    auto created = ^(RTCSessionDescription *desc, NSError *error) {
      if (error || !desc) {
          *stage = -1;
          return;
      }
      if (estimate)
          desc = displayEstimateOffer(desc);
      [pc setLocalDescription:desc
            completionHandler:^(NSError *e) {
              *stage = e ? -1 : 1;
            }];
    };
    if (offer)
        [pc offerForConstraints:constraints completionHandler:created];
    else
        [pc answerForConstraints:constraints completionHandler:created];
    require(waitFor([&] { return *stage != 0; }) && *stage == 1);
    require(waitFor([&] { return pc.iceGatheringState == RTCIceGatheringStateComplete; }));
    return pc.localDescription.sdp.UTF8String;
}
static void set(RTCPeerConnection *pc, const std::string &sdp, bool offer) {
    auto stage = std::make_shared<std::atomic_int>(0);
    auto desc = [[RTCSessionDescription alloc] initWithType:offer ? RTCSdpTypeOffer : RTCSdpTypeAnswer
                                                        sdp:[NSString stringWithUTF8String:sdp.c_str()]];
    [pc setRemoteDescription:desc
           completionHandler:^(NSError *e) {
             *stage = e ? -1 : 1;
           }];
    require(waitFor([&] { return *stage != 0; }) && *stage == 1);
}
static int run(unsigned count, bool estimate) {
    auto encoder = [FormatEncoder new];
    encoder.formatName = @"H264";
    encoder.levelID = @"34";
    auto decoder = [FormatDecoder new];
    decoder.formatName = @"H264";
    decoder.levelID = @"34";
    auto factory = [[RTCPeerConnectionFactory alloc] initWithEncoderFactory:encoder decoderFactory:decoder];
    auto options = [RTCPeerConnectionFactoryOptions new];
    options.ignoreLoopbackNetworkAdapter = NO;
    options.ignoreWiFiNetworkAdapter = options.ignoreEthernetNetworkAdapter =
        options.ignoreVPNNetworkAdapter = options.ignoreCellularNetworkAdapter = YES;
    [factory setOptions:options];
    auto cfg = [RTCConfiguration new];
    cfg.iceServers = @[];
    cfg.sdpSemantics = RTCSdpSemanticsUnifiedPlan;
    auto constraints = [[RTCMediaConstraints alloc] initWithMandatoryConstraints:nil optionalConstraints:nil];
    auto a = [Receiver new], b = [Receiver new];
    b.tracks = [NSMutableDictionary new];
    auto macHost = [factory peerConnectionWithConfiguration:cfg constraints:constraints delegate:a];
    auto macView = [factory peerConnectionWithConfiguration:cfg constraints:constraints delegate:b];
    NativePeer dcHost(count), dcView(count);
    m::DisplayTrackSet outbound;
    int stage = 1;
    try {
        dcView.dc = rtcCreateDataChannel(dcView.pc, "ankidesk.lab");
        b.channel =
            [macView dataChannelForLabel:@"ankidesk.lab" configuration:[RTCDataChannelConfiguration new]];
        b.channel.delegate = b;
        auto data = dcView.local(true);
        set(macHost, data, true);
        auto answer = local(macHost, constraints, false);
        dcView.set(answer, false);
        auto fp1 = ad::auth::dataFingerprint(data), fp2 = ad::auth::dataFingerprint(answer);
        stage = 2;
        data = local(macView, constraints, true);
        dcHost.set(data, true);
        answer = dcHost.local(false);
        set(macView, answer, false);
        auto fp3 = ad::auth::dataFingerprint(data), fp4 = ad::auth::dataFingerprint(answer);
        require(waitFor([&] {
            return dcHost.dc >= 0 && rtcIsOpen(dcHost.dc) && rtcIsOpen(dcView.dc) && a.channel &&
                   a.channel.readyState == RTCDataChannelStateOpen &&
                   b.channel.readyState == RTCDataChannelStateOpen;
        }));
        uint8_t sample[32]{};
        randombytes_buf(sample, sizeof(sample));
        require(rtcSendMessage(dcView.dc, reinterpret_cast<char *>(sample), sizeof(sample)) >= 0);
        require(rtcSendMessage(dcHost.dc, reinterpret_cast<char *>(sample), sizeof(sample)) >= 0);
        require(waitFor([&] { return a.received.length == 32 && b.received.length == 32; }));
        require([a.channel sendData:[[RTCDataBuffer alloc] initWithData:a.received isBinary:YES]]);
        require([b.channel sendData:[[RTCDataBuffer alloc] initWithData:b.received isBinary:YES]]);
        pump(now() + .3);
        for (auto *peer : {&dcView, &dcHost}) {
            char response[32]{};
            bool received = false;
            require(waitFor([&] {
                int n = sizeof(response);
                if (!received && rtcReceiveMessage(peer->dc, response, &n) >= 0) {
                    require(n == 32 && !memcmp(response, sample, 32));
                    received = true;
                }
                return received;
            }));
        }
        stage = 3;
        c::DisplayTracks send(count), receive(count);
        std::vector<std::unique_ptr<DisplaySender>> senders;
        for (unsigned i = 0; i < count; ++i)
            senders.push_back(std::make_unique<DisplaySender>(factory, macHost, send, i, 1920, 1080));
        auto offer = local(macHost, constraints, true, estimate);
        send.offer(offer, fp2);
        dcView.layout.offer(offer, fp2);
        bool vp8 = false;
        auto checkFeedback = [&](const std::string &description) {
            require((description.find(" transport-cc") == description.npos) == estimate);
            require((description.find("transport-wide-cc") == description.npos) == estimate);
        };
        checkFeedback(offer);
        auto filtered = m::receiveVideo(offer, vp8, estimate, count);
        checkFeedback(filtered);
        require(m::offersDisplayEstimate(filtered, count));
        stage = 4;
        dcView.set(filtered, true);
        require(waitFor([&] {
            for (unsigned i = 0; i < count; i++)
                if (dcView.slots[i].track < 0)
                    return false;
            return true;
        }));
        stage = 5;
        answer = m::localDisplayAnswer(m::localSDP(dcView.pc, false), dcView.layout);
        dcView.layout.answer(answer, fp1);
        send.answer(answer, fp1);
        set(macHost, answer, false);
        require(m::offersDisplayEstimate(answer, count));
        checkFeedback(answer);
        m::DcIceRestart viewPath(dcView.pc, false, count, estimate, false, answer, offer);
        stage = 6;
        outbound.create(dcHost.pc, dcHost.layout);
        offer = m::localSDP(dcHost.pc, true);
        dcHost.layout.offer(offer, fp4);
        receive.offer(offer, fp4);
        set(macView, offer, true);
        stage = 7;
        answer = local(macView, constraints, false);
        receive.answer(answer, fp3);
        dcHost.layout.answer(answer, fp3);
        m::checkDisplayAnswer(answer, count);
        dcHost.set(answer, false);
        m::DcIceRestart hostPath(dcHost.pc, true, count, false, false, offer, answer);
        stage = 8;
        require(waitFor([&] {
            for (unsigned i = 0; i < count; i++)
                if (!rtcIsOpen(outbound.senders[i].id))
                    return false;
            return true;
        }));
        NSMutableArray<RTCVideoTrack *> *tracks = [NSMutableArray new];
        NSMutableArray<Receiver *> *sinks = [NSMutableArray new];
        std::vector<std::unique_ptr<ProbePattern>> patterns;
        std::array<unsigned, 3> sent{};
        for (unsigned i = 0; i < count; i++) {
            auto track = displayReceiver(macView, receive, i);
            auto sink = [Receiver new];
            sink->display = i;
            [tracks addObject:track];
            [sinks addObject:sink];
            [track addRenderer:sink];
            patterns.push_back(std::make_unique<ProbePattern>());
            patterns[i]->textured = true;
            patterns[i]->display = int(i);
            senders[i]->setActive(factory, i == 0);
        }
        auto start = now();
        std::array<int, 3> before{};
        auto renew = [] { return std::pair{0, 0}; };
        auto address = [](NativePeer &peer) {
            char result[4096]{};
            require(rtcGetLocalAddress(peer.pc, result, sizeof(result)) > 0);
            return std::string(result);
        };
        auto exchange = [&](NativePeer &peer, Receiver *mac, c::Pulse &pulse, m::DcIceRestart &path) {
            // Prove a fresh round trip on the original SCTP stream (not a
            // promise that ICE completion alone restores the video stream).
            std::string expected;
            mac.received = nil;
            require(pulse.tick(steady_clock::now(), false, [&](const auto &request) {
                expected = request;
                require(rtcSendMessage(peer.dc, request.data(), int(request.size())) >= 0);
            }));
            require(waitFor([&] { return mac.received != nil; }));
            require(expected.size() == mac.received.length &&
                    !memcmp(expected.data(), mac.received.bytes, expected.size()));
            auto nonce = ad::wire::single(c::body(expected, 11), 2, 1).bytes;
            auto response = ad::wire::data(11, ad::wire::data(1, nonce) + ad::wire::number(2, 1));
            auto bytes = [NSData dataWithBytes:response.data() length:response.size()];
            require([mac.channel sendData:[[RTCDataBuffer alloc] initWithData:bytes isBinary:YES]]);
            char buf[512]{};
            int length = 0;
            require(waitFor([&] {
                if (length > 0)
                    return true;
                length = sizeof(buf);
                if (rtcReceiveMessage(peer.dc, buf, &length) < 0)
                    length = 0;
                return length > 0;
            }));
            require(length > 0 && std::string_view(buf, length) == response);
            pulse.read(c::body(response, 11), steady_clock::now(), [](auto) { require(false); }, [] {});
            require(!pulse.suspended() && !path.confirm());
        };
        auto gather = [&](m::DcIceRestart &path, c::Pulse &pulse) {
            std::string value;
            require(waitFor([&] {
                if (value.empty())
                    path.tick(pulse, true, [&](const std::string &sdp) { value = sdp; });
                return !value.empty();
            }));
            return value;
        };
        stage = 9;
        for (unsigned tick = 0; tick < 285; tick++) {
            if (tick == 135) {
                stage = 11;
                for (unsigned i = 0; i < count; ++i) {
                    before[i] = sinks[i]->changed;
                    require(before[i] > 30);
                }
                auto pause = now();
                auto oldView = address(dcView), oldHost = address(dcHost);
                c::Pulse sender, viewer;
                for (auto *pulse : {&sender, &viewer}) {
                    pulse->start(true, pulse == &sender, steady_clock::now());
                    require(pulse->tick(steady_clock::now(), true, [](auto) { require(false); }));
                }
                [macHost restartIce];
                stage = 12;
                auto newOffer = local(macHost, constraints, true, estimate);
                checkFeedback(newOffer);
                viewPath.command(viewer, newOffer, renew);
                stage = 13;
                auto newAnswer = gather(viewPath, viewer);
                checkFeedback(newAnswer);
                require(m::offersDisplayEstimate(newAnswer, count));
                set(macHost, newAnswer, false);
                stage = 14;
                hostPath.command(sender, {}, renew);
                auto otherOffer = gather(hostPath, sender);
                stage = 15;
                set(macView, otherOffer, true);
                auto otherAnswer = local(macView, constraints, false);
                stage = 16;
                hostPath.command(sender, otherAnswer, renew);
                stage = 17;
                require(waitFor([&] {
                    char value[4096]{};
                    return rtcGetLocalAddress(dcHost.pc, value, sizeof(value)) > 0 &&
                           rtcGetLocalAddress(dcView.pc, value, sizeof(value)) > 0;
                }));
                require(oldView != address(dcView) && oldHost != address(dcHost));
                stage = 18;
                exchange(dcView, a, viewer, viewPath);
                exchange(dcHost, b, sender, hostPath);
                [encoder requestRefresh];
                for (unsigned i = 0; i < count; ++i)
                    require(rtcRequestKeyframe(dcView.slots[i].track) >= 0);
                start += now() - pause;
                stage = 9;
            }
            @autoreleasepool {
                for (unsigned i = 0; i < count; i++) {
                    if (tick < i * 30)
                        continue;
                    if (i && tick == i * 30)
                        senders[i]->setActive(factory, true);
                    require(patterns[i]->feed(senders[i]->capturer(), int(tick)));
                    auto &slot = dcView.slots[i];
                    require(!slot.invalid && !dcView.failed && !dcHost.failed);
                    slot.pop([&](const auto &packet) {
                        outbound.senders[i].submit(packet.data(), packet.size(), uint64_t(++sent[i]) * 33333);
                    });
                }
                pump(start + double(tick + 1) / 30);
            }
        }
        for (unsigned i = 0; i < count; i++) {
            auto sink = sinks[i];
            std::cout << "slot=" << i + 1 << " reassembled=" << sent[i]
                      << " decoded_changes=" << sink->changed << " post_restart=" << sink->changed - before[i]
                      << " route_errors=" << sink->wrongDisplay
                      << " size_errors=" << sink->wrongSize << std::endl;
            if (!(sent[i] >= 60 && sink->changed - before[i] >= 60 && !sink->wrongDisplay && !sink->wrongSize))
                stage = 10;
            [tracks[i] removeRenderer:sink];
        }
        require(rtcIsOpen(dcHost.dc) && rtcIsOpen(dcView.dc));
        require(stage == 9);
        stage = 0;
    } catch (...) {
        std::cerr << "Mixed stack failed stage " << stage << " callback errors " << dcView.failed << "/"
                  << dcHost.failed << std::endl;
    }
    [macHost close];
    [macView close];
    outbound.close();
    dcView.close();
    dcHost.close();
    rtcCleanup();
    if (!stage)
        std::cout << "PASS native WebRTC to libdatachannel and back on separate fixed-identity peers"
                  << std::endl;
    return stage;
}
} // namespace cross
