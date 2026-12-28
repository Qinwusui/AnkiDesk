#include "receiver_frames.hpp"
#include "../session/control.hpp"
#include "agent_proof.hpp"
#include "video_metrics.hpp"
#include "video_windows.hpp"
#include "vp8_windows.hpp"
#include "display_dc.hpp"
#include "viewer_decoder.hpp"
#include "frame_timer_windows.hpp"
namespace ctl = ad::control;
namespace wire = ad::wire;
using auth::require;
struct Viewer : Channel {
    Frames frames;
    std::array<Frames, ad::media::maxDisplays> screens;
    std::unique_ptr<ctl::DisplayTracks> layout;
    std::atomic_bool unexpectedTrack{false};
    void displaySession(const Json &init, ctl::Grant &proof, const std::string &mine,
                        const std::string &theirs, bool inputProbe);
    static void onDisplay(int pc, int tr, void *ctx) noexcept {
        auto &viewer = *static_cast<Viewer *>(static_cast<Channel *>(ctx));
        try {
            const auto i = ad::media::offeredSlot(tr, *viewer.layout);
            Frames::attach(pc, tr, &viewer.screens.at(i));
        } catch (...) {
            viewer.unexpectedTrack = true;
        }
    }
    bool adaptive = false, remb = false, highResolution = false;
    unsigned mode = 0;
    Viewer() : Channel(Mode::viewer) {}
    static void onTrack(int pc, int tr, void *ctx) noexcept {
        Frames::attach(pc, tr, &static_cast<Viewer *>(static_cast<Channel *>(ctx))->frames);
    }
    void sendFrame(std::string_view s) { send(auth::view(s)); }
    std::string readFrame() { return std::string(ctl::raw(receive())); }
    void negotiate(const Json &init, std::string_view mine, std::string_view theirs) {
        std::string offer;
        for (int i = 0; i < 12; ++i) {
            auto message = readFrame();
            if (wire::single(message, 2).tag == 7)
                continue;
            offer = ctl::readDescription(message, true, theirs);
            break;
        }
#ifdef AD_PATTERN_ONLY
        std::cerr << "offered h264 " << (offer.find(" H264/90000") != offer.npos) << " vp8 "
                  << (offer.find(" VP8/90000") != offer.npos) << std::endl;
#endif
        remb = (adaptive || highResolution) && offer.find(" goog-remb") != offer.npos;
        auto filtered = ad::media::receiveVideo(offer, frames.vp8, remb);
        if (!frames.vp8)
            frames.queue.protectReferences();
        int pc = connection();
        require(rtcSetTrackCallback(pc, onTrack) >= 0);
        require(rtcSetRemoteDescription(pc, filtered.c_str(), "offer") >= 0);
        require(!frames.invalid && frames.track >= 0);
        require(rtcSetLocalDescription(pc, "answer") >= 0);
        char buf[65536]{};
        require(rtcGetLocalDescription(pc, buf, sizeof(buf)) > 0);
        require(auth::descriptionFingerprint(buf, true) == mine);
        sendFrame(ctl::description(false, buf));
        rememberMedia(init, buf, offer, remb);
    }
    void show(bool inputProbe, bool granted, bool supportsDemand, bool accelerate, ad::input::KeyTarget target) {
        (void)inputProbe;
        (void)granted;
        video::Platform platform;
        video::Window window;
        std::unique_ptr<video::ViewerDecoder> h264;
        std::unique_ptr<video::VP8> vp8;
        if (frames.vp8)
            vp8 = std::make_unique<video::VP8>();
        else
            h264 = std::make_unique<video::ViewerDecoder>(window, accelerate);
        ctl::ReceiverBudget receiveRate(mode);
        ad::videoStats::Meter meter;
        ad::videoStats::Counters counts;
        counts.codec = frames.vp8 ? "VP8" : "H264";
        counts.implementation = frames.vp8 ? "libvpx" : "Media Foundation";
        auto end = Clock::now() + 12s, request = Clock::now();
#ifdef AD_PATTERN_ONLY
        int last = -1;
        unsigned changes = 0, drawn = 0, valid = 0, uhd = 0;
        bool reportedDecoder = false;
        unsigned resumedAt = 0;
#endif
#ifndef AD_PATTERN_ONLY
        bool focused = false, minimized = false;
#endif
        bool active = false;
        FrameTimer timer;
        auto submitted = Clock::time_point{};
        auto restoreBy = Clock::time_point::max();
        auto quarantine = [&] {
            videoUnavailable = true;
            if (active)
                exchange.suspend(true);
            meter.reset();
            if (restoreBy == Clock::time_point::max())
                restoreBy = Clock::now() + 12s;
        };
        while (window.pump() && alive()) {
            require(!frames.invalid && (active || Clock::now() < end) && Clock::now() < restoreBy);
#ifndef AD_PATTERN_ONLY
            const bool key = active && window.foreground();
            if (key && !focused)
                emit({{"op", "focused"}});
            focused = key;
            if (active && !holding && !disconnected) {
                const bool hidden = window.minimized();
                if (minimized && !hidden) {
                    frames.needKeyframe = true;
                    request = Clock::now();
                }
                minimized = hidden;
                demand.update(supportsDemand, key, hidden, Clock::now(),
                              [&](const auto &msg) { sendFrame(msg); });
            }
#endif
            if (serviceClipboard(active)) {
                window.focus();
#ifdef AD_PATTERN_ONLY
                emit({{"op", "focused"}});
#endif
            }
            if (pending()) {
                auto message = readFrame();
                if (relayDescription(message))
                    continue;
                auto f = wire::single(message, 2);
                if (f.tag == 11)
                    pulseRead(f.bytes,
                              [&] { window.suspend(pulse.suspended() || videoUnavailable || (h264 && h264->restoring())); });
                else
                    require(f.tag == 7 || f.tag == 9);
            }
            if (active) {
                if (!pulseTick([&](bool paused) {
                        const bool restoring = videoUnavailable || (h264 && h264->restoring());
                        window.suspend(paused || restoring);
                        if (!paused) {
                            if (videoUnavailable && restoreBy == Clock::time_point::max())
                                restoreBy = Clock::now() + 12s;
                            frames.needKeyframe = true;
                            request = Clock::now();
                        }
                    }))
                    break;
                if (holding) {
                    meter.reset();
                    if (h264 && h264->busy()) {
                        // No old surface or pending reply may cross a transport epoch.
                        window.releaseTile(0);
                        h264.reset();
                        h264 = std::make_unique<video::ViewerDecoder>(window, accelerate);
                        videoUnavailable = true;
                    }
                    if (!frames.vp8) {
                        std::lock_guard guard(frames.mutex);
                        frames.queue.resetForDisplay();
                        frames.waitingForIdr = true;
                    } else
                        frames.pop();
                    Sleep(5);
                    continue;
                }
            }
            if ((!active || frames.needKeyframe || frames.waitingForIdr || (h264 && h264->restoring())) &&
                Clock::now() >= request) {
                frames.needKeyframe = false;
                rtcRequestKeyframe(frames.track);
                request = Clock::now() + 1s;
            }
            if (active) {
                counts.bytes = frames.bytes.load();
                counts.rtt = pulse.rttMs();
                counts.overloaded = frames.overloaded.load();
                counts.jitterMs = frames.jitterMs.load();
                if (auto sample = h264 && h264->restoring() ? std::nullopt : publishVideo(meter, counts)) {
                    frames.overloaded = false;
#ifndef AD_PATTERN_ONLY
                    {
                        std::string summary = std::to_string(counts.height) + "p " +
                                              std::to_string(int(sample->fps10 / 10)) + "fps";
                        if (counts.rtt >= 0)
                            summary += " · " + std::to_string(counts.rtt) + "ms";
                        window.setStatusText(summary);
                    }
#endif
                    if (supportsDemand && (adaptive || remb) && !disconnected) {
#ifdef AD_PATTERN_ONLY
                        if (pressureFixture)
                            sample->lossPermille = 90;
                        const bool inFront = true, hidden = false;
#else
                        const bool inFront = key, hidden = minimized;
#endif
                        if (remb) {
                            const auto kbps = receiveRate.observe(*sample, inFront && !hidden);
                            if (rtcRequestBitrate(frames.track, kbps * 1000) < 0)
                                remb = false;
                        }
                        if (adaptive)
                            demand.report(inFront, hidden, *sample, Clock::now(),
                                          [&](const auto &message) { sendFrame(message); });
                    }
                }
            }
            const bool polling = h264 && h264->busy();
            if (polling && h264->quarantine())
                quarantine();
            auto frame = polling ? t::Bytes{} : frames.pop();
            if (!polling) {
                if (frame.empty()) {
                    Sleep(4);
                    continue;
                }
                submitted = Clock::now();
            }
            auto presented = [&](UINT w, UINT h, uint32_t marker) {
                (void)marker;
                ++counts.frames;
                counts.width = w;
                counts.height = h;
                if (h264) {
                    counts.implementation = h264->implementation();
                    if (h264->restored() || videoUnavailable) {
                        require(!holding && alive());
                        window.suspend(false);
                        videoUnavailable = false;
                        if (active)
                            exchange.suspend(false);
                        restoreBy = Clock::time_point::max();
                        meter.reset();
                        std::cerr << (h264->accelerated() ? "decoder hardware resumed" : "decoder software resumed")
                                  << std::endl;
#ifdef AD_PATTERN_ONLY
                        reportedDecoder = false;
                        resumedAt = changes;
                        last = -1;
#endif
                    }
                }
                if (!active) {
#ifndef AD_PATTERN_ONLY
                    window.setDropFiles([](const std::vector<std::string> &paths) {
                        emit({{"op", "drop-files"}, {"paths", paths}});
                    });
                    window.setClipboardToggle([this](bool enabled) {
                        exchange.action({{"op", "clipboard-auto"}, {"enabled", enabled}});
                    }, true);
                    window.setPaste([] { emit({{"op", "paste-request"}}); });
                    if (granted)
                        window.enableControl([this](const auto &frame) { return sendInput(frame); }, target);
#endif
                    emit({{"op", "active"}, {"control", granted}, {"videoDemand", supportsDemand}});
                    active = true;
#ifdef AD_PATTERN_ONLY
                    if (inputProbe)
                        sendProbe(false, target);
#endif
                }
#ifdef AD_PATTERN_ONLY
                if (w >= 80 && h >= 80) {
                    const bool gpu = h264 && counts.implementation != "Media Foundation";
                    if (!reportedDecoder) {
                        std::cerr << "decoder " << counts.implementation << std::endl;
                        reportedDecoder = true;
                    }
                    int y = gpu ? int(marker) : window.marker;
                    if (++drawn <= 4 || drawn % 30 == 0)
                        std::cerr << "drawn " << drawn << " changes " << changes << std::endl;
                    if (!gpu || (marker && marker <= 4096))
                        ++valid;
                    if (gpu ? marker && marker <= 4096 && y != last : std::abs(y - last) > 6) {
                        last = y;
                        if (w == 3840 && h == 2160)
                            ++uhd;
                        ++changes;
                        if (resumedAt && changes == resumedAt + 60)
                            std::cerr << "lab decoder fresh 60" << std::endl;
                        if (changes % 15 == 0) {
                            auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                                          Clock::now().time_since_epoch())
                                          .count();
                            emit({{"op", "frame"},
                                  {"count", changes},
                                  {"draws", drawn},
                                  {"valid", valid},
                                  {"unique", changes},
                                  {"uhd", uhd},
                                  { "micros",
                                    us }});
                        }
                    }
                }
#endif
            };
            auto render = [&](BYTE *p, BYTE *uv, UINT w, UINT h, UINT pitch) {
                if (window.draw(p, uv, w, h, pitch))
                    presented(w, h, 0);
            };
            if (vp8) {
                if (!vp8->push(frame, render))
                    frames.needKeyframe = true;
            } else {
                const bool accelerated = h264->accelerated();
                bool accepted = h264->push(frame, render, presented);
                if (h264->busy()) {
                    timer.wait(Clock::now() + 4ms, {h264->completion()});
                    continue;
                }
                if (!accepted)
                    frames.needKeyframe = true;
                if (!accepted && accelerated && h264->restoring() && (polling || !h264->accelerated())) {
                    // A fallback never accepts queued dependent pictures or
                    // permits interaction with the last frozen surface.
                    {
                        std::lock_guard guard(frames.mutex);
                        frames.queue.resetForDisplay();
                        frames.waitingForIdr = true;
                    }
                    quarantine();
                    request = Clock::now();
                }
            }
            counts.codecMicros +=
                std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - submitted).count();
        }
    }
    void run() {
        auto init = command(Clock::now() + 10s);
        require(init.at("op") == "start-view" && !init.at("host").get<bool>());

        start(init);
        auto mine = local(true);
        auto theirs = remote(false);
        bool relay = connect(init.at("relay").get<bool>());
        auto proof = proveDesktop(
            init, [&](const std::string &frame) { sendFrame(frame); }, [&] { return readFrame(); });
        require(alive());
        emit({{"op", "verified"}, {"relay", relay}});
        deadline = 52s;
        bool inputProbe = false;
#ifdef AD_PATTERN_ONLY
        inputProbe = init.value("inputProbe", false);
#endif
        if (init.value("displays", 1u) > 1) {
            require(!init.value("mobile", false) && init.at("qualityMode") == 0 &&
                    init.at("maxHeight") == 1080 && init.at("maxFps") == 30);
            displaySession(init, proof, mine, theirs, inputProbe);
            return;
        }
        bool remoteInput = proof.verifyServer(readFrame());
        mode = init.at("qualityMode").get<unsigned>();
        adaptive = mode != 0;
        highResolution = !init.value("mobile", false) && init.at("maxHeight").get<unsigned>() > 1080;
        demand.start(init.at("maxFps").get<unsigned>());
        require(!inputProbe || remoteInput);
        require(proof.verified() && alive());
        std::cerr << "granted" << std::endl;
        negotiate(init, mine, theirs);
        std::cerr << "negotiated" << std::endl;
        clipboardReady();
        pulse.start(proof.pulseSupported(), false, Clock::now());
        const bool android = init.value("mobile", false);
        // An authorized H.264 desktop stream benefits from accelerated
        // decoding even when its negotiated ceiling is 1080p or less. Keep
        // this separate from the REMB policy and the Android/VP8 paths.
        show(inputProbe, remoteInput, proof.demandSupported(), !android,
             ad::input::keyTarget(android, init.value("peerMac", false), proof.navigationAllowed(android),
                                  proof.secureAttentionAllowed()));
    }
    void stop() {
        for (auto &s : screens) {
            s.invalid = true;
            if (s.track >= 0)
                rtcDeleteTrack(s.track);
        }
        frames.invalid = true;
        if (frames.track >= 0)
            rtcDeleteTrack(frames.track);
        close();
    }
};
#include "display_viewer_windows.hpp"
int main(int argc, char **argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--worker-info") {
#ifdef AD_PATTERN_ONLY
        puts("view-lab-h264");
#else
        puts("viewer-focus-gated-h264-vp8");
#endif
        return 0;
    }
    if (argc != 1 || sodium_init() < 0)
        return 64;
#ifndef AD_PATTERN_ONLY
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(),
                                      DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        return 64;
#endif
    _setmode(_fileno(stdout), _O_BINARY);
    rtcInitLogger(RTC_LOG_NONE, [](rtcLogLevel, const char *) {});
    Viewer viewer;
    int status = 0;
    try {
        viewer.run();
    } catch (const std::exception &) {
        status = 3;
    }
    viewer.stop();
    rtcCleanup();
    try {
        emit({{"op", status ? "failed" : "stopped"}});
    } catch (...) {
        return 4;
    }
    return status;
}
