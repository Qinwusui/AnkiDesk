#pragma once
// Invoked by the single-screen media owner only. No callback manipulates
// the grant, capture selection, application state, or the WebRTC transceiver.
class MacCodecRecovery {
    using Frame = ctl::video::RecoveryFrame;
    using Policy = ctl::video::Recovery;
    DesktopEndpoint *ep;
    RTCPeerConnection *pc;
    RTCMediaConstraints *constraints;
    Policy &policy;
    MacVideoMetrics &metrics;
    std::shared_ptr<ad::media::CodecFailures> failures;
    const std::string &mine, &theirs;
    unsigned baseline = 0;
    bool fault = false;
    Clock::time_point faultDeadline{};
    bool ready() const { return ep.videoRecovery && ep.videoRecovery.readyState == RTCDataChannelStateOpen; }
    void transmit(const Frame &msg) const {
        auto data = msg.encode();
        auto channel = ep.videoRecovery;
        require(ready() && channel.bufferedAmount < 65536 && open(ep, pc));
        auto bytes = [NSData dataWithBytes:data.data() length:data.size()];
        require([channel sendData:[[RTCDataBuffer alloc] initWithData:bytes isBinary:YES]]);
    }
    std::optional<Frame> receiveOne() {
        t::Bytes bytes;
        {
            auto &queue = ep->videoMessages;
            std::lock_guard guard(queue.mutex);
            require(!queue.failed);
            if (queue.packets.empty())
                return {};
            bytes = std::move(queue.packets.front());
            queue.packets.pop_front();
        }
        return Frame::parse(ctl::raw(bytes));
    }
    std::string local(bool offer) {
        auto original = pc.localDescription.sdp;
        require(original.length && pc.transceivers.count == 1);
        std::string prior = original.UTF8String;
        auto frame = localMedia(pc, constraints, offer, mine, nullptr, policy.next());
        auto sdp = ctl::readDescription(frame, offer, mine);
        ctl::video::validateReplacement(prior, sdp, mine, policy.next(), offer);
        return std::string(sdp);
    }
    void remote(const Frame &message, bool offer) {
        auto original = pc.remoteDescription.sdp;
        require(original.length && pc.transceivers.count == 1);
        ctl::video::validateReplacement(original.UTF8String, message.sdp, theirs, policy.next(), offer);
        auto desc = [[RTCSessionDescription alloc] initWithType:offer ? RTCSdpTypeOffer : RTCSdpTypeAnswer
                                                            sdp:ns(message.sdp)];
        auto stage = std::make_shared<std::atomic_int>(0);
        [pc setRemoteDescription:desc
               completionHandler:^(NSError *error) {
                 *stage = error ? -1 : 1;
               }];
        require(wait([&] { return *stage != 0 || !agentAlive(); }) && *stage == 1 && open(ep, pc) &&
                pc.transceivers.count == 1);
        capRelayVideo(pc, ep->budgetRelay);
        if (ep->restart)
            ep->restart->negotiatedRemote(message.sdp);
    }
    void beginSwitch() {
        ep->codecSwitching = true;
        emit({{"op", "codec-switching"},
              {"revision", policy.revision() + 1},
              {"previous", policy.current()},
              {"selected", policy.next()}});
    }
    void announce(unsigned previous) {
        ep->codecSwitching = fault = false;
        emit({{"op", "codec-recovered"},
              {"revision", policy.revision()},
              {"previous", previous},
              {"selected", policy.current()}});
    }
    bool checkFailure() {
#ifdef AD_PATTERN_ONLY
        // Let both wrappers report real errors before either worker starts the switch.
        if (access("fixture-codec-barrier", F_OK) == 0)
            return false;
#endif
        if (!policy.pending() && !fault && failures->take(policy.current())) {
            fault = true;
            faultDeadline = Clock::now() + 3s;
        }
        if (fault)
            require(policy.next() && Clock::now() < faultDeadline);
        return fault && ready();
    }

