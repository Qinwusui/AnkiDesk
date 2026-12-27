#pragma once
#include "display_windows.hpp"
#include "share_notice_windows.hpp"
// A capture is bound to one output and a live, visible local stop surface.
class Share {
    using Texture = video::ComPtr<ID3D11Texture2D>;
    video::ComPtr<ID3D11Device> device;
    video::ComPtr<ID3D11DeviceContext> context;
    video::ComPtr<IDXGIOutputDuplication> source;
    Texture staging;
    const ad::display::WindowsDisplay &display;
    ad::display::DesktopPixels sampling;
    ad::notice::Panel indicator;
    unsigned sourceW = 0, sourceH = 0;
    bool initialized = false, resizePending = false;
    DWORD waitForFrame = 12;
    ULONGLONG lastSubmit = 0;
  public:
    unsigned width = 0, height = 0;
    Share(ad::notice::Session &session, ad::control::VideoProfile profile,
          const ad::display::WindowsDisplay &approved, bool multiple = false)
        : display(approved), sampling(display.screen.w, display.screen.h, display.rotation) {
        if (multiple)
            waitForFrame = 0;
        t::require(display.current());
        sourceW = unsigned(display.screen.w);
        sourceH = unsigned(display.screen.h);
        auto size = profile.fit(sourceW, sourceH);
        width = size.first;
        height = size.second;
        t::require(width >= 16 && height >= 16);
        video::check(D3D11CreateDevice(display.adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                                       D3D11_SDK_VERSION, &device, nullptr, &context));
        t::require(indicator.open(session, display.monitor) && pump());
        video::check(display.output->DuplicateOutput(device.Get(), &source));
        DXGI_OUTDUPL_DESC desc{};
        source->GetDesc(&desc);
        t::require(display.orientation(desc.Rotation) == display.rotation &&
                   desc.ModeDesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM);
    }
    void stats(unsigned fps10, unsigned kbps) { indicator.update(width, height, fps10, kbps); }
    void refreshNotice() { indicator.refresh(); }
    bool pump() {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!indicator.visible()) {
            std::cerr << "host stop: notice unavailable" << std::endl;
            return false;
        }
        if (!display.current()) {
            std::cerr << "host stop: display no longer current" << std::endl;
            return false;
        }
        return true;
    }
    void resize(unsigned w, unsigned h) {
        t::require(w >= 16 && h >= 16 && w <= sourceW && h <= sourceH && w <= 3840 && h <= 2160 &&
                   !((w | h) & 1));
        if (w == width && h == height)
            return;
        width = w;
        height = h;
        resizePending = initialized;
    }
    // Resize the prior authorized texture on a static desktop. Do not keep
    // encoding it at full rate without a new present, except for a requested IDR.
    bool repeat(bool key, std::span<unsigned char> pixels) {
        if (!initialized)
            return false;
        if (!key && !resizePending && GetTickCount64() - lastSubmit < 1000)
            return false;
        readTexture(pixels);
        lastSubmit = GetTickCount64();
        return true;
    }
    void readTexture(std::span<unsigned char> pixels) {
        D3D11_MAPPED_SUBRESOURCE map{};
        video::check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map));
        struct Unmap {
            ID3D11DeviceContext *ctx;
            ID3D11Resource *texture;
            ~Unmap() { ctx->Unmap(texture, 0); }
        } guard{context.Get(), staging.Get()};
        t::require(map.pData && map.RowPitch >= sampling.textureWidth() * 4);
        sampling.nv12({static_cast<const BYTE *>(map.pData), size_t(map.RowPitch) * sampling.textureHeight()},
                      map.RowPitch, pixels, width, height);
        initialized = true;
        resizePending = false;
    }
    bool next(unsigned, bool key, std::span<unsigned char> pixels) {
        t::require(pixels.size() == size_t(width) * height * 3 / 2);
        DXGI_OUTDUPL_FRAME_INFO info{};
        video::ComPtr<IDXGIResource> frame;
        auto hr = source->AcquireNextFrame(waitForFrame, &info, &frame);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT)
            return repeat(key, pixels);
        video::check(hr);
        struct Release {
            IDXGIOutputDuplication *source;
            ~Release() { source->ReleaseFrame(); }
        } release{source.Get()};
        if (!info.LastPresentTime.QuadPart)
            return repeat(key, pixels);
        Texture texture;
        video::check(frame.As(&texture));
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        t::require(desc.Width == sampling.textureWidth() && desc.Height == sampling.textureHeight() &&
                   desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM);
        if (!staging) {
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = desc.MiscFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            video::check(device->CreateTexture2D(&desc, nullptr, &staging));
        }
        context->CopyResource(staging.Get(), texture.Get());
        readTexture(pixels);
        lastSubmit = GetTickCount64();
        return true;
    }
};
