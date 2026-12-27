#pragma once
#include "decoder_windows.hpp"
#include <dxgi1_3.h>
#ifdef AD_PATTERN_ONLY
#include "../tests/nv12_probe.hpp"
#endif
namespace video {
// An NT composition surface does not require the x64 renderer and native
// decoder to use the same GPU adapter. The system compositor owns scaling.
class DecoderOutput {
#ifdef AD_PATTERN_ONLY
    Nv12Probe probe;
#endif
    HANDLE surface;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain1> swap;
    UINT width = 0, height = 0;
    void resize(UINT w, UINT h) {
        if (swap && w == width && h == height)
            return;
        t::require(decode::dimensions(w, h));
        if (swap) {
            check(swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG_YUV_VIDEO));
        } else {
            ComPtr<IDXGIDevice> dx;
            check(device.As(&dx));
            ComPtr<IDXGIAdapter> adapter;
            check(dx->GetAdapter(&adapter));
            ComPtr<IDXGIFactoryMedia> factory;
            check(adapter->GetParent(IID_PPV_ARGS(&factory)));
            DXGI_SWAP_CHAIN_DESC1 desc{};
            desc.Width = w;
            desc.Height = h;
            desc.BufferCount = 2;
            desc.Format = DXGI_FORMAT_NV12;
            desc.SampleDesc.Count = 1;
            desc.Scaling = DXGI_SCALING_STRETCH;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
            desc.Flags = DXGI_SWAP_CHAIN_FLAG_YUV_VIDEO;
            check(factory->CreateSwapChainForCompositionSurfaceHandle(device.Get(), surface, &desc, nullptr,
                                                                      &swap));
        }
        width = w;
        height = h;
    }

  public:
    DecoderOutput(HANDLE output, ID3D11Device *dev) : surface(output), device(dev) {
        dev->GetImmediateContext(&context);
    }
    bool draw(const Surface &frame, uint32_t &marker, bool indexed = false) {
        (void)indexed;
#ifdef AD_PATTERN_ONLY
        decode::lab::step(decode::lab::Step::resize);
#endif
        resize(frame.width(), frame.height());
        ComPtr<ID3D11Texture2D> buffer;
        check(swap->GetBuffer(0, IID_PPV_ARGS(&buffer)));
#ifdef AD_PATTERN_ONLY
        decode::lab::step(decode::lab::Step::copy);
#endif
        context->CopySubresourceRegion(buffer.Get(), 0, 0, 0, 0, frame.texture.Get(), frame.subresource,
                                       &frame.box);
        marker = 0;
#ifdef AD_PATTERN_ONLY
        if (width >= (indexed ? 640u : 560u) && height >= 34) {
            decode::lab::step(decode::lab::Step::readback);
            auto sample = probe.read(device.Get(), context.Get(), buffer.Get(), indexed);
            if (!sample)
                return false; // No verified readback: no presentation or frame credit.
            marker = *sample;
        }
        decode::lab::step(decode::lab::Step::present);
#endif
        // A full swap queue is backpressure, not a lost decoder. Never
        // count the unsubmitted frame or wait for the compositor to drain.
        auto hr = swap->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
            return false;
        check(hr);
#ifdef AD_PATTERN_ONLY
        decode::lab::step(decode::lab::Step::device);
#endif
        check(device->GetDeviceRemovedReason());
        return hr == S_OK;
    }
};
} // namespace video
