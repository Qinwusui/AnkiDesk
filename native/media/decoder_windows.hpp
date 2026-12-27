#pragma once
#include "mf_windows.hpp"
#include "decode_shared.hpp"
#ifdef AD_PATTERN_ONLY
#include "../tests/decoder_progress.hpp"
#endif
#include <d3d10.h>
#include <d3d11_1.h>
namespace video {
struct Surface {
    ComPtr<ID3D11Texture2D> texture;
    UINT subresource = 0;
    D3D11_BOX box{};
    unsigned width() const { return box.right - box.left; }
    unsigned height() const { return box.bottom - box.top; }
};
// System H.264 MFT, compressed access units in Annex B, one NV12 frame per output.
class Decoder {
    ComPtr<IMFDXGIDeviceManager> manager;
    ComPtr<IMFTransform> decoder;
    ComPtr<IMFSample> outputSample;
    MFT_OUTPUT_STREAM_INFO info{};
    UINT32 width = 0, height = 0, pitch = 0;
    UINT visibleWidth = 0, visibleHeight = 0, left = 0, top = 0;
    LONGLONG time = 0;
    void negotiate() {
        outputSample.Reset();
        for (unsigned i = 0; i < 32; ++i) {
            ComPtr<IMFMediaType> type;
            check(decoder->GetOutputAvailableType(0, i, &type));
            GUID format{};
            check(type->GetGUID(MF_MT_SUBTYPE, &format));
            if (format != MFVideoFormat_NV12)
                continue;
            check(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height));
            t::require(width >= 2 && height >= 2 && width <= 4096 && height <= 4096 && !(width & 1) &&
                       !(height & 1));
            if (FAILED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &pitch)))
                pitch = width;
            t::require(pitch >= width && pitch <= 8192);
            // H.264 output may be padded to a macroblock boundary (1080 → 1088).
            // Chroma always begins after the *coded* luma rows, not the visible rows.
            visibleWidth = width;
            visibleHeight = height;
            left = top = 0;
            for (auto id : {MF_MT_MINIMUM_DISPLAY_APERTURE, MF_MT_GEOMETRIC_APERTURE}) {
                MFVideoArea area{};
                UINT32 size = 0;
                auto hr = type->GetBlob(id, reinterpret_cast<UINT8 *>(&area), sizeof(area), &size);
                if (hr == MF_E_ATTRIBUTENOTFOUND)
                    continue;
                check(hr);
                t::require(size == sizeof(area) && !area.OffsetX.fract && !area.OffsetY.fract);
                left = area.OffsetX.value;
                top = area.OffsetY.value;
                visibleWidth = area.Area.cx;
                visibleHeight = area.Area.cy;
                t::require(left < width && top < height && visibleWidth >= 2 && visibleHeight >= 2 &&
                           visibleWidth <= width - left && visibleHeight <= height - top &&
                           !((left | top | visibleWidth | visibleHeight) & 1));
                break;
            }
            check(decoder->SetOutputType(0, type.Get(), 0));
            check(decoder->GetOutputStreamInfo(0, &info));
            t::require(info.cbSize <= 64 * 1024 * 1024);
            return;
        }
        throw std::runtime_error("NV12 unavailable");
    }

  public:
    explicit Decoder(ID3D11Device *device = nullptr) {
        check(
            CoCreateInstance(CLSID_CMSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&decoder)));
        ComPtr<IMFAttributes> attributes;
        if (SUCCEEDED(decoder->GetAttributes(&attributes)))
            attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
        if (device) {
            UINT32 aware = 0;
            t::require(attributes && SUCCEEDED(attributes->GetUINT32(MF_SA_D3D11_AWARE, &aware)) && aware);
            ComPtr<ID3D11VideoDevice> video;
            check(device->QueryInterface(IID_PPV_ARGS(&video)));
            ComPtr<ID3D11DeviceContext> context;
            device->GetImmediateContext(&context);
            ComPtr<ID3D10Multithread> guard;
            check(context.As(&guard));
            guard->SetMultithreadProtected(TRUE);
            t::require(guard->GetMultithreadProtected());
            UINT token = 0;
            check(MFCreateDXGIDeviceManager(&token, &manager));
            check(manager->ResetDevice(device, token));
            check(decoder->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, ULONG_PTR(manager.Get())));
        }
        ComPtr<IMFMediaType> type;
        check(MFCreateMediaType(&type));
        check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
        check(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264));
        check(decoder->SetInputType(0, type.Get(), 0));
        negotiate();
        check(decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0));
        check(decoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
    }
    void push(t::View data, auto render) {
        t::require(!manager);
        process(data, render, [](const Surface &) { t::require(false); });
    }
    void pushSurface(t::View data, auto render) {
        t::require(manager != nullptr);
        process(data, [](BYTE *, BYTE *, UINT, UINT, UINT) { t::require(false); }, render);
    }

  private:
    void process(t::View data, auto render, auto surface) {
        t::require(!data.empty() && data.size() <= decode::limit);
        auto in = sample(DWORD(data.size()));
        ComPtr<IMFMediaBuffer> buf;
        check(in->GetBufferByIndex(0, &buf));
        BYTE *p = nullptr;
        check(buf->Lock(&p, nullptr, nullptr));
        memcpy(p, data.data(), data.size());
        check(buf->Unlock());
        check(buf->SetCurrentLength(DWORD(data.size())));
        check(in->SetSampleTime(time));
        check(in->SetSampleDuration(333333));
        time += 333333;
#ifdef AD_PATTERN_ONLY
        decode::lab::step(decode::lab::Step::input);
#endif
        check(decoder->ProcessInput(0, in.Get(), 0));
        for (unsigned i = 0; i < 32; i++) {
            ComPtr<IMFSample> out;
            if (!(info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)) {
                // A synchronous caller-owned sample remains valid only until
                // the callback returns. Reset it on media-type changes.
                if (!outputSample)
                    outputSample = sample(info.cbSize, info.cbAlignment);
                out = outputSample;
                check(out->DeleteAllItems());
                check(out->SetSampleFlags(0));
                ComPtr<IMFMediaBuffer> buffer;
                check(out->GetBufferByIndex(0, &buffer));
                check(buffer->SetCurrentLength(0));
            }
            MFT_OUTPUT_DATA_BUFFER result{};
            result.pSample = out.Get();
            DWORD flags = 0;
#ifdef AD_PATTERN_ONLY
            decode::lab::step(decode::lab::Step::output);
#endif
            auto hr = decoder->ProcessOutput(0, 1, &result, &flags);
            if (result.pEvents)
                result.pEvents->Release();
            if (!out && result.pSample)
                out.Attach(result.pSample);
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
                return;
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
                negotiate();
                continue;
            }
            check(hr);
            t::require(out && result.pSample == out.Get());
            ComPtr<IMFMediaBuffer> decoded;
            if (manager) {
#ifdef AD_PATTERN_ONLY
                decode::lab::step(decode::lab::Step::surface);
#endif
                check(out->GetBufferByIndex(0, &decoded));
                ComPtr<IMFDXGIBuffer> dx;
                check(decoded.As(&dx));
                Surface result;
                check(dx->GetResource(IID_PPV_ARGS(&result.texture)));
                check(dx->GetSubresourceIndex(&result.subresource));
                D3D11_TEXTURE2D_DESC spec{};
                result.texture->GetDesc(&spec);
                t::require(spec.Format == DXGI_FORMAT_NV12 && spec.MipLevels == 1 &&
                           spec.SampleDesc.Count == 1 && (spec.BindFlags & D3D11_BIND_DECODER) &&
                           result.subresource < spec.ArraySize && spec.Width >= width &&
                           spec.Height >= height && spec.Width <= 8192 && spec.Height <= 8192 &&
                           decode::dimensions(visibleWidth, visibleHeight));
                result.box = {left, top, 0, left + visibleWidth, top + visibleHeight, 1};
                surface(result);
                continue;
            }
            check(out->ConvertToContiguousBuffer(&decoded));
            DWORD n = 0;
            check(decoded->Lock(&p, nullptr, &n));
            struct Unlock {
                IMFMediaBuffer *buf;
                ~Unlock() { buf->Unlock(); }
            } unlock{decoded.Get()};
            t::require(n >= pitch * height * 3 / 2);
            render(p + top * pitch + left, p + (height + top / 2) * pitch + left, visibleWidth, visibleHeight,
                   pitch);
        }
        throw std::runtime_error("decoder stalled");
    }
};
} // namespace video
