#pragma once
#include <vpx/vp8dx.h>
#include <vpx/vpx_decoder.h>
namespace video {
// Android software screen tracks may only offer VP8. Bound keyframe dimensions
// before allocation and convert planar chroma for the existing D3D11 pipeline.
class VP8 {
    vpx_codec_ctx_t codec{};
    bool ready = false;
    t::Bytes nv12;

  public:
    VP8() {
        vpx_codec_dec_cfg_t config{};
        config.threads = 1;
        t::require(vpx_codec_dec_init(&codec, vpx_codec_vp8_dx(), &config, 0) == VPX_CODEC_OK);
    }
    VP8(const VP8 &) = delete;
    ~VP8() { vpx_codec_destroy(&codec); }
    bool push(t::View data, auto render) {
        if (data.size() < 3)
            return false;
        bool key = (data[0] & 1) == 0;
        if (key) {
            vpx_codec_stream_info_t info{};
            info.sz = sizeof(info);
            if (vpx_codec_peek_stream_info(vpx_codec_vp8_dx(), data.data(), unsigned(data.size()), &info) !=
                VPX_CODEC_OK)
                return false;
            t::require(info.is_kf && info.w >= 2 && info.h >= 2 && info.w <= 4096 && info.h <= 4096 &&
                       !((info.w | info.h) & 1));
        } else if (!ready)
            return false;
        if (vpx_codec_decode(&codec, data.data(), unsigned(data.size()), nullptr, 0) != VPX_CODEC_OK) {
            ready = false;
            return false;
        }
        ready = true;
        vpx_codec_iter_t iter = nullptr;
        while (auto image = vpx_codec_get_frame(&codec, &iter)) {
            unsigned w = image->d_w, h = image->d_h;
            t::require(image->fmt == VPX_IMG_FMT_I420 && w >= 2 && h >= 2 && w <= 4096 && h <= 4096 &&
                       !((w | h) & 1));
            for (int i = 0; i < 3; i++)
                t::require(image->planes[i] && image->stride[i] >= int(i ? w / 2 : w));
            nv12.resize(w * h * 3 / 2);
            for (unsigned y = 0; y < h; ++y)
                memcpy(nv12.data() + w * y, image->planes[0] + y * image->stride[0], w);
            auto uv = nv12.data() + w * h;
            for (unsigned y = 0; y < h / 2; ++y) {
                auto u = image->planes[1] + y * image->stride[1], v = image->planes[2] + y * image->stride[2];
                for (unsigned x = 0; x < w / 2; ++x) {
                    uv[y * w + 2 * x] = u[x];
                    uv[y * w + 2 * x + 1] = v[x];
                }
            }
            render(nv12.data(), uv, w, h, w);
        }
        return true;
    }
};
} // namespace video
