#pragma once
#include "display_offer_mac.hpp"
#include "turn_tls.hpp"
#include "relay_ice.hpp"
#include "relay_video_mac.hpp"
#include "../session/ice_path.hpp"
// All state transitions run on the existing window/worker thread. WebRTC
// callbacks only set the atomic completion flag. Do not wait for gathering
// in a nested run loop: stop, source revocation and the heartbeat deadline
// must remain live while network interfaces change.
class MacIceRestart {
    enum class Phase { idle, local, gathering, answer, remote, selecting, checking } phase = Phase::idle;
    RTCPeerConnection *pc;
    RTCMediaConstraints *constraints;
    bool host, relay, displayEstimate, remoteReplacesSocket, budgetRelay, inBandRelay;
    unsigned screens;
    std::string mine, theirs, previous, remoteWire;
    std::shared_ptr<std::atomic_int> done;
    Clock::time_point firstCandidate{};
    std::string origin, ca;
    ad::proxy::WireProxy proxy;
    std::unique_ptr<ad::turn::Relay> replacement;
    std::vector<ad::media::RelayIce> pendingIce;
    bool rotationHold = false;
    std::optional<std::string> rotationOffer;
    NSMutableArray<RTCIceCandidate *> *rotationCandidates = nil;
#ifdef AD_PATTERN_ONLY
    bool migration = false, testRelayOnly = false;
#endif

    void local() {
        auto stage = done = std::make_shared<std::atomic_int>(0);
        auto connection = pc;
        const bool filter = displayEstimate;
        require(pc.localDescription.sdp.length && pc.transceivers.count == screens);
        previous = pc.localDescription.sdp.UTF8String;
        phase = Phase::local;
        auto apply = ^(RTCSessionDescription *desc, NSError *error) {
          if (error || !desc) {
              *stage = -1;
              return;
          }
          if (filter)
              desc = displayEstimateOffer(desc);
          [connection setLocalDescription:desc completionHandler:^(NSError *e) {
              *stage = e ? -1 : 1;
          }];
        };
        if (host) {
            [pc restartIce];
            [pc offerForConstraints:constraints completionHandler:apply];
        } else
            [pc answerForConstraints:constraints completionHandler:apply];
    }
    void remote(const std::string &value) {
        require(pc.remoteDescription.sdp.length && pc.transceivers.count == screens);
        // WebRTC normalizes remote SDP (including SCTP direction and codec
        // parameters). Compare exact wire representations on both sides.
        ctl::ice::validate(remoteWire, value, theirs, screens, !host);
        remoteWire = value;
        auto desc = [[RTCSessionDescription alloc] initWithType:host ? RTCSdpTypeAnswer : RTCSdpTypeOffer
                                                            sdp:ns(value)];
        auto stage = done = std::make_shared<std::atomic_int>(0);
        phase = Phase::remote;
        [pc setRemoteDescription:desc completionHandler:^(NSError *e) {
            *stage = e ? -1 : 1;
        }];
    }
    using Route = ctl::ice::PathObservation::Route;
    struct Selection {
        std::atomic_bool ready{false};
        Route route = Route::pending;
    };
    std::shared_ptr<Selection> observation;
    bool wasRelay;
    unsigned retries = 0;
    Clock::time_point nextStats{}, retainedAfter{};
    static NSString *fragment(NSString *sdp) {
        for (NSString *line in [sdp componentsSeparatedByString:@"\r\n"])
            if ([line hasPrefix:@"a=ice-ufrag:"])
                return [line substringFromIndex:12];
        return nil;
    }
    void probe() {
        require(pc.signalingState == RTCSignalingStateStable && pc.transceivers.count == screens);
        phase = Phase::selecting;
        nextStats = {};
        retainedAfter = Clock::now() + 900ms;
    }
    // Do not use selectedTypes() here: waiting inside the run loop can block
    // stop/revocation. The callback holds only this generation's result.
    Route selectPath() {
        if (observation) {
            if (!observation->ready.load())
                return Route::pending;
            const auto selected = observation->route;
            observation.reset();
            if (selected != Route::pending)
                return selected;
        }
        if (Clock::now() < nextStats)
            return Route::pending;
        nextStats = Clock::now() + (phase == Phase::selecting ? 150ms : 1500ms);
        auto local = fragment(pc.localDescription.sdp), remote = fragment(pc.remoteDescription.sdp);
        require(local.length && remote.length);
        // Windows replaces its ICE agent and destroys the old socket. Its
        // old pair cannot be reused even if WebRTC statistics still show a
        // nominated pair until the replacement's first connectivity check.
        const bool restricted = relay, previousRelay = wasRelay;
        const bool retained = !budgetRelay && !remoteReplacesSocket && Clock::now() >= retainedAfter;
        const bool needRemote = remoteReplacesSocket && phase == Phase::selecting;
        auto result = observation = std::make_shared<Selection>();
        [pc statisticsWithCompletionHandler:^(RTCStatisticsReport *report) {
            for (RTCStatistics *s in report.statistics.allValues) {
                if (![s.type isEqual:@"transport"])
                    continue;
                NSString *pairID = (NSString *)s.values[@"selectedCandidatePairId"];
                if (!pairID)
                    continue;
                auto pair = report.statistics[pairID];
                NSString *l = (NSString *)pair.values[@"localCandidateId"];
                NSString *r = (NSString *)pair.values[@"remoteCandidateId"];
                if (!l || !r)
                    continue;
                auto a = report.statistics[l].values, b = report.statistics[r].values;
                NSString *left = (NSString *)a[@"candidateType"], *right = (NSString *)b[@"candidateType"];
                if (!left.length || !right.length)
                    continue;
                ctl::ice::PathObservation path{left.UTF8String, right.UTF8String,
                    bool([s.values[@"iceLocalUsernameFragment"] isEqual:local]),
                    bool([a[@"usernameFragment"] isEqual:local]), bool([b[@"usernameFragment"] isEqual:remote]),
                    bool([(NSNumber *)pair.values[@"nominated"] boolValue]), bool([pair.values[@"state"] isEqual:@"succeeded"])};
                result->route = path.selected(restricted, previousRelay, retained, needRemote);
                break;
            }
            result->ready = true;
        }];
        return Route::pending;
    }

