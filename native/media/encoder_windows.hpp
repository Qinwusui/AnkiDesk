#pragma once
#include "mf_windows.hpp"
#include "encoder_events_windows.hpp"
#include "encoder_rate.hpp"
#include "encoder_output.hpp"
#include <codecapi.h>
#include <memory>
namespace video {
class Encoder {
    ComPtr<IMFTransform> encoder;
    ComPtr<ICodecAPI> codec;
    ComPtr<EncoderEvents> events;
    ComPtr<IMFActivate> activation;
    unsigned credits = 0, submitted = 0;
    bool hardwareActive = false;
    ComPtr<IMFSample> outputSample, inputSample;
    bool reusableInput = false;
    unsigned activeRate = 30;
    EncoderRate bitrate;
    ComPtr<ID3D11Device> d3d;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IMFDXGIDeviceManager> manager;
    EncoderOutput ready;
    struct Activations {
        IMFActivate **items = nullptr;
        UINT32 count = 0;
        ~Activations() {
            for (UINT32 i = 0; i < count; ++i)
                items[i]->Release();
            CoTaskMemFree(items);
        }
    };
    void release() {
        if (events)
            events->stop();
        events.Reset();
        codec.Reset();
        encoder.Reset();
        inputSample.Reset();
        outputSample.Reset();
        reusableInput = false;
        if (activation)
            activation->ShutdownObject();
        activation.Reset();
        manager.Reset();
        context.Reset();
        d3d.Reset();
        header.clear();
        ready.clear();
        credits = submitted = 0;
        info = {};
        hardwareActive = false;
    }
    bool chooseHardware() {
        Activations candidates;
        MFT_REGISTER_TYPE_INFO input{MFMediaType_Video, MFVideoFormat_NV12};
        MFT_REGISTER_TYPE_INFO output{MFMediaType_Video, MFVideoFormat_H264};
        if (FAILED(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
                             &input, &output, &candidates.items, &candidates.count)))
            return false;
        for (UINT32 i = 0; i < candidates.count && i < 4; i++) {
            try {
                activation = candidates.items[i];
                check(activation->ActivateObject(IID_PPV_ARGS(&encoder)));
                ComPtr<IMFAttributes> a;
                check(encoder->GetAttributes(&a));
                UINT32 async = 0;
                check(a->GetUINT32(MF_TRANSFORM_ASYNC, &async));
                t::require(async != 0);
                check(a->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE));
                events.Attach(new EncoderEvents);
                UINT32 aware = 0;
                if (SUCCEEDED(a->GetUINT32(MF_SA_D3D11_AWARE, &aware)) && aware) {
                    UINT reset = 0;
                    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                            D3D11_CREATE_DEVICE_VIDEO_SUPPORT |
                                                D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                            nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, &context));
                    check(MFCreateDXGIDeviceManager(&reset, &manager));
                    check(manager->ResetDevice(d3d.Get(), reset));
                    check(encoder->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, ULONG_PTR(manager.Get())));
                }
                configure();
                return true;
            } catch (const std::exception &) {
                release();
            }
        }
        return false;
    }
    void software() {
        release();
        check(
            CoCreateInstance(CLSID_CMSH264EncoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&encoder)));
        configure();
    }
    MFT_OUTPUT_STREAM_INFO info{};
    uint32_t width, height;
    LONGLONG clock = 0;
    t::Bytes header;
    ComPtr<IMFMediaType> type(const GUID &format) {
        ComPtr<IMFMediaType> t;
        check(MFCreateMediaType(&t));
        check(t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
        check(t->SetGUID(MF_MT_SUBTYPE, format));
        check(MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, width, height));
        check(MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, activeRate, 1));
        check(MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
        check(t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
        return t;
    }
    void tune(const GUID &id, ULONG value) {
        if (!codec)
            return;
        VARIANT v{};
        v.vt = VT_UI4;
        v.ulVal = value;
        codec->SetValue(&id, &v);
    }

    void configure() {
        encoder->QueryInterface(IID_ICodecAPI, reinterpret_cast<void **>(codec.GetAddressOf()));
        ComPtr<IMFAttributes> attributes;
        if (SUCCEEDED(encoder->GetAttributes(&attributes)))
            attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
        tune(CODECAPI_AVEncMPVGOPSize, 60);
#ifdef __aarch64__
        if (!events) {
            tune(CODECAPI_AVEncNumWorkerThreads, 8);
            tune(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
        }
#endif

        if (events && codec) {
            VARIANT v{};
            v.vt = VT_BOOL;
            v.boolVal = VARIANT_TRUE;
            codec->SetValue(&CODECAPI_AVLowLatencyMode, &v);
        }
        auto out = type(MFVideoFormat_H264);
        check(out->SetUINT32(MF_MT_AVG_BITRATE, bitrate.bits(width, height, activeRate)));
        check(out->SetUINT32(MF_MT_MPEG2_PROFILE, 66));
        check(encoder->SetOutputType(0, out.Get(), 0));
        auto in = type(MFVideoFormat_NV12);
        check(in->SetUINT32(MF_MT_DEFAULT_STRIDE, width));
        check(encoder->SetInputType(0, in.Get(), 0));
        check(encoder->GetOutputStreamInfo(0, &info));
        MFT_INPUT_STREAM_INFO inputInfo{};
        // A synchronous transform that explicitly promises not to retain the
        // input may reuse one sample. Otherwise keep per-submit ownership.
        reusableInput =
            !events && !manager && SUCCEEDED(encoder->GetInputStreamInfo(0, &inputInfo)) &&
            (inputInfo.dwFlags & MFT_INPUT_STREAM_DOES_NOT_ADDREF) &&
            !(inputInfo.dwFlags & (MFT_INPUT_STREAM_HOLDS_BUFFERS | MFT_INPUT_STREAM_PROCESSES_IN_PLACE));
        t::require(info.cbSize <= 32 * 1024 * 1024);
        ComPtr<IMFMediaType> configured;
        check(encoder->GetOutputCurrentType(0, &configured));
        UINT32 n = 0;
        if (SUCCEEDED(configured->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &n)) && n && n < 4096) {
            header.resize(n);
            check(configured->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, header.data(), n, nullptr));
        }
        if (events)
            events->start(encoder.Get());
        check(encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0));
        check(encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
    }
    void submit(t::View nv12, bool keyframe) {
        t::require(nv12.size() == width * height * 3 / 2);
        if (keyframe)
            tune(CODECAPI_AVEncVideoForceKeyFrame, 1);
        ComPtr<IMFSample> in;
        ComPtr<IMFMediaBuffer> buf;
        if (manager) {
            D3D11_TEXTURE2D_DESC spec{};
            spec.Width = width;
            spec.Height = height;
            spec.MipLevels = 1;
            spec.ArraySize = 1;
            spec.Format = DXGI_FORMAT_NV12;
            spec.SampleDesc.Count = 1;
            spec.Usage = D3D11_USAGE_DEFAULT;
            spec.BindFlags = D3D11_BIND_RENDER_TARGET;
            D3D11_SUBRESOURCE_DATA data{nv12.data(), width, DWORD(nv12.size())};
            ComPtr<ID3D11Texture2D> texture;
            check(d3d->CreateTexture2D(&spec, &data, &texture));
            check(MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), texture.Get(), 0, FALSE, &buf));
            check(MFCreateSample(&in));
            check(in->AddBuffer(buf.Get()));
        } else {
            if (reusableInput) {
                if (!inputSample)
                    inputSample = sample(DWORD(nv12.size()));
                in = inputSample;
                check(in->DeleteAllItems());
                check(in->SetSampleFlags(0));
            } else
                in = sample(DWORD(nv12.size()));
            check(in->GetBufferByIndex(0, &buf));
            BYTE *p = nullptr;
            check(buf->Lock(&p, nullptr, nullptr));
            memcpy(p, nv12.data(), nv12.size());
            check(buf->Unlock());
        }
        check(buf->SetCurrentLength(DWORD(nv12.size())));
        check(in->SetSampleTime(clock));
        const auto duration = 10000000LL / activeRate;
        check(in->SetSampleDuration(duration));
        clock += duration;
        check(encoder->ProcessInput(0, in.Get(), 0));
        ++submitted;
    }
    bool output() {
        BYTE *p = nullptr;
        ComPtr<IMFSample> out;
        if (!(info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)) {
            // A synchronous caller-owned output is copied into ready before
            // returning. Reuse its backing allocation even for NEED_MORE_INPUT.
            if (!events) {
                if (!outputSample)
                    outputSample = sample(info.cbSize, info.cbAlignment);
                out = outputSample;
                check(out->DeleteAllItems());
                check(out->SetSampleFlags(0));
                ComPtr<IMFMediaBuffer> buffer;
                check(out->GetBufferByIndex(0, &buffer));
                check(buffer->SetCurrentLength(0));
            } else
                out = sample(info.cbSize, info.cbAlignment);
        }
        MFT_OUTPUT_DATA_BUFFER result{};
        result.pSample = out.Get();
        DWORD status = 0;
        auto hr = encoder->ProcessOutput(0, 1, &result, &status);
        if (result.pEvents)
            result.pEvents->Release();
        if (!out && result.pSample)
            out.Attach(result.pSample);
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
            return false;
        check(hr);
        t::require(out && out.Get() == result.pSample);
        ComPtr<IMFMediaBuffer> bytes;
        check(out->ConvertToContiguousBuffer(&bytes));
        DWORD length = 0;
        check(bytes->Lock(&p, nullptr, &length));
        struct Unlock {
            IMFMediaBuffer *buffer;
            ~Unlock() { buffer->Unlock(); }
        } unlock{bytes.Get()};
        if (!length)
            return false;
        t::require(length < 4194304);
        bool sps = false, idr = false;
        for (unsigned j = 0; j + 3 < length; j++) {
            if (!p[j] && !p[j + 1] && p[j + 2] == 1) {
                sps |= (p[j + 3] & 31) == 7;
                idr |= (p[j + 3] & 31) == 5;
            }
        }
        ready.append({p, length}, !sps && idr ? t::View(header) : t::View{});
        if (submitted)
            --submitted;
        if (events) {
            // A transform that cannot produce Annex B is not a usable hardware path.
            t::require(length >= 4 && !p[0] && !p[1] && (p[2] == 1 || (!p[2] && p[3] == 1)));
            if (!hardwareActive) {
                t::require(idr && (sps || !header.empty()));
            }
            hardwareActive = true;
        }
        return true;
    }
    void pollEvents() {
        for (unsigned i = 0; i < 48; ++i) {
            MediaEventType kind{};
            if (!events->pop(kind))
                return;
            if (kind == METransformNeedInput) {
                t::require(credits < 32);
                ++credits;
            } else if (kind == METransformHaveOutput) {
                output();
            } else
                t::require(kind != MEError);
        }
    }
    void process(t::View nv12, bool keyframe) {
        if (!events) {
            submit(nv12, keyframe);
            for (unsigned i = 0; i < 16; ++i)
                if (!output())
                    return;
            throw std::runtime_error("encoder stalled");
        }
        // Keep UI, local Stop and input release responsive if a driver
        // advertises support but stalls after exhausting input credits.
        const auto until = GetTickCount64() + (hardwareActive ? 100 : 300);
        for (;;) {
            pollEvents();
            if (credits && submitted < 12)
                break;
            if (GetTickCount64() >= until)
                throw std::runtime_error("hardware encoder stalled");
            Sleep(1);
        }
        --credits;
        submit(nv12, keyframe);
        pollEvents();
    }

  public:
    Encoder(unsigned w, unsigned h, bool allowHardware = true, unsigned fps = 30, unsigned kbps = 0)
        : activeRate(fps), bitrate(kbps), width(w), height(h) {
        t::require(w >= 16 && h >= 16 && w <= 3840 && h <= 2160 && fps > 0 && fps <= 60 && !((w | h) & 1));
        if (!allowHardware || !chooseHardware())
            software();
    }
    Encoder(const Encoder &) = delete;
    ~Encoder() { release(); }

    void setRate(unsigned fps) {
        t::require(fps > 0 && fps <= 60);
        activeRate = fps;
    }
    void setBitrate(unsigned kbps) {
        bitrate.change(
            kbps, asynchronous(),
            [&](unsigned bits) {
                VARIANT v{};
                v.vt = VT_UI4;
                v.ulVal = bits;
                return codec && SUCCEEDED(codec->SetValue(&CODECAPI_AVEncCommonMeanBitRate, &v));
            },
            [&](bool retryHardware) {
                release();
                if (!retryHardware || !chooseHardware())
                    software();
            });
    }
    bool hardware() const { return hardwareActive; }
    bool asynchronous() const { return events.Get() != nullptr; }
    // The desktop may stop changing immediately after an input. Collect
    // completed MFT output without requiring another capture or input credit.
    bool pump(auto send) {
        if (!asynchronous())
            return true;
        return ready.pump([&] { pollEvents(); }, [&] { software(); }, send);
    }
    void push(t::View nv12, bool keyframe, auto send) {
        // Only encoder failures may fall back. A closed channel or a revoked
        // permission in the send callback must never trigger another encode.
        try {
            process(nv12, keyframe);
        } catch (const std::exception &) {
            if (!events)
                throw;

            software();
            process(nv12, true);
        }
        ready.deliver(send);
    }
};
} // namespace video
