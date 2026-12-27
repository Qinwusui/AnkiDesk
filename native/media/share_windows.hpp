#pragma once
#include "display_windows.hpp"
// Only the output explicitly approved with this session's local picker may
// start duplication. No fallback to a different monitor on topology change.
class Share {
    using Texture = video::ComPtr<ID3D11Texture2D>;
    video::ComPtr<ID3D11Device> device;
    video::ComPtr<ID3D11DeviceContext> context;
    video::ComPtr<IDXGIOutputDuplication> source;
    Texture staging;
    const ad::display::WindowsDisplay &display;
    ad::display::DesktopPixels sampling;
    HWND indicator = nullptr;
    unsigned sourceW = 0, sourceH = 0;
    bool initialized = false, resizePending = false;
    DWORD waitForFrame = 12;
    ULONGLONG lastSubmit = 0;
    static LRESULT CALLBACK handle(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_CLOSE || m == WM_DISPLAYCHANGE || (m == WM_COMMAND && LOWORD(w) == 1)) {
            DestroyWindow(h);
            return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }
    void startIndicator(bool control) {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = handle;
        wc.lpszClassName = L"AnkiDeskShareNotice";
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        t::require(RegisterClassW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS);
        const auto caption =
            std::wstring(control ? L"AnkiDesk · 键鼠控制中 · " : L"AnkiDesk · 只读共享 · ") + display.label();
        indicator = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, caption.c_str(), WS_CAPTION | WS_SYSMENU,
                                    display.screen.x + 16, display.screen.y + 16, 350, 92, nullptr, nullptr,
                                    wc.hInstance, nullptr);
        t::require(indicator);
        const UINT dpi = GetDpiForWindow(indicator);
        t::require(dpi > 0);
        auto px = [dpi](int value) { return MulDiv(value, dpi, 96); };
        RECT window{0, 0, px(336), px(52)};
        t::require(AdjustWindowRectExForDpi(&window, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_TOPMOST, dpi));
        t::require(SetWindowPos(indicator, HWND_TOPMOST, display.screen.x + px(16), display.screen.y + px(16),
                                window.right - window.left, window.bottom - window.top, SWP_NOACTIVATE));
        auto button =
            CreateWindowExW(0, L"BUTTON", L"停止共享", WS_VISIBLE | WS_CHILD | BS_DEFPUSHBUTTON, px(9), px(6),
                            px(318), px(38), indicator, reinterpret_cast<HMENU>(1), wc.hInstance, nullptr);
        t::require(button);
        ShowWindow(indicator, SW_SHOWNOACTIVATE);
        UpdateWindow(indicator);
    }

  public:
    unsigned width = 0, height = 0;
    Share(bool control, ad::control::VideoProfile profile, const ad::display::WindowsDisplay &approved,
          bool multiple = false)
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
        try {
            startIndicator(control);
            t::require(pump());
            video::check(display.output->DuplicateOutput(device.Get(), &source));
            DXGI_OUTDUPL_DESC desc{};
            source->GetDesc(&desc);
            t::require(display.orientation(desc.Rotation) == display.rotation &&
                       desc.ModeDesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM);
        } catch (...) {
            if (indicator && IsWindow(indicator))
                DestroyWindow(indicator);
            throw;
        }
    }
    ~Share() {
        if (indicator && IsWindow(indicator))
            DestroyWindow(indicator);
    }
    bool pump() {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return IsWindowVisible(indicator) && !IsIconic(indicator) && display.current();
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