  public:
    MacIceRestart(RTCPeerConnection *pc, RTCMediaConstraints *constraints, bool host, bool relay,
                  unsigned screens, std::string mine, std::string theirs, bool displayEstimate,
                  bool initialRelay, bool remoteReplacesSocket, bool budgetRelay = false, bool mobile = false)
        : pc(pc), constraints(constraints), host(host), relay(relay), displayEstimate(displayEstimate),
          remoteReplacesSocket(remoteReplacesSocket), budgetRelay(budgetRelay), inBandRelay(budgetRelay && mobile),
          screens(screens), mine(std::move(mine)), theirs(std::move(theirs)), wasRelay(initialRelay) {
        require(!displayEstimate || (host && screens > 1));
    }
    void setRelay(const std::string &source, const std::string &certificate, ad::proxy::WireProxy wp = {}) {
        origin = source;
        ca = certificate;
        proxy = std::move(wp);
    }
#ifdef AD_PATTERN_ONLY
    void testMigration() { migration = true; }
    void testRelay(const std::string &source, const std::string &certificate) {
        setRelay(source, certificate);
    }
#endif
    void relayUpdate(const Json &message) {
        require(relay && budgetRelay);
        pendingIce = ad::media::relayIce(message.at("ice"));
        rotationHold = true;
    }
    void rotate(ctl::Pulse &pulse) {
        if (rotationHold && !busy()) {
            pulse.requestRestart(Clock::now());
            rotationHold = false;
        }
    }
    bool usesInBand() const { return inBandRelay; }
    void inBandCandidate(RTCIceCandidate *candidate) {
        require(inBandRelay);
        if (rotationOffer || phase == Phase::remote) {
            if (!rotationCandidates)
                rotationCandidates = [NSMutableArray new];
            require(rotationCandidates.count < 128);
            [rotationCandidates addObject:candidate];
        } else
            [pc addIceCandidate:candidate completionHandler:^(NSError *) {}];
    }
    void inBandDescription(ctl::Pulse &pulse, wire::View frame) {
        require(inBandRelay);
        auto body = ctl::body(frame, 5);
        require(wire::single(body, 0, 1).value == (host ? 2u : 1u));
        std::string value(wire::single(body, 2, 2).bytes);
        if (host)
            command(pulse, {{"value", value}});
        else {
            require(!busy() && !rotationOffer);
            ctl::ice::validate(remoteWire, value, theirs, screens, true);
            rotationOffer = std::move(value);
            pulse.requestRestart(Clock::now());
        }
    }
    void startInBand(ctl::Pulse &pulse) {
        if (!inBandRelay || busy() || !pulse.suspended() || pendingIce.empty())
            return;
        if (host)
            command(pulse, Json::object());
        else if (rotationOffer) {
            command(pulse, {{"value", *rotationOffer}});
            rotationOffer.reset();
        }
    }
    void negotiatedRemote(const std::string &sdp) {
        require(phase == Phase::idle && auth::scopedFingerprint(sdp, screens) == theirs);
        remoteWire = sdp;
    }
    void command(ctl::Pulse &pulse, const Json &cmd) {
        if (!pulse.suspended())
            return; // An ordinary round trip recovered before the local command arrived.
        if (phase == Phase::idle) {
            require(pc.signalingState == RTCSignalingStateStable && cmd.contains("value") != host);
            pulse.beginRestart(Clock::now());
            observation.reset();
            // The isolated/proxied TLS bridge pins exactly one private UDP sender. A
            // new ICE socket must receive its own independently verified bridge.
            if (!pendingIce.empty()) {
                auto cfg = pc.configuration;
                NSMutableArray<RTCIceServer *> *servers = [NSMutableArray new];
                std::unique_ptr<ad::turn::Relay> nextBridge;
                std::string nextOrigin;
                for (const auto &entry : pendingIce) {
                    auto url = entry.url;
                    if (!origin.empty()) {
                        require(pendingIce.size() == 1 && url.starts_with("turns:"));
                        nextOrigin = url;
                        nextBridge = std::make_unique<ad::turn::Relay>(url, ca, proxy);
                        url = nextBridge->url();
                    }
                    [servers addObject:[[RTCIceServer alloc] initWithURLStrings:@[ ns(url) ]
                                                                     username:ns(entry.username)
                                                                   credential:ns(entry.credential)]];
                }
                cfg.iceServers = servers;
                require([pc setConfiguration:cfg]);
                if (nextBridge) {
                    origin = std::move(nextOrigin);
                    replacement = std::move(nextBridge);
                }
                pendingIce.clear();
                // This generation already has its new bridge and credentials.
            } else {
                bool doMigrate = false;
#ifdef AD_PATTERN_ONLY
                doMigrate = migration;
#endif
                if (doMigrate || !origin.empty()) {
                    auto cfg = pc.configuration;
                    require(cfg.iceServers.count == ((relay || doMigrate) ? 1u : 2u));
#ifdef AD_PATTERN_ONLY
                    if (migration) {
                        // Restrict candidates on this synthetic test endpoint
                        // for exactly one ICE generation. Never edit host routing.
                        testRelayOnly = !testRelayOnly;
                        cfg.iceTransportPolicy = testRelayOnly ? RTCIceTransportPolicyRelay : RTCIceTransportPolicyAll;
                    }
#endif
                    if (!origin.empty()) {
                        auto old = cfg.iceServers.lastObject;
                        replacement = std::make_unique<ad::turn::Relay>(origin, ca, proxy);
                        NSMutableArray<RTCIceServer *> *servers = [cfg.iceServers mutableCopy];
                        servers[servers.count - 1] = [[RTCIceServer alloc] initWithURLStrings:@[ ns(replacement->url()) ]
                                                                                      username:old.username
                                                                                    credential:old.credential];
                        cfg.iceServers = servers;
                    }
                    require([pc setConfiguration:cfg]);
                }
            }
            if (host) {
                local();
                return;
            }
        } else
            require(host && phase == Phase::answer && pc.signalingState == RTCSignalingStateHaveLocalOffer);
        remote(cmd.at("value").get_ref<const std::string &>());
    }
    void tick(ctl::Pulse &pulse, auto sendInBand) {
        if (phase == Phase::selecting) {
            const auto selected = selectPath();
            if (selected != Route::pending) {
                wasRelay = selected == Route::relay;
                phase = Phase::checking;
                pulse.finishRestart(Clock::now());
            }
            return;
        }
        if (phase == Phase::local || phase == Phase::remote) {
            int status = *done;
            if (!status)
                return;
            require(status > 0);
            capRelayVideo(pc, budgetRelay);
            done.reset();
            if (phase == Phase::remote) {
                for (RTCIceCandidate *candidate in rotationCandidates)
                    [pc addIceCandidate:candidate completionHandler:^(NSError *) {}];
                rotationCandidates = nil;
                if (host)
                    probe();
                else
                    local();
                return;
            }
            phase = Phase::gathering;
            firstCandidate = {};
        }
        if (phase != Phase::gathering)
            return;
        auto desc = pc.localDescription.sdp;
#ifdef AD_PATTERN_ONLY
        if (testRelayOnly && ![desc containsString:@" typ relay"])
            return;
#endif
        if (![desc containsString:@"a=candidate:"] || (relay && ![desc containsString:@" typ relay"]))
            return;
        auto now = Clock::now();
        if (firstCandidate == Clock::time_point{})
            firstCandidate = now;
        if (pc.iceGatheringState != RTCIceGatheringStateComplete && now - firstCandidate < 1400ms)
            return;
        std::string value = desc.UTF8String;
        ctl::ice::validate(previous, value, mine, screens, host);
        previous.clear();
        if (inBandRelay)
            sendInBand(ctl::description(host, value));
        else
            emit({{"op", "ice-description"}, {"value", value}});
        if (host)
            phase = Phase::answer;
        else
            probe();
    }
    // WebRTC can switch the selected pair without a signaling round trip.
    // The delegate only marks it dirty. Read stats again on the owner thread,
    // never emit from WebRTC's callback or revive an earlier generation.
    void observe(bool changed) {
        if (changed) {
            observation.reset();
            nextStats = Clock::now() + 200ms;
            retries = 3;
        }
        if (!retries || (Clock::now() < nextStats && !observation))
            return;
        bool completed = observation && observation->ready.load();
        const auto selected = selectPath();
        if (selected == Route::pending) {
            if (completed)
                --retries;
            return;
        }
        if ((selected == Route::relay) != wasRelay) {
            wasRelay = selected == Route::relay;
            emit({{"op", "selected-path"}, {"relay", wasRelay}});
            retries = 0;
        } else
            --retries;
    }
    bool checking() const { return phase == Phase::checking; }
    bool busy() const { return phase != Phase::idle; }
    bool confirm() {
        require(checking());
        require(!relay || wasRelay);
        phase = Phase::idle;
        retries = 3;
        nextStats = Clock::now() + 250ms;
        return wasRelay;
    }
};
