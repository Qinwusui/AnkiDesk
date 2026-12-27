#pragma once
#include "display_queue.hpp"
#include "arm_decoder.hpp"
#include "composition_decoder.hpp"
#include "video_windows.hpp"
namespace video {
// A failed accelerated path must restart at a new H.264 random-access point.
// Each approved H.264 track has its own decoder. No helper is launched
// before authorization or for an unselected track or VP8.
class ViewerDecoder {
    Window &window;
    const unsigned tile;
    const bool indexed;
    std::unique_ptr<ArmDecoder> arm;
    ipc::Handle surface;
    std::unique_ptr<DecoderOutput> output;
    std::unique_ptr<Decoder> decoder;
    unsigned noOutput = 0;
    bool waiting = false, recovering = false, draining = false, detached = false;
    void fallback() {
        window.suspend(true);
        window.detachComposition(tile);
        arm.reset();
        output.reset();
        decoder.reset();
        decoder = std::make_unique<Decoder>();
        draining = detached = false;
        waiting = recovering = true;
        std::cerr << "decoder software fallback" << std::endl;
    }

  public:
    ViewerDecoder(Window &window, bool accelerated, unsigned tile = 0, bool indexed = false)
        : window(window), tile(tile), indexed(indexed) {
        if (accelerated) {
            try {
                if (ArmDecoder::nativeArm()) {
                    arm = std::make_unique<ArmDecoder>(indexed ? 1920 : 3840, indexed ? 1080 : 2160);
                    window.attachComposition(arm->output(), tile);
                } else {
                    auto dev = window.videoDevice();
                    t::require(dev != nullptr);
                    check(DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS, nullptr,
                                                          &surface.value));
                    decoder = std::make_unique<Decoder>(dev);
                    output = std::make_unique<DecoderOutput>(surface.value, dev);
                    window.attachComposition(surface.value, tile);
                }
                return;
            } catch (const std::exception &) {
                fallback();
                return;
            }
        }
        decoder = std::make_unique<Decoder>();
    }
    bool restoring() const { return recovering; }
    bool accelerated() const { return arm || output; }
    bool restored() { return std::exchange(recovering, false); }
    const char *implementation() const {
        return arm ? "arm64 hardware" : output ? "hardware" : "Media Foundation";
    }
    bool busy() const { return arm && arm->busy(); }
    HANDLE completion() const { return arm ? arm->completion() : nullptr; }
    // Single-screen polling also keeps the local window, heartbeat, and stop
    // request responsive while the native helper owns the compressed frame.
    bool quarantine() {
        if (!busy() || indexed || draining || arm->state(true) == decode::Flight::State::pending)
            return false;
        draining = recovering = true;
#ifdef AD_PATTERN_ONLY
        arm->trace("quarantine");
#endif
        window.suspend(true);
        // The helper presents into a shared surface, not a CPU output buffer.
        // Hide it before accepting any delayed reply. Reattach only on a fresh
        // frame after the IDR gate, never merely on IPC completion.
        window.detachComposition(tile);
        detached = true;
#ifdef AD_PATTERN_ONLY
        std::cerr << "decoder quarantine" << std::endl;
#endif
        return true;
    }
    // Caller must poll the outstanding job before removing its next access unit.
    bool push(t::View bytes, auto cpu, auto gpu) {
        const bool polling = busy();
        t::require(polling == bytes.empty());
        if (waiting && !ad::media::containsIDR(bytes))
            return false;
        if (waiting)
            std::cerr << "decoder new IDR" << std::endl;
        waiting = false;
        if (!arm && !output) {
            decoder->push(bytes, cpu);
            return true;
        }
        const bool hidden = window.minimized();
        struct Draw {
            UINT width, height;
            uint32_t marker;
        };
        std::array<Draw, decode::burst> displays{};
        unsigned n = 0;
        auto drawn = [&](UINT w, UINT h, uint32_t marker) {
            t::require(n < displays.size() && decode::dimensions(w, h));
            displays[n++] = {w, h, marker};
        };
        try {
            if (arm) {
                if (!polling) {
                    arm->submit(bytes, hidden);
                    return true;
                }
                if (!arm->poll(drawn, !indexed))
                    return true;
                if (draining) {
                    // Never present a quarantined reply or reuse its references.
                    // The caller will flush the queue and solicit a new IDR.
                    draining = false;
                    waiting = true;
                    noOutput = 0;
#ifdef AD_PATTERN_ONLY
                    std::cerr << "decoder late reply discarded" << std::endl;
#endif
                    return false;
                }
            } else
                decoder->pushSurface(bytes, [&](const Surface &frame) {
                    if (hidden)
                        return;
                    uint32_t marker = 0;
                    t::require(!indexed || (frame.width() <= 1920 && frame.height() <= 1080));
                    if (output->draw(frame, marker, indexed))
                        drawn(frame.width(), frame.height(), marker);
                });
            if (n || hidden)
                noOutput = 0;
            else if (++noOutput >= 32) {
#ifdef AD_PATTERN_ONLY
                std::cerr << "decoder fault output" << std::endl;
#endif
                throw std::runtime_error("no decoder output");
            }
            if (n && detached) {
                window.attachComposition(arm->output(), tile);
                detached = false;
            }
            if (n && !window.composed(displays[n - 1].width, displays[n - 1].height, tile))
                return true;
        } catch (const std::exception &) {
            fallback();
            return false;
        }
        // Keep local IPC, consent and input callbacks out of the codec catch.
        for (unsigned i = 0; i < n; i++)
            gpu(displays[i].width, displays[i].height, displays[i].marker);
        return true;
    }
};
} // namespace video
