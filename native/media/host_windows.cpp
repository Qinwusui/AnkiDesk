#include "channel_windows.hpp"
#include "../session/control.hpp"
#include "role_gate.hpp"
#include "agent_proof.hpp"
#include "video_metrics.hpp"
#include "host_encoder.hpp"
#include "frame_timer_windows.hpp"
#include "display_dc.hpp"
#ifdef AD_PATTERN_ONLY
#include "../tests/pattern_windows.hpp"
#else
#include "share_windows.hpp"
#include "control_windows.hpp"
#include "console_worker_windows.hpp"
#endif
namespace ctl = ad::control;
using auth::require;
struct Host : Channel {
    Host() : Channel(Mode::host) {}
    const char *stage = "negotiation";
#ifndef AD_PATTERN_ONLY
    ad::notice::Session notice;
    // Only act on UI requests on the owning media thread. This also keeps all
    // monitors in sync, and keeps a local pause across network recovery.
    bool serviceNotice(bool active, bool paused, auto inputGate) {
        bool changed = notice.active != active || notice.holding != (holding || paused) ||
                       notice.clipboard != exchange.automatic();
        if (active && !notice.active)
            notice.started = GetTickCount64();
        notice.active = active;
        notice.holding = holding || paused;
        notice.relay = usingRelay();
        notice.rtt = pulse.rttMs();
        if (std::exchange(notice.toggleInput, false) && active && !notice.holding && notice.control) {
            notice.paused = !notice.paused;
            if (!notice.paused && pulse.supported())
                pulse.rotateInput();
            inputGate(notice.paused);
            emit({{"op", "host-input"}, { "enabled", !notice.paused }});
            changed = true;
        }
        if (std::exchange(notice.toggleClipboard, false) && active && !notice.holding) {
            exchange.action({{"op", "clipboard-auto"}, { "enabled", !exchange.automatic() }});
            changed = true;
        }
        notice.clipboard = exchange.automatic();
        if (std::exchange(notice.transfers, false) && active && !notice.holding)
            emit({{"op", "host-transfers"}});
        return changed;
    }
#endif
    bool inputPaused() const {
#ifdef AD_PATTERN_ONLY
        return false;
#else
        return notice.paused;
#endif
    }
    ad::media::DisplayTrackSet displays;
    void displaySession(const Json &init, const ctl::Grant &proof, const std::string &mine,
                        const std::string &theirs);
    int track = -1;
    std::atomic_bool keyframe{true};
    std::atomic_uint availableKbps{0};
    std::atomic<ULONGLONG> lastEstimate{0};
    uint32_t base = randombytes_random();
    void sendFrame(std::string_view s) { send(auth::view(s)); }
    std::string readFrame() { return std::string(ctl::raw(receive())); }
    void negotiate(const Json &init, const std::string &mine, const std::string &theirs,
                   ad::control::VideoProfile limits) {
        int pc = connection();
        rtcTrackInit info{};
        info.direction = RTC_DIRECTION_SENDONLY;
        info.codec = RTC_CODEC_H264;
        info.payloadType = 96;
        info.ssrc = randombytes_random() | 1u;
        info.name = "desktop";
        info.mid = "video";
        info.msid = "screen";
        info.trackId = "desktop";
        info.profile = limits.height > 1080 || limits.fps > 30
                           ? "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e034"
                           : "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e028";
        track = rtcAddTrackEx(pc, &info);
        require(track >= 0);
        rtcSetUserPointer(track, this);
        rtcPacketizerInit cfg{};
        cfg.ssrc = info.ssrc;
        cfg.cname = info.name;
        cfg.payloadType = info.payloadType;
        cfg.clockRate = 90000;
        cfg.sequenceNumber = uint16_t(randombytes_random());
        cfg.timestamp = base;
        cfg.maxFragmentSize = 1100;
        cfg.nalSeparator = RTC_NAL_SEPARATOR_START_SEQUENCE;
        require(rtcSetH264Packetizer(track, &cfg) >= 0 && rtcChainRtcpSrReporter(track) >= 0 &&
                rtcChainRtcpNackResponder(track, 512) >= 0 && rtcChainPliHandler(track, [](int, void *p) {
                                                                  static_cast<Host *>(p)->keyframe = true;
                                                              }) >= 0);
        if (limits.mode)
            rtcChainRembHandler(track, [](int, unsigned bits, void *p) {
                auto *host = static_cast<Host *>(p);
                host->availableKbps = std::min(2000000u, bits / 1000);
                host->lastEstimate = GetTickCount64();
            });
        require(rtcSetLocalDescription(pc, "offer") >= 0);
        char sdp[65536]{};
        require(rtcGetLocalDescription(pc, sdp, sizeof(sdp)) > 0 &&
                auth::descriptionFingerprint(sdp, true) == mine);
        sendFrame(ctl::description(true, sdp));
        auto response = readFrame();
        std::string answer(ctl::readDescription(response, false, theirs));
        require(answer.find("a=recvonly") != answer.npos &&
                answer.find("a=rtpmap:96 H264/90000") != answer.npos);
        require(rtcSetRemoteDescription(pc, answer.c_str(), "answer") >= 0);
        rememberMedia(init, sdp, answer);
    }
    void run() {
        auto init = command(Clock::now() + 10s);
        require(init.at("op") == "start-view" && init.at("host").get<bool>());

        start(init);
        auto theirs = remote(true);
        auto mine = local(false);
        bool relay = connect(init.at("relay").get<bool>());
#ifndef AD_PATTERN_ONLY
        const bool serviceHost = init.value("serviceHost", false);
        {
            if (serviceHost) {
                init["hostDisplays"] = 1u;
            } else {
                auto avail = ad::display::WindowsDisplay::available();
                init["hostDisplays"] = std::clamp<unsigned>(unsigned(avail.size()), 1u, 3u);
            }
        }
#endif
        auto proof = proveDesktop(
            init, [&](const std::string &frame) { sendFrame(frame); }, [&] { return readFrame(); });
        require(alive());
        emit({{"op", "verified"}, {"relay", relay}});
        stage = "source";
        video::Platform platform;
        const bool control = init.value("allowControl", false);
        ctl::VideoProfile profile{init.at("maxHeight").get<unsigned>(), init.at("maxFps").get<unsigned>(),
                                  init.at("qualityMode").get<unsigned>()};
        require(profile.valid());
#ifndef AD_PATTERN_ONLY
        notice.peer = ad::fluent::wide(init.value("peerName", ""));
        notice.control = control;
        notice.clipboard = exchange.automatic();
        notice.relay = relay;
#endif
        if (init.value("displays", 1u) > 1) {
#ifndef AD_PATTERN_ONLY
            if (serviceHost)
                return;
#endif
            require(!profile.mode && profile.height == 1080 && profile.fps == 30);
            displaySession(init, proof, mine, theirs);
            return;
        }
#ifndef AD_PATTERN_ONLY
        if (serviceHost) {
            runServiceHost(init, proof, mine, theirs, profile, control);
            return;
        }
        auto displays = ad::display::WindowsDisplay::available();
        if (displays.empty()) {
            std::cerr << "host stop: no active display" << std::endl;
            return;
        }
        const auto display = std::move(displays.front());
#endif
        require(alive());
        releaseViewers(init);
        require(alive());
#ifdef AD_PATTERN_ONLY
        Share share(profile.width(), profile.height);
#else
        Share share(notice, profile, display);
        ad::input::WinSink sink(display.screen, display.desktop, display.monitor, display.count);
#endif
        ad::input::HostInput events(incoming);
        require(alive() && share.pump());
        const unsigned sourceWidth = share.width, sourceHeight = share.height;
        ctl::AdaptiveVideo adaptive(profile, sourceWidth, sourceHeight);
        adaptive.limitKbps(ctl::relayVideoKbps(init.value("budgetRelay", false)));
        ctl::QualitySample localLoad;
        auto target = adaptive.target();
        auto [initialWidth, initialHeight] = adaptive.extent(sourceWidth, sourceHeight);
        share.resize(initialWidth, initialHeight);
        auto encoder =
            std::make_unique<video::HostEncoder>(share.width, share.height, target.fps, target.kbps);
#ifdef AD_PATTERN_ONLY
        bool inputProbe = init.value("inputProbe", false);
#endif
        clipboardReady();
        sendFrame(proof.viewGrant(share.width, share.height, control));
        std::cerr << "granted" << std::endl;
        negotiate(init, mine, theirs, profile);
        std::cerr << "negotiated" << std::endl;
        pulse.start(proof.pulseSupported(), true, Clock::now());
        FrameTimer timer;
        t::Bytes pendingUnit;
        auto origin = Clock::now(), next = origin;
#ifdef AD_PATTERN_ONLY
        probe.authorized = inputProbe;
#endif
        ad::videoStats::Meter meter;
        ad::videoStats::Counters counts;
        counts.width = share.width;
        counts.height = share.height;
        counts.codec = "H264";
        unsigned tick = 0, fps = target.fps;
        bool active = false, pausedForHandoff = false;
        auto transmit = [&](t::View bytes) {
            auto elapsed =
                std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - origin).count();
            if (stoppedByPeer())
                return;
            require(share.pump() && alive() && !holding && !pausedForHandoff &&
                    rtcSetTrackRtpTimestamp(track, base + uint32_t(elapsed * 9 / 100)) >= 0);
            require(rtcSendMessage(track, reinterpret_cast<const char *>(bytes.data()), int(bytes.size())) >=
                    0);
            ++counts.frames;
            counts.bytes += bytes.size();
            if (!active) {
#ifdef AD_PATTERN_ONLY
                if (inputProbe)
                    events.start([&](const ad::input::Event &e, bool cleanup) {
                        if (cleanup)
                            return true;
                        auto frame = ad::input::encode(e);
                        probe.accept(frame.pointer, frame.bytes);
                        return !probe.invalid;
                    });
#else
                if (control)
                    events.start(std::ref(sink));
#endif
                beganSharing();
                emit({{"op", "active"}, {"control", control}, {"canPause", proof.pulseSupported()}});
                active = true;
            }
        };
        while (share.pump() && alive()) {
            stage = "control";
#ifdef AD_PATTERN_ONLY
            require(!probe.invalid);
            if (active && probe.ready())
                emit({{"op", "input-probe"}, {"commitParts", probe.commitParts()}});
#endif
            require(active || Clock::now() - origin < 20s);
            if (pending()) {
                auto message = readFrame();
                if (relayDescription(message))
                    continue;
                auto packet = ad::wire::single(message, 2);
                if (packet.tag == 11) {
                    pulseRead(packet.bytes, [] {});
                } else if (packet.tag == 8) {
                    require(ctl::explicitDisconnect(message));
                    break;
                } else {
                    require(active && packet.tag == 10);
                    auto report = ctl::readReport(packet.bytes, adaptive.enabled());
                    if (!holding && !pausedForHandoff && report.feedback &&
                        adaptive.update(Clock::now(), *report.feedback, localLoad, report.fps)) {
                        target = adaptive.target();
                        auto [width, height] = adaptive.extent(sourceWidth, sourceHeight);
                        if (share.width != width || share.height != height) {
                            auto replacement =
                                std::make_unique<video::HostEncoder>(width, height, target.fps, target.kbps);
                            share.resize(width, height);
                            encoder = std::move(replacement);
                            counts.width = width;
                            counts.height = height;
                            meter.reset();
                            localLoad = {};
                        }
                        keyframe = true;
#ifdef AD_PATTERN_ONLY
                        emit({{"op", "quality-step"}, {"height", target.height}, {"fps", target.fps}, {
                                  "kbps",
                                  target.kbps
                              }});
#endif
                    }
                    auto rate = std::min(target.fps, report.fps);
                    if (rate != fps) {
                        if (rate > fps)
                            keyframe = true;
                        fps = rate;
                        next = Clock::now();
#ifdef AD_PATTERN_ONLY
                        emit({{"op", "host-rate"}, { "fps", fps }});
#endif
                    }
                }
            }
            if (active) {
                stage = "heartbeat";
                if (!pulseTick([&](bool paused) {
                        if (paused || pauseForHandoff) {
                            events.stop();
                            encoder->interrupt();
                        } else {
                            if (!inputPaused())
                                events.resume();
                            next = Clock::now();
                            keyframe = true;
                        }
                    }))
                    break;
                serviceClipboard(active);
                if (pauseForHandoff != pausedForHandoff) {
                    pausedForHandoff = pauseForHandoff;
                    events.stop();
                    exchange.suspend(holding || pausedForHandoff);
                    encoder->interrupt();
                    if (!pausedForHandoff) {
                        pulse.rotateInput();
                        if (!holding && !inputPaused())
                            events.resume();
                        next = Clock::now();
                        keyframe = true;
                    }
                    emit({{"op", pausedForHandoff ? "handoff-paused" : "handoff-resumed"}});
                }
#ifndef AD_PATTERN_ONLY
                if (serviceNotice(active, pausedForHandoff, [&](bool pause) {
                        if (pause)
                            events.stop();
                        else
                            events.resume();
                    }))
                    share.refreshNotice();
#endif
                if (holding || pausedForHandoff) {
                    meter.reset();
                    adaptive.suspend();
                    Sleep(5);
                    continue;
                }
#ifdef AD_PATTERN_ONLY
                require(events.drain([&] { return alive(); }));
#else
                stage = "input";
                require(events.drain([&] { return alive() && share.pump(); }));
#endif
            }
            if (!active)
                serviceClipboard(false);
            if (active) {
                counts.rtt = pulse.rttMs();
                counts.implementation = encoder->implementation();
                counts.availableKbps =
                    GetTickCount64() - lastEstimate.load() < 4000 ? availableKbps.load() : 0;
                counts.codecMicros = encoder->codecMicros();
                if (auto sample = publishVideo(meter, counts)) {
#ifndef AD_PATTERN_ONLY
                    share.stats(sample->fps10, sample->kbps);
#endif
                    localLoad = *sample;
                    localLoad.busy = GetTickCount64() - lastInteraction.load() < 1500;
                }
            }
            if (!rtcIsOpen(track)) {
                Sleep(1);
                continue;
            }
            stage = "encoder";
            encoder->pump(transmit);
            if (Clock::now() < next) {
                // If the next capture is imminent, let it overlap the last
                // encode instead of holding up capture with packetization.
                if (next - Clock::now() > 6ms)
                    encoder->poll(transmit);
                timer.wait(next);
                continue;
            }
            next = std::max(next + std::chrono::microseconds(1000000 / fps), Clock::now());
            auto pixels = encoder->writable();
            stage = "capture";
            if (!share.next(tick++, keyframe.load(), pixels)) {
                stage = "encoder";
                encoder->poll(transmit);
                continue;
            }
            // Commit the next encode before packetizing the previous access
            // unit. Copy compressed bytes only; the shared output is reusable
            // as soon as submit signals the isolated codec companion.
            pendingUnit.clear();
            if (encoder->pending())
                encoder->poll([&](t::View bytes) { pendingUnit.assign(bytes.begin(), bytes.end()); }, 29);
            if (!alive() || !share.pump())
                break;
            stage = "submit";
            encoder->submit(pixels, keyframe.exchange(false), fps, target.kbps, transmit);
            if (!pendingUnit.empty()) {
                transmit(pendingUnit);
                SecureZeroMemory(pendingUnit.data(), pendingUnit.size());
            }
        }
    }
    void stop() {
        displays.close();
        if (track >= 0)
            rtcDeleteTrack(track);
        close();
    }
