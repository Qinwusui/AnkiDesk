// One data-only WebRTC peer per process. All IPC is inherited from the Agent.
// No authority is inferred from a successful ICE connection alone.
#include "rtc_file.hpp"
#include "../session/cpace.hpp"
#include "../transfer/disk_mac.hpp"
#include "rtc_signal_mac.hpp"
#include "transfer_protocol.hpp"
#include "turn_tls.hpp"
#include "../agent/proxy_json.hpp"
static void process(Json &init) {
    auto sid = init.at("sid").get<std::string>(), local = init.at("local").get<std::string>(),
         peer = init.at("peer").get<std::string>();
    bool sender = init.at("sender").get<bool>();
    int route = init.at("route").get<int>();
    t::require(init.at("op") == "start" && auth::uuid(sid) && auth::uuid(local) && auth::uuid(peer) &&
               local != peer && route >= 1 && route <= 3);
    auth::Secret<32> secret;
    auto &hex = init.at("key").get_ref<std::string &>();
    t::require(hex.size() == 64 && sodium_hex2bin(secret.data.data(), 32, hex.data(), hex.size(), nullptr,
                                                  nullptr, nullptr) == 0);
    sodium_memzero(hex.data(), hex.size());
    bool useLocalBridge = false;
    std::unique_ptr<ad::turn::Relay> tls;
    ad::proxy::WireProxy wireProxy;
    if (init.contains("proxy")) {
        wireProxy = ad::proxy::fromJson(init.at("proxy"));
        ad::proxy::wipeJsonPassword(init);
    }
    if (route == 3 && (wireProxy.active()
#ifdef AD_TEST_ORIGIN
                       || true
#endif
                       )) {
        const auto &ice = init.at("ice");
        t::require(ice.is_array() && ice.size() == 1);
        std::string cert;
#ifdef AD_TEST_ORIGIN
        cert = init.value("labTurnCA", "");
#endif
        tls = std::make_unique<ad::turn::Relay>(ice.at(0).at("url").get<std::string>(), cert, wireProxy);
        useLocalBridge = true;
    }
    auto factory = [RTCPeerConnectionFactory new];
    auto options = [RTCPeerConnectionFactoryOptions new];
    options.ignoreVPNNetworkAdapter = NO;
    if (useLocalBridge || init.at("loopback").get<bool>()) {
        options.ignoreLoopbackNetworkAdapter = NO;
        options.ignoreWiFiNetworkAdapter = YES;
        options.ignoreVPNNetworkAdapter = YES;
        options.ignoreCellularNetworkAdapter = YES;
        options.ignoreEthernetNetworkAdapter = YES;
    }
    [factory setOptions:options];
    auto cfg = [RTCConfiguration new];
    cfg.sdpSemantics = RTCSdpSemanticsUnifiedPlan;
    NSMutableArray *ice = [NSMutableArray new];
    for (auto &entry : init.at("ice")) {
        auto url = entry.at("url").get<std::string>();
        t::require((route == 1 && url.starts_with("stun:")) ||
                   (route == 2 && url.starts_with("turn:") && url.find("transport=tcp") == url.npos) ||
                   (route == 3 && url.starts_with("turns:")));
        if (tls)
            url = tls->url();
        [ice addObject:[[RTCIceServer alloc] initWithURLStrings:@[ ns(url) ]
                                                       username:ns(entry.at("username"))
                                                     credential:ns(entry.at("credential"))]];
    }
    if (route != 1) {
        t::require(ice.count);
        cfg.iceTransportPolicy = RTCIceTransportPolicyRelay;
    }
    cfg.iceServers = ice;
    auto constraints = [[RTCMediaConstraints alloc] initWithMandatoryConstraints:nil optionalConstraints:nil];
    auto ep = [FileEndpoint new];
    auto pc = [factory peerConnectionWithConfiguration:cfg constraints:constraints delegate:ep];
    t::require(pc != nil);
    std::string mine, theirs;
    if (sender) {
        ep.channel = [pc dataChannelForLabel:@"file-stream" configuration:[RTCDataChannelConfiguration new]];
        ep.channel.delegate = ep;
        mine = localDescription(pc, constraints, true, {false, route != 1});
        theirs = remoteDescription(pc, false);
    } else {
        theirs = remoteDescription(pc, true);
        mine = localDescription(pc, constraints, false, {false, route != 1});
    }
    awaitChannel(ep, pc, route != 1);
    t::require(pc.connectionState == RTCPeerConnectionStateConnected && pc.receivers.count == 0);
    auto [l, r] = selectedTypes(pc);
    const auto pair = ad::control::ice::filePair(l, r, route != 1);
    t::require(!pair.empty());
    emit({{"op", "connected"}, {"pair", pair}, {"localType", l}, {"remoteType", r}});
    FileChannel wire(ep);
    transferFiles(init, wire, mine, theirs, secret, [&](auto value) { ep->inbox.deadline = value; });
    // Drain the final receipt before asking the Agent to release the lease.
    t::require(wait([&] { return !ep.channel.bufferedAmount; }));
    // An empty local SCTP send queue is not a delivery acknowledgment. Let
    // the receiver consume CLOSE and finish first; bound the grace period.
    // Android senders close the data channel themselves after sending CLOSE.
    // Do not race their final coroutine cleanup with a local channel stop.
    if (sender || init.value("mobileSender", false)) {
        auto until = Clock::now() + 1200ms;
        while (ep.channel.readyState == RTCDataChannelStateOpen && Clock::now() < until)
            std::this_thread::sleep_for(10ms);
    }
    emit({{"op", "complete"}});
    [ep.channel close];
    [pc close];
}
int main(int argc, char **) {
    @autoreleasepool {
        if (argc != 1 || sodium_init() < 0 || !RTCInitializeSSL())
            return 64;
        signal(SIGPIPE, SIG_IGN);
        int status = 0;
        @autoreleasepool {
            try {
                auto init = command(Clock::now() + 10s);
                if (!inspectSource(init))
                    process(init);
            } catch (const t::InsufficientSpace &) {
                emit({{"op", "insufficient-space"}});
                status = 4;
            } catch (const t::PeerPaused &) {
                emit({{"op", "peer-paused"}});
                status = 4;
            } catch (const auth::Invalid &) {
                emit({{"op", "auth-failed"}});
                status = 3;
            } catch (const std::exception &) {
                emit({{"op", "failed"}});
                status = 4;
            }
        }
        RTCCleanupSSL();
        return status;
    }
}