  public:
    MacCodecRecovery(DesktopEndpoint *ep, RTCPeerConnection *pc, RTCMediaConstraints *constraints,
                     Policy &policy, MacVideoMetrics &metrics,
                     std::shared_ptr<ad::media::CodecFailures> failures, const std::string &mine,
                     const std::string &theirs)
        : ep(ep), pc(pc), constraints(constraints), policy(policy), metrics(metrics),
          failures(std::move(failures)), mine(mine), theirs(theirs) {}
    bool pending() const { return policy.pending() || fault; }
    bool mediaPaused() const { return fault || policy.state() == Policy::awaitingAnswer; }
    void checkDeadline() const {
        require(!policy.expired(Clock::now()) && (!fault || Clock::now() < faultDeadline) &&
                (!policy.pending() || ready()));
    }
    // Only the verified Host creates offers, also when its peer reported the
    // failure. Do not accept arbitrary SDP on the session-control channel.
    void host(RTCPeerConnectionFactory *factory, RTCRtpTransceiver *outbound, auto pause, auto resumeMedia,
              auto resumeInput) {
        if (!ep->allowRecovery)
            return;
        checkDeadline();
        bool begin = checkFailure();
        if (fault && !ep->codecSwitching) {
            beginSwitch();
            pause();
        }
        if (auto frame = receiveOne()) {
            if (frame->kind == Frame::failure)
                begin = policy.requestedByViewer(*frame) || begin;
            else if (frame->kind == Frame::answer) {
                policy.answered(*frame, Clock::now());
                remote(*frame, false);
                require(pc.signalingState == RTCSignalingStateStable);
                metrics.restart(ctl::video::name(policy.next()));
                resumeMedia();
            } else {
                policy.receipt(*frame, Clock::now());
                std::lock_guard guard(ep->routeLock);
                ep->pulse.rotateInput();
            }
        }
        // The two data channels can overtake each other. Keep both gates
        // closed until the viewer acknowledged the post-switch challenge.
        if (policy.state() == Policy::awaitingEpoch && ep->pulse.epochConfirmed()) {
            unsigned previous = policy.current();
            transmit(policy.commit(ep->pulse.epochConfirmed(), Clock::now()));
            resumeInput();
            announce(previous);
        }
        if (begin) {
            require(ep->verified && open(ep, pc) && !ep->pauseForHandoff && !ep->pulse.suspended() &&
                    pc.transceivers.count == 1 && pc.signalingState == RTCSignalingStateStable);
            if (!ep->codecSwitching) {
                beginSwitch();
                pause();
            }
            fault = false;
            ad::macVideo::configure(factory, outbound, policy.next());
            transmit(policy.start(local(true), Clock::now()));
        }
    }
    void viewer(bool beforeFirstFrame) {
        if (!ep->allowRecovery)
            return;
        checkDeadline();
        auto pause = [&] {
            if (!ep->codecSwitching) {
                beginSwitch();
                [ep.viewport setSuspended:YES];
                ep.viewport.window.title = @"AnkiDesk · 正在切换视频格式";
                if (!beforeFirstFrame)
                    ep->exchange.suspend(true);
            }
        };
        bool request = checkFailure();
        if (fault)
            pause();
        if (request) {
            fault = false;
            transmit(policy.request(Clock::now()));
        }
        if (auto frame = receiveOne()) {
            require(ep->verified && open(ep, pc) && pc.signalingState == RTCSignalingStateStable);
            if (frame->kind == Frame::committed) {
                unsigned previous = policy.current();
                policy.committed(*frame, Clock::now());
                if (!beforeFirstFrame)
                    ep->exchange.suspend(false);
                [ep.viewport setSuspended:NO];
                announce(previous);
                return;
            }
            policy.accept(*frame, Clock::now());
            fault = false;
            pause();
            {
                // The new decoder may be native VP8 rather than VideoToolbox.
                std::lock_guard lock(ep->renderLock);
                ep->latestPath = ep->recoveryPath = false;
            }
            remote(*frame, true);
            auto answer = local(false);
            require(pc.signalingState == RTCSignalingStateStable);
            metrics.restart(ctl::video::name(policy.next()));
            require(metrics.baseline(pc, [&] { return open(ep, pc) && !policy.expired(Clock::now()); }));
            baseline = ep->frames.load();
            transmit(policy.respond(std::move(answer)));
        }
        if (policy.state() != Policy::awaitingFrame)
            return;
        metrics.tick(pc, false, ep->pulse.rttMs(), false, true);
        if (ep->frames.load() <= baseline || !metrics.confirmed())
            return;
#ifdef AD_PATTERN_ONLY
        if (access("fixture-no-codec-receipt", F_OK) == 0) {
            if (unlink("fixture-awaiting-receipt") == 0)
                std::cerr << "codec-receipt-held" << std::endl;
            return;
        }
#endif
        transmit(policy.rendered(Clock::now()));
    }
};