#ifndef AD_PATTERN_ONLY
    void runServiceHost(const Json &init, const ctl::Grant &proof, const std::string &mine,
                        const std::string &theirs, const ctl::VideoProfile &profile, bool control) {
        require(alive());
        releaseViewers(init);
        require(alive());
        ad::console::Bridge bridge;
        bridge.waitInitialDimensions(8s);
        unsigned sourceWidth = bridge.width(), sourceHeight = bridge.height();
        ctl::AdaptiveVideo adaptive(profile, sourceWidth, sourceHeight);
        adaptive.limitKbps(ctl::relayVideoKbps(init.value("budgetRelay", false)));
        ctl::QualitySample localLoad;
        auto target = adaptive.target();
        auto [initialWidth, initialHeight] = adaptive.extent(sourceWidth, sourceHeight);
        bridge.resize(initialWidth, initialHeight);
        auto encoder = std::make_unique<video::HostEncoder>(initialWidth, initialHeight, target.fps,
                                                            target.kbps);
        ad::input::HostInput events(incoming, /*allowSas=*/control);
        clipboardReady();
        sendFrame(proof.viewGrant(initialWidth, initialHeight, control, {}, control));
        std::cerr << "service-host granted" << std::endl;
        negotiate(init, mine, theirs, profile);
        std::cerr << "service-host negotiated" << std::endl;
        pulse.start(proof.pulseSupported(), true, Clock::now());
        FrameTimer timer;
        t::Bytes pendingUnit;
        auto origin = Clock::now(), next = origin;
        ad::videoStats::Meter meter;
        ad::videoStats::Counters counts;
        counts.width = initialWidth;
        counts.height = initialHeight;
        counts.codec = "H264";
        unsigned tick = 0, fps = target.fps;
        bool active = false, pausedForHandoff = false;
        auto transmit = [&](t::View bytes) {
            auto elapsed =
                std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - origin).count();
            if (stoppedByPeer())
                return;
            require(alive() && !holding && !pausedForHandoff &&
                    rtcSetTrackRtpTimestamp(track, base + uint32_t(elapsed * 9 / 100)) >= 0);
            require(rtcSendMessage(track, reinterpret_cast<const char *>(bytes.data()), int(bytes.size())) >=
                    0);
            ++counts.frames;
            counts.bytes += bytes.size();
            if (!active) {
                if (control)
                    events.start([&](const ad::input::Event &e, bool cleanup) {
                        return bridge.sendInput(e, cleanup);
                    });
                beganSharing();
                emit({{"op", "active"}, {"control", control}, {"canPause", proof.pulseSupported()}});
                active = true;
            }
        };
        while (alive()) {
            stage = "control";
            bridge.pump();
            require(active || Clock::now() - origin < 25s);
            if (pending()) {
                auto message = readFrame();
                if (relayDescription(message))
                    continue;
                auto packet = ad::wire::single(message, 2);
                if (packet.tag == 11) {
                    pulseRead(packet.bytes, [] {});
                } else if (packet.tag == 8) {
                    require(ctl::explicitDisconnect(message));
                    break;
                } else {
                    require(active && packet.tag == 10);
                    auto report = ctl::readReport(packet.bytes, adaptive.enabled());
                    if (!holding && !pausedForHandoff && report.feedback &&
                        adaptive.update(Clock::now(), *report.feedback, localLoad, report.fps)) {
                        target = adaptive.target();
                        auto [width, height] = adaptive.extent(sourceWidth, sourceHeight);
                        if (bridge.outputWidth() != width || bridge.outputHeight() != height) {
                            auto replacement =
                                std::make_unique<video::HostEncoder>(width, height, target.fps, target.kbps);
                            bridge.resize(width, height);
                            encoder = std::move(replacement);
                            counts.width = width;
                            counts.height = height;
                            meter.reset();
                            localLoad = {};
                        }
                        keyframe = true;
                    }
                    auto rate = std::min(target.fps, report.fps);
                    if (rate != fps) {
                        if (rate > fps)
                            keyframe = true;
                        fps = rate;
                        next = Clock::now();
                    }
                }
            }
            if (active) {
                stage = "heartbeat";
                if (!pulseTick([&](bool paused) {
                        if (paused || pauseForHandoff) {
                            events.stop();
                            encoder->interrupt();
                        } else {
                            events.resume();
                            next = Clock::now();
                            keyframe = true;
                        }
                    }))
                    break;
                serviceClipboard(active);
                if (pauseForHandoff != pausedForHandoff) {
                    pausedForHandoff = pauseForHandoff;
                    events.stop();
                    exchange.suspend(holding || pausedForHandoff);
                    encoder->interrupt();
                    if (!pausedForHandoff) {
                        pulse.rotateInput();
                        if (!holding)
                            events.resume();
                        next = Clock::now();
                        keyframe = true;
                    }
                    emit({{"op", pausedForHandoff ? "handoff-paused" : "handoff-resumed"}});
                }
                if (holding || pausedForHandoff) {
                    meter.reset();
                    adaptive.suspend();
                    Sleep(5);
                    continue;
                }
                stage = "input";
                require(events.drain([&] { return alive(); }));
            } else {
                serviceClipboard(false);
            }
            if (active) {
                counts.rtt = pulse.rttMs();
                counts.implementation = encoder->implementation();
                counts.availableKbps =
                    GetTickCount64() - lastEstimate.load() < 4000 ? availableKbps.load() : 0;
                counts.codecMicros = encoder->codecMicros();
                if (auto sample = publishVideo(meter, counts)) {
                    localLoad = *sample;
                    localLoad.busy = GetTickCount64() - lastInteraction.load() < 1500;
                }
            }
            if (!rtcIsOpen(track)) {
                Sleep(5);
                continue;
            }
            stage = "encoder";
            encoder->pump(transmit);
            if (Clock::now() < next) {
                if (next - Clock::now() > 6ms)
                    encoder->poll(transmit);
                timer.wait(next);
                continue;
            }
            next = std::max(next + std::chrono::microseconds(1000000 / fps), Clock::now());
            auto pixels = encoder->writable();
            stage = "capture";
            bool sizeChanged = false;
            if (!bridge.next(tick++, keyframe.load(), pixels, sizeChanged)) {
                if (sizeChanged) {
                    sourceWidth = bridge.width();
                    sourceHeight = bridge.height();
                    adaptive = ctl::AdaptiveVideo(profile, sourceWidth, sourceHeight);
                    adaptive.limitKbps(ctl::relayVideoKbps(init.value("budgetRelay", false)));
                    target = adaptive.target();
                    auto [newW, newH] = adaptive.extent(sourceWidth, sourceHeight);
                    bridge.resize(newW, newH);
                    encoder = std::make_unique<video::HostEncoder>(newW, newH, target.fps, target.kbps);
                    counts.width = newW;
                    counts.height = newH;
                    meter.reset();
                    localLoad = {};
                    fps = target.fps;
                    keyframe = true;
                    next = Clock::now();
                    continue;
                }
                stage = "encoder";
                encoder->poll(transmit);
                continue;
            }
            pendingUnit.clear();
            if (encoder->pending())
                encoder->poll([&](t::View bytes) { pendingUnit.assign(bytes.begin(), bytes.end()); }, 29);
            if (!alive())
                break;
            stage = "submit";
            encoder->submit(pixels, keyframe.exchange(false), fps, target.kbps, transmit);
            if (!pendingUnit.empty()) {
                transmit(pendingUnit);
                SecureZeroMemory(pendingUnit.data(), pendingUnit.size());
            }
        }
    }
