// In-process WebRTC interoperability fixture. Only pinned local test files and
// an ephemeral loopback TURN server. No public signaling or production grants.
#include "rtc_file.hpp"
#include "../tests/file_io.hpp"
#include "../tests/file_sink.hpp"
static void negotiate(RTCPeerConnection *src, RTCPeerConnection *dst, RTCMediaConstraints *constraints,
                      bool offer, bool relay) {
    auto stage = std::make_shared<std::atomic_int>(0);
    auto done = ^(RTCSessionDescription *d, NSError *error) {
      if (error || ![d.sdp containsString:@"a=fingerprint:sha-256"] || [d.sdp containsString:@"m=video"] ||
          [d.sdp containsString:@"m=audio"]) {
          *stage = -1;
          return;
      }
      [src setLocalDescription:d
             completionHandler:^(NSError *e) {
               *stage = e ? -1 : 1;
             }];
    };
    if (offer)
        [src offerForConstraints:constraints completionHandler:done];
    else
        [src answerForConstraints:constraints completionHandler:done];
    t::require(wait([&] { return *stage != 0; }) && *stage == 1);
    t::require(wait([&] { return src.iceGatheringState == RTCIceGatheringStateComplete; }));
    auto sdp = src.localDescription.sdp;
    t::require([sdp containsString:relay ? @" typ relay" : @" typ host"]);
    if (relay)
        t::require(![sdp containsString:@" typ host"]);
    [dst setRemoteDescription:src.localDescription
            completionHandler:^(NSError *e) {
              *stage = e ? -1 : 2;
            }];
    t::require(wait([&] { return *stage != 1; }) && *stage == 2);
}
static int run(bool relay) {
    auto factory = [RTCPeerConnectionFactory new];
    auto options = [RTCPeerConnectionFactoryOptions new];
    options.ignoreLoopbackNetworkAdapter = NO;
    options.ignoreWiFiNetworkAdapter = YES;
    options.ignoreVPNNetworkAdapter = YES;
    options.ignoreCellularNetworkAdapter = YES;
    options.ignoreEthernetNetworkAdapter = YES;
    [factory setOptions:options];
    auto cfg = [RTCConfiguration new];
    cfg.iceServers = @[];
    cfg.sdpSemantics = RTCSdpSemanticsUnifiedPlan;
    if (relay) {
        NSString *path = NSProcessInfo.processInfo.environment[@"ANKIDESK_TEST_RELAY_DIR"];
        auto data = [NSString stringWithContentsOfFile:[path stringByAppendingPathComponent:@"relay"]
                                              encoding:NSUTF8StringEncoding
                                                 error:nullptr];
        NSArray<NSString *> *ice = [data componentsSeparatedByString:@"\n"];
        t::require(ice.count == 4 && [ice[0] hasPrefix:@"turn:127.0.0.1:"] &&
                   [ice[0] hasSuffix:@"?transport=udp"]);
        cfg.iceTransportPolicy = RTCIceTransportPolicyRelay;
        cfg.iceServers = @[ [[RTCIceServer alloc] initWithURLStrings:@[ ice[0] ]
                                                            username:ice[1]
                                                          credential:ice[2]] ];
    }
    auto constraints = [[RTCMediaConstraints alloc] initWithMandatoryConstraints:nil optionalConstraints:nil];
    auto a = [FileEndpoint new], b = [FileEndpoint new];
    auto left = [factory peerConnectionWithConfiguration:cfg constraints:constraints delegate:a];
    auto right = [factory peerConnectionWithConfiguration:cfg constraints:constraints delegate:b];
    a.channel = [left dataChannelForLabel:@"file-stream" configuration:[RTCDataChannelConfiguration new]];
    a.channel.delegate = a;
    negotiate(left, right, constraints, true, relay);
    negotiate(right, left, constraints, false, relay);
    t::require(wait([&] {
        return b.channel && a.channel.readyState == RTCDataChannelStateOpen &&
               b.channel.readyState == RTCDataChannelStateOpen;
    }));
    NSString *kind = relay ? @"relay" : @"host";
    t::require(selected(left, kind) && selected(right, kind));
    t::Manifest m;
    m.add({-1, u"Lab", true, 0, 1});
    m.add({0, u"数据-🌙.bin", false, fs::file_size("payload"), 2});
    m.add({0, u"empty", false, 0, 3});
    std::string pinned;
    std::ifstream("approved") >> pinned;
    t::require(pinned == t::hex(m.hash.value()));
    FileChannel tx(a), rx(b);
    Files files;
    FixtureSink dest;
    std::exception_ptr receiverFailure, senderFailure;
    std::thread worker([&] {
        @autoreleasepool {
            try {
                auto offer = t::readOffer(rx);
                t::require(offer.hash == pinned && offer.count == 3 && offer.summary == u"Lab");
                t::Receiver(rx).receiveApproved(offer, dest);
            } catch (...) {
                receiverFailure = std::current_exception();
                a->inbox.fail();
            }
        }
    });
    try {
        t::Sender(tx).run(u"f3eaca94-3776-4f6b-aa09-98fd5d78ad38", m, files);
    } catch (...) {
        senderFailure = std::current_exception();
        b->inbox.fail();
    }
    worker.join();
    t::require(selected(left, kind) && selected(right, kind));
    [a.channel close];
    [b.channel close];
    [left close];
    [right close];
    if (receiverFailure || senderFailure)
        return 5;
    printf("verified %s candidate pair; data-only; bytes=%llu\n", kind.UTF8String,
           (unsigned long long)m.total);
    return 0;
}
int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc != 2 || (strcmp(argv[1], "relay") && strcmp(argv[1], "direct")) ||
            !fs::current_path().filename().string().starts_with("transfer-lab-"))
            return 64;
        if (sodium_init() < 0 || !RTCInitializeSSL())
            return 1;
        int result = 2;
        @autoreleasepool {
            try {
                result = run(!strcmp(argv[1], "relay"));
            } catch (const std::exception &e) {
                fprintf(stderr, "transport failed: %s\n", e.what());
            }
        }
        RTCCleanupSSL();
        return result;
    }
}
