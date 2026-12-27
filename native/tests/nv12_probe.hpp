#pragma once
#ifndef AD_PATTERN_ONLY
#error NV12 marker inspection is restricted to synthetic sources
#endif
#include "display_marker.hpp"
#include "marker_readback.hpp"
#include "../media/encode_shared.hpp"
namespace video {
// Read the header and complementary frame identifier only from this lab
// decoder's own submitted back buffer. Never sample the desktop or a window.
struct Nv12Probe {
    ComPtr<ID3D11Texture2D> staging;
    ComPtr<IDXGIDevice2> queue;
    ipc::Handle copied;
    fixture::MarkerReadback probe;
    std::optional<uint32_t> read(ID3D11Device *device, ID3D11DeviceContext *context,
                                 ID3D11Texture2D *source, bool indexed) {
        using decode::lab::step;
        using decode::lab::Step;
        if (!staging) {
            check(device->QueryInterface(IID_PPV_ARGS(&queue)));
            copied.set(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            D3D11_TEXTURE2D_DESC spec{};
            spec.Width = 640;
            spec.Height = 2;
            spec.MipLevels = spec.ArraySize = spec.SampleDesc.Count = 1;
            spec.Format = DXGI_FORMAT_NV12;
            spec.Usage = D3D11_USAGE_STAGING;
            spec.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            check(device->CreateTexture2D(&spec, nullptr, &staging));
        }
        D3D11_BOX rect{0, 32, 0, indexed ? 640u : 560u, 34, 1};
        D3D11_MAPPED_SUBRESOURCE data{};
        return probe.read(
            [] { return std::chrono::steady_clock::now(); },
            [&] {
                t::require(ResetEvent(copied.value));
                step(Step::markerCopy);
                context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source, 0, &rect);
                step(Step::markerFlush);
                // This event covers only the copy. A swap-chain Present is
                // still required before the inspected marker can count.
                check(queue->EnqueueSetEvent(copied.value));
            },
            [&] {
                step(Step::markerWait);
                DWORD status = WaitForSingleObject(copied.value, 0);
                if (status == WAIT_TIMEOUT)
                    return false;
                t::require(status == WAIT_OBJECT_0);
                step(Step::markerMap);
                auto hr = context->Map(staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &data);
                if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
                    return false;
                check(hr);
                return true;
            },
            [&] {
                step(Step::markerUnmap);
                context->Unmap(staging.Get(), 0);
            },
            [&] {
                t::require(data.pData && data.RowPitch >= rect.right);
                return fixture::displayMarker(static_cast<const BYTE *>(data.pData), indexed);
            },
            [&] {
                auto status = WaitForSingleObject(copied.value, 2);
                t::require(status == WAIT_OBJECT_0 || status == WAIT_TIMEOUT);
                if (status == WAIT_OBJECT_0)
                    SwitchToThread();
            });
    }
};
} // namespace video