#endif
};
#include "display_host_windows.hpp"
int main(int argc, char **argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--worker-info") {
#ifdef AD_PATTERN_ONLY
        puts("host-lab-pattern-only");
#else
        puts("host-direct-capture-unattended");
#endif
        return 0;
    }
#ifndef AD_PATTERN_ONLY
    if (argc == 3 && std::string_view(argv[1]) == "--console-worker") {
        if (sodium_init() < 0)
            return 64;
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        return ad::console::runWorker(argv[2]);
    }
#endif
    if (argc != 1 || sodium_init() < 0)
        return 64;
#ifndef AD_PATTERN_ONLY
    DWORD mySession = 0xFFFFFFFFu;
    const bool inSessionZero = ProcessIdToSessionId(GetCurrentProcessId(), &mySession) && mySession == 0;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!inSessionZero && !AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(),
                                                        DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        return 64;
#endif
    _setmode(_fileno(stdout), _O_BINARY);
    rtcInitLogger(RTC_LOG_NONE, [](rtcLogLevel, const char *) {});
    Host host;
    int status = 0;
    bool ownerClosed = false;
    const auto started = GetTickCount64();
    std::cerr << "host start utc_ms="
              << std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::system_clock::now().time_since_epoch())
                     .count()
              << std::endl;
    try {
        host.run();
    } catch (const std::exception &) {
        // A stop can win while submit/send/drain is in flight. The HostInput
        // destructor above has already released all locally owned keys.
        DWORD n = 0;
        if (!PeekNamedPipe(GetStdHandle(STD_INPUT_HANDLE), nullptr, 0, nullptr, &n, nullptr)) {
            auto error = GetLastError();
            ownerClosed = error == ERROR_BROKEN_PIPE || error == ERROR_PIPE_NOT_CONNECTED;
        }
        status = host.stoppedByPeer() || ownerClosed ? 0 : 3;
#ifdef AD_PATTERN_ONLY
        if (!ownerClosed)
            std::cerr << (status ? "worker failure" : "peer disconnect during submit") << std::endl;
#endif
    }
    // Bounded, non-sensitive diagnostics. Never log SDP, peer names,
    // clipboard contents, input events, file paths or exception text.
    std::cerr << "host end ms=" << GetTickCount64() - started << " stage=" << host.stage << " reason="
              << (ownerClosed            ? "agent-closed"
                  : host.stoppedByPeer() ? "peer"
                  : host.pulse.expired() ? "heartbeat-timeout"
                  : !host.alive()        ? "transport"
                  : status               ? "worker-error"
                                         : "local-stop")
              << std::endl;
    host.stop();
    rtcCleanup();
    try {
        emit({{"op", status ? "failed" : "stopped"}});
    } catch (...) {
        return 4;
    }
    return status;
}
