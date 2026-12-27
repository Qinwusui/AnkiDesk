#pragma once
#include <aom/aomcx.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>

namespace ad::media {
// The WebRTC SDK already links this libaom. Its C API lets us choose a
// constant real-time search preset for desktop edges, while WebRTC retains
// ownership of congestion control, packetization, transport and decoding.
class DesktopAv1 {
    aom_codec_ctx_t context{};
    aom_codec_enc_cfg_t cfg{};
    bool initialized = false;
    aom_image_t *image = nullptr;
    unsigned fps = 0;
    int64_t pts = 0;
    bool force = true, paused = false;

  public:
    DesktopAv1() = default;
    DesktopAv1(const DesktopAv1 &) = delete;
    DesktopAv1 &operator=(const DesktopAv1 &) = delete;
    ~DesktopAv1() { stop(); }
    void stop() {
        if (initialized)
            aom_codec_destroy(&context);
        if (image)
            aom_img_free(image);
        image = nullptr;
        initialized = false;
        context = {};
        pts = 0;
        force = true;
        paused = false;
    }
    bool start(unsigned width, unsigned height, unsigned cores, unsigned kbps, unsigned rate,
               unsigned maxQp) {
        stop();
        if (width < 16 || height < 16 || width > 3840 || height > 2160 || ((width | height) & 1) || !rate ||
            rate > 60 || !kbps || kbps > 40000 ||
            aom_codec_enc_config_default(aom_codec_av1_cx(), &cfg, AOM_USAGE_REALTIME) != AOM_CODEC_OK)
            return false;
        cfg.g_w = width;
        cfg.g_h = height;
        cfg.g_threads = std::clamp(cores, 1u, width * height > 1280 * 720 ? 8u : 4u);
        cfg.g_timebase = {1, 90000};
        cfg.g_lag_in_frames = 0;
        cfg.kf_mode = AOM_KF_DISABLED;
        cfg.rc_end_usage = AOM_CBR;
        cfg.rc_min_quantizer = 10;
        cfg.rc_max_quantizer = maxQp >= 10 && maxQp <= 63 ? maxQp : 56;
        cfg.rc_target_bitrate = kbps;
        cfg.rc_buf_initial_sz = cfg.rc_buf_optimal_sz = 600;
        cfg.rc_buf_sz = 1000;
        cfg.rc_dropframe_thresh = 0;
        fps = rate;
        if (aom_codec_enc_init(&context, aom_codec_av1_cx(), &cfg, 0) != AOM_CODEC_OK)
            return false;
        initialized = true;
        image = aom_img_alloc(nullptr, AOM_IMG_FMT_I420, width, height, 32);
        // High-speed RTC presets lost alternating high-contrast edges even
        // when every frame decoded. Keep screen-content tools and speed 8
        // together, including after rate changes. No special test-frame path.
        if (!image || AOM_CODEC_CONTROL_TYPECHECKED(&context, AOME_SET_CPUUSED, 8) ||
            AOM_CODEC_CONTROL_TYPECHECKED(&context, AV1E_SET_ROW_MT, 1u) ||
            AOM_CODEC_CONTROL_TYPECHECKED(&context, AV1E_SET_AUTO_TILES, 1u) ||
            AOM_CODEC_CONTROL_TYPECHECKED(&context, AV1E_SET_AQ_MODE, 3u) ||
            AOM_CODEC_CONTROL_TYPECHECKED(&context, AV1E_SET_ENABLE_TPL_MODEL, 0u) ||
            AOM_CODEC_CONTROL_TYPECHECKED(&context, AV1E_SET_ENABLE_ORDER_HINT, 0) ||
            AOM_CODEC_CONTROL_TYPECHECKED(&context, AV1E_SET_ENABLE_PALETTE, 1) ||
            AOM_CODEC_CONTROL_TYPECHECKED(&context, AV1E_SET_TUNE_CONTENT, AOM_CONTENT_SCREEN) ||
            AOM_CODEC_CONTROL_TYPECHECKED(&context, AV1E_SET_MAX_REFERENCE_FRAMES, 3)) {
            stop();
            return false;
        }
        return true;
    }
    bool rate(unsigned kbps, unsigned frames) {
        if (!initialized || kbps > 40000 || frames > 60)
            return false;
        if (!kbps) {
            paused = true;
            return true;
        }
        if (frames)
            fps = frames;
        if (paused)
            force = true;
        paused = false;
        if (kbps == cfg.rc_target_bitrate)
            return true;
        auto next = cfg;
        next.rc_target_bitrate = kbps;
        if (aom_codec_enc_config_set(&context, &next) != AOM_CODEC_OK)
            return false;
        cfg = next;
        return true;
    }
    bool suspended() const { return paused; }
    struct Plane {
        const unsigned char *data;
        int stride;
    };
    bool encode(unsigned width, unsigned height, Plane y, Plane u, Plane v, bool key, auto send) {
        if (!initialized || paused || width != cfg.g_w || height != cfg.g_h)
            return false;
        // Validate all three planes before reading the first row. In particular,
        // never read Y if a chroma plane is absent or has an impossible stride.
        const Plane planes[] = {y, u, v};
        for (int n = 0; n < 3; n++) {
            if (!planes[n].data || planes[n].stride < int(width >> (n != 0)) || planes[n].stride > 65536)
                return false;
        }
        for (int n = 0; n < 3; n++) {
            const auto &src = planes[n];
            const auto columns = width >> (n != 0), rows = height >> (n != 0);
            for (unsigned row = 0; row < rows; ++row)
                memcpy(image->planes[n] + row * image->stride[n], src.data + row * src.stride, columns);
        }
        const unsigned duration = (90000 + fps / 2) / fps;
        const bool refresh = key || force;
        if (aom_codec_encode(&context, image, pts, duration, refresh ? AOM_EFLAG_FORCE_KF : 0) !=
            AOM_CODEC_OK)
            return false;
        pts += duration;
        // No lag or spatial layers: exactly one temporal unit per input.
        // The packet is borrowed until the next libaom call; consume it
        // synchronously, including the copy to WebRTC's owned NSData.
        int qp = -1;
        AOM_CODEC_CONTROL_TYPECHECKED(&context, AOME_GET_LAST_QUANTIZER, &qp);
        aom_codec_iter_t iter = nullptr;
        while (auto pkt = aom_codec_get_cx_data(&context, &iter)) {
            if (pkt->kind != AOM_CODEC_CX_FRAME_PKT)
                continue;
            const auto &frame = pkt->data.frame;
            const bool isKey = frame.flags & AOM_FRAME_IS_KEY;
            if (!frame.buf || !frame.sz || frame.sz > 8 * 1024 * 1024 || (refresh && !isKey))
                return false;
            force = false;
            return send(std::span(static_cast<const unsigned char *>(frame.buf), frame.sz), isKey, qp);
        }
        return false;
    }
};
} // namespace ad::media
