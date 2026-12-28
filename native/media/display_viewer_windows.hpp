#pragma once
#include "../session/display_bandwidth.hpp"
// One peer and one subscription for all local windows. A renderer is created
// only for tracks selected in the acknowledged revision. Closing a tile does
// not close the device until the last window is gone.
void Viewer::displaySession(const Json &init, ctl::Grant &proof, const std::string &mine,
                            const std::string &theirs, bool inputProbe) {
    const unsigned count = init.at("displays").get<unsigned>();
    ctl::DisplaySession state(false, count);
    const auto policy = init.at("displayPolicy").get<unsigned>();
    ctl::DisplayDemand requests;
    DisplayStats stats;
    const bool control = proof.verifyServer(readFrame(), count);
    require(proof.verified() && proof.pulseSupported() && alive() && (!inputProbe || control));
    layout = std::make_unique<ctl::DisplayTracks>(count);
    auto original = ad::media::displaySDP(readFrame(), true);
    layout->offer(original, theirs);
    bool vp8 = false;
    auto filtered = ad::media::receiveVideo(original, vp8, false, count);
    const bool estimate = policy > 1 && ad::media::offersDisplayEstimate(filtered, count);
    if (estimate)
        filtered = ad::media::receiveVideo(original, vp8, true, count);
    require(!vp8);
    for (unsigned i = 0; i < count; i++)
        screens[i].subscribe(i == 0);
    int pc = connection();
    require(rtcSetTrackCallback(pc, onDisplay) >= 0 &&
            rtcSetRemoteDescription(pc, filtered.c_str(), "offer") >= 0);
    auto until = Clock::now() + 6s;
    for (unsigned i = 0; i < count; i++)
        while (screens[i].track < 0) {
            require(!unexpectedTrack && !screens[i].invalid && alive() && Clock::now() < until);
            Sleep(3);
        }
    auto answer = ad::media::localDisplayAnswer(ad::media::localSDP(pc, false), *layout);
    layout->answer(answer, mine);
    sendFrame(ctl::description(false, answer));
    rememberMedia(init, answer, original, estimate);
    bool reportEstimate = estimate && ad::media::offersDisplayEstimate(answer, count);
    ctl::DisplayBandwidth bandwidth;
#if defined(AD_PATTERN_ONLY) && defined(AD_TEST_ORIGIN)
    std::fprintf(stderr, "dc-display-negotiated %u %u %u %u\n", count, policy, unsigned(reportEstimate),
                 unsigned(filtered.find(" transport-cc") != filtered.npos));
#endif
    unsigned reportedMask = 0;
    auto cancelReports = [&](unsigned keep) {
        // The RTCP receiver can repeat a cached estimate on sender reports,
        // even while a decoder is detached. Zero only clears the local cache.
        for (unsigned i = 0; i < count; ++i)
            if ((reportedMask & ~keep) & (1u << i))
                rtcRequestBitrate(screens[i].track, 0);
        reportedMask &= keep;
    };
    require(layout->ready() && alive());
    video::Platform platform;
    FrameTimer timer;
    pulse.start(true, false, Clock::now());
    demand.start(30);
    clipboardReady();
    bool active = false, joinRequested = false;
    auto mosaic = std::shared_ptr<ad::display::StitchedDisplay>{};
    struct Slot {
        std::unique_ptr<video::Window> window;
        std::unique_ptr<video::ViewerDecoder> decoder;
        Clock::time_point submitted{};
        bool software = false;
        Clock::time_point request{};
        ad::videoStats::Meter meter;
        ad::videoStats::Counters metrics;
        Clock::time_point idle{};
        bool ready = false, enabled = false, hidden = false;
#ifdef AD_PATTERN_ONLY
        unsigned changes = 0;
        int marker = -1;
#endif
    };
    // The input callbacks may emit release events from a window destructor.
    // Keep the route callable alive through exception unwinding as well.
    auto route = [&](unsigned i, const ad::input::Frame &packet) {
        if (!active || !control || state.waiting() || holding || !(state.mask() & (1u << i)))
            return true;
        return sendInput(
            {packet.pointer, ctl::DisplaySession::inputHeader(state.revision(), i) + packet.bytes});
    };
    std::array<Slot, ad::media::maxDisplays> slots;
    auto pane = [&](unsigned i) -> video::Window & { return *slots[mosaic ? 0 : i].window; };
    auto startDecoder = [&](unsigned i) {
        auto &s = slots[i];
        require(!s.decoder && !s.hidden && pane(i).valid());
        s.decoder = std::make_unique<video::ViewerDecoder>(pane(i), !s.software, mosaic ? i : 0, true);
        s.software = !s.decoder->accelerated();
        s.ready = false;
        s.request = {};
        s.submitted = {};
        screens[i].subscribe(true);
    };
    // An asynchronous output belongs to the old subscription until a new
    // random-access picture has actually been presented. Never attach it to
    // another HWND or count it as the first frame after resuming.
    auto discardPending = [&](unsigned i) {
        auto &s = slots[i];
        if (!s.decoder || !s.decoder->busy())
            return;
        s.decoder.reset();
        pane(i).releaseTile(mosaic ? i : 0);
        s.ready = false;
    };
    auto suspend = [&](bool value) {
        cancelReports(0);
        bandwidth.reset();
        requests.clear();
        stats.reset();
        for (auto &s : slots)
            s.meter.reset();
        // A pulse or a layout ACK is not a decoded replacement picture.
        // Keep input disarmed for hidden windows and until the first new IDR.
        bool allReady = true;
        for (unsigned i = 0; i < count; i++)
            if (state.mask() & (1u << i))
                allReady = allReady && slots[i].ready && !slots[i].hidden;
        for (auto &s : slots)
            if (s.window)
                s.window->suspend(value || s.hidden || !s.ready || (mosaic && !allReady));
    };
    auto apply = [&](unsigned wanted) {
        const bool rearrange = joinRequested != bool(mosaic);
        // Retire all bindings before destroying the first (possibly shared)
        // window. One decoder may never outlive a change of surface index.
        for (unsigned i = 0; i < count; i++) {
            auto &s = slots[i];
            if (rearrange || !(wanted & (1u << i)) || (s.window && !s.window->valid())) {
                screens[i].subscribe(false);
                s.decoder.reset();
            } else
                discardPending(i);
        }
        for (unsigned i = 0; i < count; i++) {
            auto &s = slots[i];
            s.meter.reset();
            s.metrics = {};
            s.metrics.codec = "H264";
            if (rearrange || !(wanted & (1u << i)) || (s.window && !s.window->valid())) {
                s.window.reset();
                s.enabled = false;
                s.ready = false;
                s.hidden = false;
            }
        }
        if (rearrange) {
            mosaic.reset();
            if (joinRequested) {
                require(wanted == (1u << count) - 1);
                mosaic = std::make_shared<ad::display::StitchedDisplay>(proof.displays());
            }
        }
        for (unsigned i = 0; i < count; i++)
            if (wanted & (1u << i)) {
                auto &s = slots[i];
                if (!s.window && (!mosaic || i == 0)) {
                    s.window = std::make_unique<video::Window>();
                    s.window->displayMenu(count, i, mosaic);
#ifndef AD_PATTERN_ONLY
                    s.window->setDropFiles([](const std::vector<std::string> &paths) {
                        emit({{"op", "drop-files"}, {"paths", paths}});
                    });
                    s.window->setClipboardToggle([this](bool enabled) {
                        exchange.action({{"op", "clipboard-auto"}, {"enabled", enabled}});
                    }, true);
                    s.window->setPaste([] { emit({{"op", "paste-request"}}); });
#endif
                }
                if (!s.decoder && !s.hidden)
                    startDecoder(i);
                screens[i].needKeyframe = true;
                s.request = {};
            }
        until = Clock::now() + 15s;
    };
    (void)route;
    apply(1);
    auto requested = std::optional<unsigned>{};
    unsigned recorded = 0;
    bool focused = false;
#ifdef AD_PATTERN_ONLY
    auto sample = Clock::now();
    // Report only hard-coded test stages and indices. Never log media or input data.
    struct FailureLocation {
        const char *step = "start";
        unsigned slot = 0, revision = 0;
        ~FailureLocation() {
            if (std::uncaught_exceptions())
                std::cerr << "fixture-display-failure " << step << " " << slot << " " << revision
                          << std::endl;
        }
    } location;
#endif
    while (alive() && !stoppedByPeer()) {
#ifdef AD_PATTERN_ONLY
        location.step = "channels";
        location.revision = state.revision();
#endif
        require(!unexpectedTrack);
        for (unsigned i = 0; i < count; i++)
            require(!screens[i].invalid);
        for (unsigned n = 0; n < 16 && pending(); n++) {
            auto frame = readFrame();
            if (relayDescription(frame))
                continue;
            auto msg = wire::single(frame, 2);
            if (msg.tag == 8) {
                require(ctl::explicitDisconnect(frame));
                return;
            }
            if (msg.tag == 11)
                pulseRead(msg.bytes, [&] { suspend(pulse.suspended() || state.waiting()); });
            else if (msg.tag == 12) {
#ifdef AD_PATTERN_ONLY
                location.step = "subscription";
#endif
                state.read(msg.bytes);
                apply(state.mask());
                suspend(holding);
#ifdef AD_PATTERN_ONLY
                if (control && inputProbe) {
                    unsigned target = unsigned(std::countr_zero(state.mask()));
                    auto test = [&](unsigned id, unsigned index, const char *text) {
                        require(sendInput({false, ctl::DisplaySession::inputHeader(id, index) +
                                                      ad::input::encode(ad::input::Text{text}).bytes}));
                    };
                    test(state.revision() - 1, target, "stale");
                    for (unsigned i = 0; i < count; i++)
                        if (!(state.mask() & (1u << i)))
                            test(state.revision(), i, "hidden");
                    test(state.revision(), target, "screen-check");
                }
#endif
            } else
                throw auth::Invalid{};
        }
        if (!pulseTick([&](bool hold) {
                for (unsigned i = 0; i < count; i++)
                    if (state.mask() & (1u << i)) {
                        auto &s = slots[i];
                        if (hold) {
                            discardPending(i);
                            s.ready = false;
                        }
                        screens[i].subscribe(!hold && !s.hidden);
                        s.request = {};
                    }
                suspend(hold || state.waiting());
            }))
            break;
        bool bringForward = serviceClipboard(active);
#ifdef AD_PATTERN_ONLY
        if (displayRequest) {
            auto cmd = std::exchange(displayRequest, {});
            if (*cmd == 512 || !*cmd) {
                for (auto &s : slots)
                    if (s.window && s.window->valid()) {
                        s.window->closeDisplay();
                        if (*cmd)
                            break;
                    }
            } else
                requested = *cmd;
        }
#endif
        unsigned visible = 0;
        bool key = false, hidden = true;
        for (unsigned i = 0; i < count; i++) {
            auto &s = slots[i];
            if (!s.window)
                continue;
            auto &window = *s.window;
#ifdef AD_PATTERN_ONLY
            location.step = "window";
            location.slot = i;
#endif
            const bool valid = window.pump();
            require(window.healthy());
            if (!valid)
                continue;
            if (bringForward) {
                window.focus();
                bringForward = false;
            }
            if (auto choice = window.selection(); choice && active && !state.waiting() && !holding)
                requested = choice;
            visible |= mosaic ? state.mask() : 1u << i;
            key |= window.foreground();
            hidden &= window.minimized();
        }
        if (!visible)
            break;
        if (holding) {
            until = Clock::now() + 15s;
            requested.reset();
            Sleep(4);
            continue;
        }
        if (state.waiting()) {
            require(Clock::now() < until);
            Sleep(3);
            continue;
        }
        if (active) {
            joinRequested = requested ? *requested == ad::display::joinScreens : bool(mosaic);
            auto next = joinRequested ? ((1u << count) - 1) : requested.value_or(visible);
            requested.reset();
            if (next != state.mask() || joinRequested != bool(mosaic)) {
                suspend(true);
                sendFrame(state.request(next));
                until = Clock::now() + 12s;
                continue;
            }
        }
#ifdef AD_PATTERN_ONLY
        key = !displayBackground;
#endif
        unsigned minimizedMask = 0;
        std::array<std::optional<ctl::QualitySample>, ad::media::maxDisplays> observed{};
        bool allReady = true, work = false;
        for (unsigned i = 0; i < count; i++)
            if (state.mask() & (1u << i)) {
                auto &s = slots[i];
                auto &frames = screens[i];
                auto &window = pane(i);
                auto mini = window.minimized();
#ifdef AD_PATTERN_ONLY
                mini |= bool(displayHidden & (1u << (mosaic ? 0 : i)));
#endif
                if (s.hidden != mini) {
                    s.hidden = mini;
                    s.meter.reset();
                    if (mini) {
                        s.idle = Clock::now();
                        window.suspend(true);
                        frames.subscribe(false);
                        discardPending(i);
                    } else {
                        s.ready = false;
                        window.suspend(true);
                        frames.subscribe(true);
                        frames.needKeyframe = true;
                        s.request = {};
                        until = Clock::now() + 10s;
                    }
                }
                if (s.hidden) {
                    minimizedMask |= 1u << i;
                    if (s.decoder && Clock::now() - s.idle >= 5s) {
                        s.decoder.reset();
                        window.releaseTile(mosaic ? i : 0);
                    }
                    if (active && policy)
                        requests.update(state, i, 1, {}, Clock::now(),
                                        [&](const auto &msg) { sendFrame(msg); });
                    allReady = allReady && active;
                    continue;
                }
                if (!s.decoder)
                    startDecoder(i);
                if ((!s.ready || frames.needKeyframe || frames.waitingForIdr) && Clock::now() >= s.request) {
                    rtcRequestKeyframe(frames.track);
                    frames.needKeyframe = false;
                    s.request = Clock::now() + 400ms;
                }
                auto displayed = [&](UINT width, UINT height, uint32_t marker) {
                    require(width <= 1920 && height <= 1080);
                    s.metrics.width = width;
                    s.metrics.height = height;
                    ++s.metrics.frames;
#ifdef AD_PATTERN_ONLY
                    location.step = "identity";
                    require(((width == 1920 && height == 1080) ||
                             (policy > 1 && width == 1280 && height == 720)) &&
                            fixture::matchesDisplay(marker, i));
                    int value = int(marker & 0xffffu) - 1;
                    if (s.marker != value)
                        ++s.changes;
                    s.marker = value;
#else
                    (void)marker;
#endif
                    s.ready = true;
                    s.decoder->restored();
                    if (!mosaic)
                        window.resumeAfterResize();
                };
                auto cpu = [&](BYTE *p, BYTE *uv, UINT width, UINT height, UINT pitch) {
                    require(width <= 1920 && height <= 1080);
                    if (!window.draw(p, uv, width, height, pitch, mosaic ? i : 0))
                        return;
                    uint32_t marker = 0;
#ifdef AD_PATTERN_ONLY
                    require(pitch >= 640 && width >= 640 && height > 32);
                    marker = fixture::displayMarker(p + pitch * 32, true);
#endif
                    displayed(width, height, marker);
                };
                auto decode = [&](t::View payload) {
                    if (!payload.empty())
                        s.submitted = Clock::now();
                    const bool accelerated = s.decoder->accelerated();
                    if (!s.decoder->push(payload, cpu, displayed)) {
                        frames.needKeyframe = true;
                        if (accelerated && s.decoder->restoring()) {
                            // The failing slot is the only one that must reacquire
                            // a decoder. Mosaic input stays gated until all tiles are fresh.
                            s.ready = false;
                            s.software = true;
                            s.meter.reset();
                            stats.reset();
                            frames.subscribe(true);
                            s.request = {};
                            until = Clock::now() + 10s;
                        }
                        return;
                    }
                    if (!s.decoder->busy())
                        s.metrics.codecMicros +=
                            std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - s.submitted)
                                .count();
                };
#ifdef AD_PATTERN_ONLY
                location.step = "decode";
                location.slot = i;
#endif
                // Exactly one in-flight unit per track. A busy ARM64 decoder
                // must not delay the control loop or a different display.
                if (s.decoder->busy())
                    decode({});
                if (!s.decoder->busy()) {
                    auto payload = frames.pop();
                    if (!payload.empty()) {
                        work = true;
                        decode(payload);
                    }
                }
                if (active && policy) {
                    std::optional<ctl::QualitySample> feedback;
                    {
                        auto &metrics = s.metrics;
                        metrics.bytes = frames.bytes.load();
                        metrics.jitterMs = frames.jitterMs.load();
                        metrics.overloaded = frames.overloaded.load();
                        metrics.rtt = pulse.rttMs();
                        feedback = publishVideo(s.meter, metrics, false);
                        if (feedback) {
                            metrics.implementation = s.decoder->implementation();
                            stats.record(i, metrics, *feedback);
                            frames.overloaded = false;
                            if (policy == 1)
                                feedback.reset();
                        }
#ifdef AD_PATTERN_ONLY
                        if (feedback && pressureFixture && displayPressure == i)
                            feedback->lossPermille = 90;
#endif
                        observed[i] = feedback;
                    }
                    requests.update(state, i, demand.rate(key, false), feedback, Clock::now(),
                                    [&](const auto &msg) { sendFrame(msg); });
                }
                allReady = allReady && s.ready;
#ifdef AD_PATTERN_ONLY
                location.step = "first-frame";
                location.slot = i;
#endif
                require(s.ready || Clock::now() < until);
            }
        if (reportEstimate) {
            const auto mask = active && allReady && key ? state.mask() & ~minimizedMask : 0u;
            cancelReports(mask);
            bandwidth.mask(mask);
            if (mask) {
                auto now = Clock::now();
                for (unsigned i = 0; i < count; ++i)
                    if (observed[i])
                        bandwidth.observe(i, *observed[i], now);
                if (auto kbps = bandwidth.request(now)) {
                    // Every SSRC gets the same transport limit, including
                    // repeat reports emitted by the receiving session on SR.
                    for (unsigned i = 0; i < count; ++i)
                        if ((mask & (1u << i)) && rtcRequestBitrate(screens[i].track, *kbps * 1000) < 0)
                            reportEstimate = false;
                    reportedMask = mask;
                    if (!reportEstimate)
                        cancelReports(0);
#if defined(AD_PATTERN_ONLY) && defined(AD_TEST_ORIGIN)
                    std::fprintf(stderr, "dc-display-remb %u %u %u\n", state.revision(), reportedMask, *kbps);
#endif
                }
            }
        }
        if (!active && allReady) {
            active = true;
            emit({{"op", "active"}, {"control", control}, {"videoDemand", true}});
#ifdef AD_PATTERN_ONLY
            if (inputProbe)
                sendProbe(true);
#endif
            auto saved = init.value("displayMode", 0u);
            if (saved == 1)
                requested = (1u << count) - 1;
            if (saved == 2)
                requested = ad::display::joinScreens;
        }
        if (active && allReady) {
            for (auto &s : slots)
                if (s.window && !s.hidden && s.ready)
                    s.window->resumeAfterResize();
#ifndef AD_PATTERN_ONLY
            for (unsigned i = 0; i < count; i++)
                if (control && slots[i].window && slots[i].ready && !slots[i].hidden && !slots[i].enabled) {
                    slots[i].window->enableControl([&, i](const auto &packet) {
                        if (mosaic)
                            return mosaic->route(packet, route);
                        return route(i, packet);
                    }, ad::input::keyTarget(false, init.value("peerMac", false), false,
                                            proof.secureAttentionAllowed()));
                    slots[i].enabled = true;
                }
#endif
            if (recorded != state.revision()) {
                recorded = state.revision();
                emit({{"op", "display-mode"}, {"mode", mosaic ? 2 : std::popcount(visible) > 1 ? 1 : 0}});
            }
        }
        if (active) {
#ifdef AD_PATTERN_ONLY
            location.step = "publish";
            if (Clock::now() >= sample) {
                Json values = Json::array(), sizes = Json::array(), paths = Json::array();
                unsigned windows = 0;
                for (unsigned i = 0; i < count; i++) {
                    values.push_back(slots[i].changes);
                    const auto &slot = slots[i];
                    // A helper launch alone is not evidence. Publish an engine
                    // only for an actual presentation on this bound track.
                    paths.push_back(!slot.ready || !slot.decoder     ? 0
                                    : !slot.decoder->accelerated()   ? 1
                                    : video::ArmDecoder::nativeArm() ? 3
                                                                     : 2);
                    sizes.push_back(slots[i].ready && slots[i].decoder ? slots[i].metrics.height : 0);
                    if (slots[i].window && slots[i].window->valid())
                        ++windows;
                }
                emit({{"op", "test-displays"},
                      {"serial", state.revision()},
                      {"mask", state.mask()},
                      {"counts", values},
                      {"sizes", sizes},
                      {"paths", paths},
                      {"windows", windows},
                      {"joined", bool(mosaic)},
                      {"micros",
                       std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch())
                           .count()}});
                sample = Clock::now() + 500ms;
            }
#endif
            if (key && !focused)
                emit({{"op", "focused"}});
            focused = key;
            if (policy)
                stats.publish(state, count, minimizedMask, pulse.rttMs());
            else
                demand.update(true, key, hidden, Clock::now(), [&](const auto &msg) { sendFrame(msg); });
        }
        if (!work) {
            std::array<HANDLE, 3> replies{};
            for (unsigned i = 0; i < count; i++)
                if (slots[i].decoder)
                    replies[i] = slots[i].decoder->completion();
            timer.wait(Clock::now() + 2ms, replies);
        }
    }
    // Destroy callbacks while their captured routing state still exists.
    active = false;
    cancelReports(0);
    for (auto &s : slots)
        s.decoder.reset();
    for (auto &s : slots)
        s.window.reset();
}
