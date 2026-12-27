#pragma once
// Software H.264 for independent ARM64 display lanes. No remote codec selection,
// file paths, shared pointers or encoder-owned buffers cross the IPC boundary.
#include "encode_shared.hpp"
#include "encoder_rate.hpp"
#include <arm_neon.h>
#include <wels/codec_api.h>
#include <memory>
#include <span>
#include <vector>

namespace video {
class ScreenEncoder {
    struct Close {
        void operator()(ISVCEncoder *p) const {
            p->Uninitialize();
            WelsDestroySVCEncoder(p);
        }
    };
    std::unique_ptr<ISVCEncoder, Close> codec;
    const unsigned width, height, fps, bitrate;
    std::vector<unsigned char> chroma;
    uint64_t number = 0;

  public:
    ScreenEncoder(unsigned w, unsigned h, unsigned rate, unsigned kbps)
        : width(w), height(h), fps(rate), bitrate(kbps) {
        t::require(ipc::frameSize(w, h) && w >= 320 && h >= 180 && rate && rate <= 30);
        const auto bits = EncoderRate(kbps).bits(w, h, rate);
        chroma.resize(w * h / 2);
        ISVCEncoder *p = nullptr;
        t::require(WelsCreateSVCEncoder(&p) == 0 && p);
        codec.reset(p);
        int quiet = WELS_LOG_QUIET;
        t::require(codec->SetOption(ENCODER_OPTION_TRACE_LEVEL, &quiet) == 0);
        SEncParamExt spec{};
        t::require(codec->GetDefaultParams(&spec) == 0);
        // Real-time motion search has bounded work even after several GOPs
        // of scrolling. This is an encoder preset, not a capture source.
        spec.iUsageType = CAMERA_VIDEO_REAL_TIME;
        spec.bEnableBackgroundDetection = false;
        spec.iPicWidth = w;
        spec.iPicHeight = h;
        spec.fMaxFrameRate = float(rate);
        spec.iTargetBitrate = int(bits);
        spec.iMaxBitrate = int(bits);
        spec.iRCMode = RC_BITRATE_MODE;
        spec.iTemporalLayerNum = spec.iSpatialLayerNum = 1;
        spec.iComplexityMode = LOW_COMPLEXITY;
        spec.uiIntraPeriod = 60;
        spec.iNumRefFrame = 1;
        spec.bEnableFrameSkip = false;
        spec.bEnableLongTermReference = false;
        spec.bEnableAdaptiveQuant = false;
        spec.bEnableSceneChangeDetect = false;
        spec.bEnableDenoise = false;
        spec.iMultipleThreadIdc = 3;
        auto &layer = spec.sSpatialLayers[0];
        layer.iVideoWidth = w;
        layer.iVideoHeight = h;
        layer.fFrameRate = float(rate);
        layer.iSpatialBitrate = spec.iTargetBitrate;
        layer.iMaxSpatialBitrate = spec.iMaxBitrate;
        layer.uiProfileIdc = PRO_BASELINE;
        layer.uiLevelIdc = LEVEL_4_0;
        layer.sSliceArgument.uiSliceMode = SM_FIXEDSLCNUM_SLICE;
        layer.sSliceArgument.uiSliceNum = spec.iMultipleThreadIdc;
        t::require(codec->InitializeExt(&spec) == cmResultSuccess);
    }
    ~ScreenEncoder() { SecureZeroMemory(chroma.data(), chroma.size()); }
    bool matches(unsigned rate, unsigned kbps) const { return fps == rate && bitrate == kbps; }

    // The caller owns this slot until completion. Reuse the luma plane and
    // deinterleave only UV. Non-multiple-of-32 widths have a scalar tail.
    size_t encode(std::span<unsigned char> nv12, bool force, std::span<unsigned char> out) {
        const auto size = width * height;
        t::require(nv12.size() == size * 3 / 2 && out.size() <= ipc::outputLimit);
        SSourcePicture source{};
        source.iPicWidth = width;
        source.iPicHeight = height;
        source.iColorFormat = videoFormatI420;
        source.iStride[0] = width;
        source.iStride[1] = source.iStride[2] = width / 2;
        source.pData[0] = nv12.data();
        auto *u = source.pData[1] = chroma.data();
        auto *v = source.pData[2] = chroma.data() + size / 4;
        const auto *uv = nv12.data() + size;
        unsigned pos = 0;
        for (; pos + 16 <= size / 4; pos += 16) {
            const auto pair = vld2q_u8(uv + 2 * pos);
            vst1q_u8(u + pos, pair.val[0]);
            vst1q_u8(v + pos, pair.val[1]);
        }
        for (; pos < size / 4; pos++) {
            u[pos] = uv[pos * 2];
            v[pos] = uv[pos * 2 + 1];
        }
        const bool refresh = force || !number;
        source.uiTimeStamp = number++ * 1000 / fps;
        if (refresh)
            t::require(codec->ForceIntraFrame(true) == 0);
        SFrameBSInfo frame{};
        t::require(codec->EncodeFrame(&source, &frame) == cmResultSuccess && frame.iLayerNum > 0 &&
                   frame.iLayerNum <= MAX_LAYER_NUM_OF_FRAME && frame.iFrameSizeInBytes > 0 &&
                   size_t(frame.iFrameSizeInBytes) <= out.size());
        size_t written = 0;
        bool sps = false, pps = false, idr = false, slice = false;
        for (int i = 0; i < frame.iLayerNum; ++i) {
            const auto &layer = frame.sLayerInfo[i];
            t::require(layer.iNalCount > 0 && layer.iNalCount <= MAX_NAL_UNITS_IN_LAYER &&
                       layer.pNalLengthInByte && layer.pBsBuf);
            size_t bytes = 0;
            for (int j = 0; j < layer.iNalCount; ++j) {
                const int n = layer.pNalLengthInByte[j];
                t::require(n > 4 && size_t(n) <= size_t(frame.iFrameSizeInBytes) - written - bytes);
                const auto *nal = layer.pBsBuf + bytes;
                t::require(nal[0] == 0 && nal[1] == 0 && nal[2] == 0 && nal[3] == 1);
                const auto type = nal[4] & 31;
                sps |= type == 7;
                pps |= type == 8;
                idr |= type == 5;
                slice |= type == 1;
                bytes += n;
            }
            memcpy(out.data() + written, layer.pBsBuf, bytes);
            written += bytes;
        }
        t::require(written == size_t(frame.iFrameSizeInBytes) && (slice || idr) &&
                   (!refresh || (idr && sps && pps)));
        return written;
    }
};
} // namespace video
