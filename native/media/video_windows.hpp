#pragma once
#include "decoder_windows.hpp"
#include "composition_view.hpp"
#include <memory>
#include <array>
#include "viewport.hpp"
#include "stitched_display.hpp"
#include "viewer_windows.hpp"
#include "../ui/frame_windows.hpp"
#ifndef AD_PATTERN_ONLY
#include <shobjidl.h>
#include "window_placement_windows.hpp"
#endif
namespace video {
// The controller is opt-in and scoped to this window after a verified grant.
class Window {
    HWND hwnd = nullptr;
    ad::input::WinViewer remote;
    ad::display::Viewport geometry;
    std::shared_ptr<ad::display::StitchedDisplay> mosaic;
    unsigned tileCount = 1;
    std::unique_ptr<CompositionView> composition;
    struct Extent {
        UINT w = 0, h = 0;
    };
    std::array<Extent, 3> surfaces{};
    bool gpu = false;
    void updateComposition() {
        RECT rect{};
        if (!width || !height || !GetClientRect(hwnd, &rect) || rect.right <= 0 || rect.bottom <= 0 ||
            IsIconic(hwnd))
            return;
        if (screenW != UINT(rect.right) || screenH != UINT(rect.bottom)) {
            resize(rect.right, rect.bottom);
        }
        // One underlying swap chain supplies black gaps and any slots using
        // the software fallback. Repaint it when pan/zoom or layout changes.
        present();
        const auto canvas = geometry.rect();
        bool changed = false;
        for (unsigned i = 0; i < tileCount; i++) {
            const auto size = surfaces[i];
            if (!size.w)
                continue;
            auto dest = mosaic ? mosaic->area(i, canvas) : canvas;
            changed |= composition->update(i, dest, size.w, size.h);
        }
        if (changed)
            composition->commit();
        redraw = mappingDirty;
    }
    bool suspended = false;
    std::optional<unsigned> requested;
    static constexpr UINT firstScreen = 0xc100;
    unsigned choices = 0;
    ad::fluent::Frame chrome;
    HWND toolbar = nullptr;
    HMENU screenMenu = nullptr;
    bool toolbarExpanded = true, clipboardAutoOn = true, glass = false;
    ULONGLONG collapseAt = 0;
    std::function<void(const std::vector<std::string> &)> onDropFiles;
    std::function<void(bool)> onToggleClipboard;
    enum Tool { blank, status, screens, clip, files, keys, disconnect, toolCount };
    std::array<RECT, toolCount> buttons{};
    std::wstring statusText = L"连接中";
    Tool hover = blank, pressed = blank;
    Tool toolAt(POINT p) const {
        for (int i = screens; i < toolCount; ++i)
            if (PtInRect(&buttons[i], p))
                return Tool(i);
        return blank;
    }
    void drawToolbar(HDC dc) {
        RECT r{};
        GetClientRect(toolbar, &r);
        ad::fluent::Canvas c(toolbar, dc, r.right, r.bottom, glass);
        auto &t = c.color;
        if (!toolbarExpanded) {
            c.fill(r, t.card, 4, t.accent);
            return;
        }
        c.fill(r, t.card, 18, t.line);
        c.text(buttons[status], statusText, t.ink, 12, true, DT_CENTER);
        if (choices > 1)
            c.iconButton(buttons[screens], ad::fluent::IconKind::display, hover == screens);
        if (onToggleClipboard)
            c.iconButton(buttons[clip], ad::fluent::IconKind::clipboard, hover == clip, false, clipboardAutoOn);
        if (onDropFiles)
            c.iconButton(buttons[files], ad::fluent::IconKind::fileUp, hover == files);
        c.iconButton(buttons[keys], ad::fluent::IconKind::keys, hover == keys);
        c.iconButton(buttons[disconnect], ad::fluent::IconKind::disconnect, hover == disconnect, true);
    }
    void activateTool(Tool id) {
        POINT at{buttons[id].left, buttons[id].bottom + 6};
        ClientToScreen(toolbar, &at);
        if (id == screens || id == keys) {
            chrome.menu.open(hwnd, id == screens ? screenMenu : remote.shortcutMenu(), at);
        } else if (id == clip && onToggleClipboard) {
            clipboardAutoOn = !clipboardAutoOn;
            onToggleClipboard(clipboardAutoOn);
            InvalidateRect(toolbar, nullptr, FALSE);
        } else if (id == files)
            pickAndDropFiles();
        else if (id == disconnect)
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
        collapseAt = GetTickCount64() + 2500;
    }
    static LRESULT CALLBACK toolbarProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
        auto self = reinterpret_cast<Window *>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (!self)
            return DefWindowProcW(h, msg, w, l);
        switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return 1;
        case WM_PRINTCLIENT:
            self->drawToolbar(reinterpret_cast<HDC>(w));
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            auto dc = BeginPaint(h, &ps);
            self->drawToolbar(dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE: {
            auto next = msg == WM_MOUSELEAVE ? blank : self->toolAt(ad::fluent::point(l));
            if (self->hover != next) {
                self->hover = next;
                if (next != blank)
                    ad::fluent::trackLeave(h);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONDOWN:
            if (!self->toolbarExpanded)
                self->expandToolbar();
            else {
                self->pressed = self->toolAt(ad::fluent::point(l));
                SetCapture(h);
            }
            return 0;
        case WM_CAPTURECHANGED:
            self->pressed = blank;
            return 0;
        case WM_LBUTTONUP: {
            auto id = std::exchange(self->pressed, blank);
            if (GetCapture() == h)
                ReleaseCapture();
            if (id != blank && id == self->toolAt(ad::fluent::point(l)) && self->foreground())
                self->activateTool(id);
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
            self->glass = ad::fluent::backdrop(h);
            self->positionToolbar();
            return 0;
        }
        return DefWindowProcW(h, msg, w, l);
    }
    void pickAndDropFiles() {
#ifndef AD_PATTERN_ONLY
        if (!onDropFiles)
            return;
        IFileOpenDialog *panel = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&panel))))
            return;
        DWORD flags = 0;
        panel->GetOptions(&flags);
        panel->SetOptions(flags | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_ALLOWMULTISELECT |
                          FOS_FILEMUSTEXIST | FOS_NODEREFERENCELINKS);
        panel->SetTitle(L"选择要发送到远端的文件");
        if (SUCCEEDED(panel->Show(hwnd))) {
            IShellItemArray *items = nullptr;
            if (SUCCEEDED(panel->GetResults(&items)) && items) {
                DWORD n = 0;
                items->GetCount(&n);
                std::vector<std::string> paths;
                for (DWORD i = 0; i < n && i < 64; ++i) {
                    IShellItem *it = nullptr;
                    if (SUCCEEDED(items->GetItemAt(i, &it)) && it) {
                        PWSTR p = nullptr;
                        if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                            int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, p, -1, nullptr, 0,
                                                            nullptr, nullptr);
                            if (bytes > 1 && bytes < 4096) {
                                std::string s(size_t(bytes - 1), '\0');
                                WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, p, -1, s.data(), bytes - 1,
                                                    nullptr, nullptr);
                                paths.push_back(std::move(s));
                            }
                            CoTaskMemFree(p);
                        }
                        it->Release();
                    }
                }
                items->Release();
                if (!paths.empty())
                    onDropFiles(paths);
            }
        }
        panel->Release();
#endif
    }
    void createToolbar() {
        constexpr auto name = L"AnkiDeskViewToolbar";
        if (!ad::fluent::registerWindow(name, toolbarProc))
            return;
        toolbar = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, name, L"AnkiDesk · 工具栏",
                                  WS_POPUP | WS_CLIPSIBLINGS, 0, 0, 480, 44, hwnd, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
        if (!toolbar)
            return;
        SetWindowLongPtrW(toolbar, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        glass = ad::fluent::backdrop(toolbar);
        expandToolbar();
    }
    void expandToolbar() {
        toolbarExpanded = true;
        collapseAt = GetTickCount64() + 2500;
        if (toolbar && IsWindow(toolbar))
            glass = ad::fluent::backdrop(toolbar);
        positionToolbar();
    }
    void positionToolbar() {
        if (!toolbar || !IsWindow(toolbar))
            return;
        if (!IsWindowVisible(hwnd) || !foreground()) {
            ShowWindow(toolbar, SW_HIDE);
            return;
        }
        RECT rc{};
        GetClientRect(hwnd, &rc);
        POINT origin{};
        ClientToScreen(hwnd, &origin);
        auto dpi = GetDpiForWindow(hwnd);
        auto px = [&](int n) { return ad::fluent::px(n, dpi); };
        int w = px(76), h = px(8);
        buttons = {};
        if (toolbarExpanded) {
            int x = px(10);
            auto place = [&](Tool id, int width) {
                buttons[id] = ad::fluent::rect(x, px(7), px(width), px(30));
                x += px(width + 6);
            };
            int fixed =
                20 + 38 + 38 + (choices > 1 ? 38 : 0) + (onToggleClipboard ? 38 : 0) + (onDropFiles ? 38 : 0);
            place(status, std::clamp(MulDiv(rc.right, 96, dpi) - fixed, 110, 200));
            if (choices > 1)
                place(screens, 32);
            if (onToggleClipboard)
                place(clip, 32);
            if (onDropFiles)
                place(files, 32);
            place(keys, 32);
            place(disconnect, 32);
            w = x + px(4);
            h = px(44);
        }
        SetWindowPos(toolbar, HWND_TOP, origin.x + (rc.right - w) / 2, origin.y + px(8), w, h,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        ad::fluent::shape(toolbar, w, h, px(toolbarExpanded ? 22 : 4), glass);
        InvalidateRect(toolbar, nullptr, FALSE);
    }
    double pinchDistance = 0;
    bool dragging = false, redraw = false, mappingDirty = true;
    POINT previous{};
#ifndef AD_PATTERN_ONLY
    ad::display::LocalDisplays displays;
#endif
    void invalidateMapping(bool resetZoom = true) {
        mappingDirty = true;
        remote.changingScreen(hwnd);
        pinchDistance = 0;
        dragging = false;
        if (resetZoom)
            geometry.reset();
        redraw = true;
    }
    void videoExtent(UINT w, UINT h) {
        if (width && height && ad::display::remapped({double(width), double(height)}, {double(w), double(h)}))
            invalidateMapping();
        width = w;
        height = h;
    }
    static LRESULT CALLBACK handle(HWND h, UINT msg, WPARAM w, LPARAM l) {
        auto self = reinterpret_cast<Window *>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (!self)
            return DefWindowProcW(h, msg, w, l);
        bool stable = true;
#ifndef AD_PATTERN_ONLY
        if (msg == WM_DROPFILES && self->onDropFiles) {
            HDROP hdrop = reinterpret_cast<HDROP>(w);
            UINT count = DragQueryFileW(hdrop, 0xFFFFFFFF, nullptr, 0);
            if (count > 64)
                count = 64;
            std::vector<std::string> paths;
            for (UINT i = 0; i < count; ++i) {
                UINT len = DragQueryFileW(hdrop, i, nullptr, 0);
                if (!len || len >= 2048)
                    continue;
                std::wstring wide(size_t(len) + 1, L'\0');
                if (DragQueryFileW(hdrop, i, wide.data(), len + 1) == len) {
                    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), int(len), nullptr,
                                                0, nullptr, nullptr);
                    if (n > 0 && n < 4096) {
                        std::string utf8(size_t(n), '\0');
                        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), int(len),
                                                utf8.data(), n, nullptr, nullptr) == n)
                            paths.push_back(std::move(utf8));
                    }
                }
            }
            DragFinish(hdrop);
            if (!paths.empty())
                self->onDropFiles(paths);
            return 0;
        }
        if (msg == WM_MOUSEMOVE) {
            int my = short(HIWORD(l)), mx = short(LOWORD(l));
            RECT rc{};
            GetClientRect(h, &rc);
            if (!self->toolbarExpanded && my >= 0 && my <= 14 && std::abs(mx - rc.right / 2) <= 130)
                self->expandToolbar();
        }
        if (msg == WM_MOVE || msg == WM_WINDOWPOSCHANGED || msg == WM_ACTIVATE || msg == WM_DPICHANGED)
            self->positionToolbar();
        if (msg == WM_SYSCOMMAND && self->choices && w >= firstScreen && w < firstScreen + 0x50) {
            unsigned choice = unsigned(w - firstScreen) / 16;
            if (!self->suspended && self->foreground() && (choice < self->choices || choice >= 3)) {
                self->remote.changingScreen(h);
                self->requested = choice == 4   ? ad::display::joinScreens
                                  : choice == 3 ? (1u << self->choices) - 1
                                                : 1u << choice;
            }
            return 0;
        }
        if (self->displays.handle(h, msg, w, l, self->width, self->height,
                                  [=] { self->invalidateMapping(); }))
            return 0;
        // Do not use the previous swap-chain geometry for messages queued
        // behind a resize, before pump() redraws the new client area.
        if (msg == WM_SIZE && (w == SIZE_MINIMIZED || LOWORD(l) != self->screenW || HIWORD(l) != self->screenH))
            self->invalidateMapping(false);
        stable = !self->displays.transitioning() && !self->mappingDirty;
#endif
        if (self->remote.handle(h, msg, w, l, self->geometry, stable))
            return 0;
        // A changed display invalidates local pan/pinch anchors as well.
        if (!stable && (msg == WM_GESTURE || msg == WM_MOUSEWHEEL || msg == WM_LBUTTONDOWN))
            return DefWindowProcW(h, msg, w, l);
        POINT at{short(LOWORD(l)), short(HIWORD(l))};
        if (msg == WM_GESTURE) {
            auto gesture = reinterpret_cast<HGESTUREINFO>(l);
            GESTUREINFO info{};
            info.cbSize = sizeof(info);
            if (GetGestureInfo(gesture, &info) && info.dwID == GID_ZOOM) {
                auto distance = double(info.ullArguments & 0xffffffffULL);
                POINT pt{info.ptsLocation.x, info.ptsLocation.y};
                if (!(info.dwFlags & GF_BEGIN) && self->pinchDistance > 0 && ScreenToClient(h, &pt)) {
                    self->geometry.magnify(distance / self->pinchDistance, {double(pt.x), double(pt.y)});
                    self->redraw = true;
                }
                self->pinchDistance = (info.dwFlags & GF_END) ? 0 : distance;
                CloseGestureInfoHandle(gesture);
                return 0;
            }
        } else if (msg == WM_MOUSEWHEEL && (w & MK_CONTROL)) {
            if (ScreenToClient(h, &at))
                self->geometry.magnify(std::pow(1.125, double(short(HIWORD(w))) / WHEEL_DELTA),
                                       {double(at.x), double(at.y)});
            self->redraw = true;
            return 0;
        } else if (msg == WM_LBUTTONDBLCLK || (msg == WM_KEYDOWN && w == '0')) {
            self->geometry.reset();
            self->redraw = true;
            return 0;
        } else if (msg == WM_LBUTTONDOWN && self->geometry.zoom() > 1) {
            self->previous = at;
            self->dragging = true;
            SetCapture(h);
            return 0;
        } else if (msg == WM_MOUSEMOVE && self->dragging) {
            self->geometry.pan(at.x - self->previous.x, at.y - self->previous.y);
            self->previous = at;
            self->redraw = true;
            return 0;
        } else if (msg == WM_LBUTTONUP || msg == WM_CAPTURECHANGED) {
            self->dragging = false;
            if (msg == WM_LBUTTONUP && GetCapture() == h)
                ReleaseCapture();
        } else if (msg == WM_SIZE)
            self->redraw = true;
        return DefWindowProcW(h, msg, w, l);
    }
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain> swap;
    ComPtr<ID3D11RenderTargetView> target;
    struct Tile {
        ComPtr<ID3D11Texture2D> textures[2];
        ComPtr<ID3D11ShaderResourceView> planes[2];
        UINT w = 0, h = 0;
    };
    std::array<Tile, 3> tiles;
    UINT width = 0, height = 0, screenW = 0, screenH = 0;
    static ComPtr<ID3DBlob> shader(const char *source, const char *model) {
        ComPtr<ID3DBlob> code;
        check(D3DCompile(source, strlen(source), nullptr, nullptr, nullptr, "main", model,
                         D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, nullptr));
        return code;
    }
    void pipeline() {
        auto vs = shader(R"(
        float4 main(uint i:SV_VertexID, out float2 uv:TEXCOORD0):SV_Position {
            uv=float2((i<<1)&2,i&2);return float4(uv*float2(2,-2)+float2(-1,1),0,1);
        })",
                         "vs_4_0");
        auto ps = shader(R"(
        Texture2D Y:register(t0);Texture2D UV:register(t1);SamplerState s:register(s0);
        float4 main(float4 p:SV_Position,float2 uv:TEXCOORD0):SV_Target {
            float y=(Y.Sample(s,uv).r-16./255.)*1.1644;
            float2 c=UV.Sample(s,uv).rg-128./255.;
            return float4(y+1.7927*c.y,y-.2132*c.x-.5329*c.y,y+2.1124*c.x,1);
        })",
                         "ps_4_0");
        ComPtr<ID3D11VertexShader> vertex;
        ComPtr<ID3D11PixelShader> pixel;
        check(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex));
        check(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel));
        context->VSSetShader(vertex.Get(), nullptr, 0);
        context->PSSetShader(pixel.Get(), nullptr, 0);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D11_SAMPLER_DESC spec{};
        spec.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        spec.AddressU = spec.AddressV = spec.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        spec.ComparisonFunc = D3D11_COMPARISON_NEVER;
        spec.MaxLOD = D3D11_FLOAT32_MAX;
        ComPtr<ID3D11SamplerState> sampler;
        check(device->CreateSamplerState(&spec, &sampler));
        context->PSSetSamplers(0, 1, sampler.GetAddressOf());
    }
    void resize(UINT w, UINT h) {
        context->OMSetRenderTargets(0, nullptr, nullptr);
        target.Reset();
        check(swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0));
        ComPtr<ID3D11Texture2D> back;
        check(swap->GetBuffer(0, IID_PPV_ARGS(&back)));
        check(device->CreateRenderTargetView(back.Get(), nullptr, &target));
        screenW = w;
        screenH = h;
    }

  public:
    Window() {
        auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW wc{};
        wc.lpszClassName = L"AnkiDeskView";
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = handle;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        t::require(RegisterClassW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS);
        hwnd = CreateWindowExW(0, wc.lpszClassName, L"AnkiDesk · 远程控制", WS_OVERLAPPEDWINDOW,
                               CW_USEDEFAULT, CW_USEDEFAULT, 960, 580, nullptr, nullptr, instance, nullptr);
        t::require(hwnd);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
#ifndef AD_PATTERN_ONLY
        t::require(chrome.attach(hwnd));
#endif
        GESTURECONFIG config{GID_ZOOM, GC_ZOOM, 0};
        SetGestureConfig(hwnd, 0, 1, &config, sizeof(config));
        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.OutputWindow = hwnd;
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        for (auto type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
            auto hr = D3D11CreateDeviceAndSwapChain(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                                    &desc, &swap, &device, nullptr, &context);
            if (SUCCEEDED(hr)) {
                ComPtr<IDXGIDevice> dx;
                ComPtr<IDXGIAdapter> adapter;
                ComPtr<IDXGIAdapter1> modern;
                DXGI_ADAPTER_DESC1 details{};
                gpu = type == D3D_DRIVER_TYPE_HARDWARE && SUCCEEDED(device.As(&dx)) &&
                      SUCCEEDED(dx->GetAdapter(&adapter)) && SUCCEEDED(adapter.As(&modern)) &&
                      SUCCEEDED(modern->GetDesc1(&details)) && !(details.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
                std::cerr << (gpu ? "d3d hardware" : "d3d warp") << std::endl;
                break;
            }
            if (type == D3D_DRIVER_TYPE_WARP)
                check(hr);
        }
        pipeline();
#ifndef AD_PATTERN_ONLY
        DragAcceptFiles(hwnd, TRUE);
        displays.install(hwnd);
        createToolbar();
#endif
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    }
    ID3D11Device *videoDevice() const { return gpu ? device.Get() : nullptr; }
    void attachComposition(HANDLE handle, unsigned index = 0) {
        t::require(index < tileCount && valid());
        if (!composition)
            composition = std::make_unique<CompositionView>(hwnd);
        composition->attach(index, handle);
    }
    void detachComposition(unsigned index = 0) {
        t::require(index < tileCount);
        if (composition) {
            composition->remove(index);
            if (composition->empty())
                composition.reset();
        }
        surfaces[index] = {};
        if (!mosaic) {
            invalidateMapping();
            width = height = 0;
        }
        redraw = bool(mosaic);
    }
    bool composed(UINT w, UINT h, unsigned index = 0) {
        if (!composition || !valid() || minimized())
            return false;
        t::require(index < tileCount && decode::dimensions(w, h));
        auto &slot = surfaces[index];
        if (w != slot.w || h != slot.h) {
            std::cerr << "decoded " << w << " " << h << std::endl;
            slot = {w, h};
            if (!mosaic)
                videoExtent(w, h);
            redraw = true;
        }
        if (redraw)
            updateComposition();
        return true;
    }
    void suspend(bool value) {
        suspended = value;
        if (IsWindow(hwnd))
            remote.suspend(hwnd, value);
    }
    bool valid() const { return IsWindow(hwnd); }
    bool healthy() const { return remote.good(); }
    std::optional<unsigned> selection() { return std::exchange(requested, {}); }
    void closeDisplay() {
        if (valid())
            SendMessageW(hwnd, WM_CLOSE, 0, 0);
    }
    void displayMenu(unsigned count, unsigned index, std::shared_ptr<ad::display::StitchedDisplay> joined) {
        t::require(count >= 2 && count <= 3 && index < count);
        choices = count;
        mosaic = std::move(joined);
        if (mosaic) {
            tileCount = count;
            auto size = mosaic->size();
            width = UINT(size.x);
            height = UINT(size.y);
        }
#ifndef AD_PATTERN_ONLY
        auto system = GetSystemMenu(hwnd, FALSE);
        HMENU menu = CreatePopupMenu();
        t::require(system && menu);
        for (unsigned i = 0; i < count; i++) {
            auto label = L"切换至屏幕 " + std::to_wstring(i + 1);
            t::require(AppendMenuW(menu, MF_STRING | (!mosaic && i == index ? MF_CHECKED : 0),
                                   firstScreen + 16 * i, label.c_str()));
        }
        if (AppendMenuW(menu, MF_SEPARATOR, 0, nullptr) &&
            AppendMenuW(menu, MF_STRING, firstScreen + 48, L"全部屏幕 · 独立窗口") &&
            AppendMenuW(menu, MF_STRING | (mosaic ? MF_CHECKED : 0), firstScreen + 64,
                        L"全部屏幕 · 拼接显示") &&
            AppendMenuW(system, MF_POPUP, UINT_PTR(menu), L"远端屏幕"))
            screenMenu = menu;
        positionToolbar();
        focus();
#endif
    }
    void setDropFiles(std::function<void(const std::vector<std::string> &)> cb) {
        onDropFiles = std::move(cb);
        remote.setDropFiles(onDropFiles);
        positionToolbar();
    }
    void setClipboardToggle(std::function<void(bool)> cb, bool initial) {
        onToggleClipboard = std::move(cb);
        clipboardAutoOn = initial;
        positionToolbar();
    }
    void updateClipboardState(bool enabled) {
        clipboardAutoOn = enabled;
        if (toolbar)
            InvalidateRect(toolbar, nullptr, FALSE);
    }
    void setStatusText(const std::string &utf8) {
        if (!toolbar || utf8.empty())
            return;
        statusText = ad::fluent::wide(utf8);
        if (toolbarExpanded)
            InvalidateRect(toolbar, nullptr, FALSE);
    }
    void resumeAfterResize() {
        if (suspended)
            suspend(false);
    }
    // Keep the native window and swap chain, release all per-track NV12
    // views (including a last-bound plane) until the next decoded IDR.
    void releaseTile(unsigned i) {
        t::require(i < tileCount);
        ID3D11ShaderResourceView *none[2]{};
        context->PSSetShaderResources(0, 2, none);
        tiles[i] = Tile{};
        if (composition)
            detachComposition(i);
    }
    bool minimized() const { return IsIconic(hwnd); }
    bool foreground() const { return GetForegroundWindow() == hwnd && !IsIconic(hwnd); }
    void focus() {
        if (IsIconic(hwnd))
            ShowWindow(hwnd, SW_RESTORE);
        if (!SetForegroundWindow(hwnd))
            FlashWindow(hwnd, TRUE);
    }
    void setPaste(std::function<void()> request) { remote.setPaste(std::move(request)); }
    void enableControl(std::function<bool(const ad::input::Frame &)> send, ad::input::KeyTarget target) {
        remote.bind(hwnd, std::move(send), target);
    }
    ~Window() {
        if (toolbar && IsWindow(toolbar))
            DestroyWindow(toolbar);
        toolbar = nullptr;
        composition.reset();
        remote.close();
        if (IsWindow(hwnd))
            DestroyWindow(hwnd);
    }
    bool pump() {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (!remote.good() || !IsWindow(hwnd))
            return false;
#ifndef AD_PATTERN_ONLY
        if (toolbarExpanded && !chrome.menu.visible() && pressed == blank && collapseAt &&
            GetTickCount64() >= collapseAt) {
            POINT pt{};
            GetCursorPos(&pt);
            RECT tr{};
            if (!toolbar || !GetWindowRect(toolbar, &tr) || !PtInRect(&tr, pt)) {
                toolbarExpanded = false;
                collapseAt = 0;
                positionToolbar();
            } else {
                collapseAt = GetTickCount64() + 1500;
            }
        }
        displays.settle(hwnd);
#endif
        if (redraw && width && height && composition) {
            updateComposition();
            return true;
        }
        if (redraw && width && height) {
            RECT r{};
            if (GetClientRect(hwnd, &r) && r.right > 0 && r.bottom > 0 && !IsIconic(hwnd)) {
                if (screenW != UINT(r.right) || screenH != UINT(r.bottom))
                    resize(r.right, r.bottom);
                present();
            }
        }
        return true;
    }
#ifdef AD_PATTERN_ONLY
    // Read only one pixel from this worker's own render target, not the screen.
    ComPtr<ID3D11Texture2D> pixel;
    int marker = -1;
    void sampleMarker(const D3D11_VIEWPORT &area) {
        if (!pixel) {
            D3D11_TEXTURE2D_DESC spec{};
            spec.Width = spec.Height = spec.MipLevels = spec.ArraySize = spec.SampleDesc.Count = 1;
            spec.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            spec.Usage = D3D11_USAGE_STAGING;
            spec.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            check(device->CreateTexture2D(&spec, nullptr, &pixel));
        }
        ComPtr<ID3D11Texture2D> back;
        check(swap->GetBuffer(0, IID_PPV_ARGS(&back)));
        UINT x = UINT(area.TopLeftX + area.Width * 32 / width),
             y = UINT(area.TopLeftY + area.Height * 32 / height);
        D3D11_BOX box{x, y, 0, x + 1, y + 1, 1};
        context->CopySubresourceRegion(pixel.Get(), 0, 0, 0, 0, back.Get(), 0, &box);
        D3D11_MAPPED_SUBRESOURCE data{};
        check(context->Map(pixel.Get(), 0, D3D11_MAP_READ, 0, &data));
        marker = static_cast<BYTE *>(data.pData)[1];
        context->Unmap(pixel.Get(), 0);
    }
#endif
    bool draw(BYTE *p, BYTE *uv, UINT w, UINT h, UINT pitch, unsigned index = 0) {
        RECT r{};
        if (!GetClientRect(hwnd, &r) || !r.right || !r.bottom || IsIconic(hwnd))
            return false;
        if (screenW != UINT(r.right) || screenH != UINT(r.bottom))
            resize(r.right, r.bottom);
        t::require(index < tileCount && w && h && pitch >= w);
        auto &tile = tiles[index];
        if (w != tile.w || h != tile.h) {
            tile = Tile{};
            for (int i = 0; i < 2; i++) {
                D3D11_TEXTURE2D_DESC spec{};
                spec.Width = w >> i;
                spec.Height = h >> i;
                spec.MipLevels = spec.ArraySize = 1;
                spec.Format = i ? DXGI_FORMAT_R8G8_UNORM : DXGI_FORMAT_R8_UNORM;
                spec.SampleDesc.Count = 1;
                spec.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                check(device->CreateTexture2D(&spec, nullptr, &tile.textures[i]));
                check(device->CreateShaderResourceView(tile.textures[i].Get(), nullptr, &tile.planes[i]));
            }
            tile.w = w;
            tile.h = h;
            if (!mosaic)
                videoExtent(w, h);
            std::cerr << "decoded " << w << " " << h << std::endl;
        }
        context->UpdateSubresource(tile.textures[0].Get(), 0, nullptr, p, pitch, 0);
        context->UpdateSubresource(tile.textures[1].Get(), 0, nullptr, uv, pitch, 0);
        return present();
    }
    bool present() {
        redraw = false;
        geometry.resize(screenW, screenH, width, height);
        const auto canvas = geometry.rect();
        context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
        float black[] = {0, 0, 0, 1};
        context->ClearRenderTargetView(target.Get(), black);
        for (unsigned i = 0; i < tileCount; i++) {
            auto &tile = tiles[i];
            if (!tile.w || !tile.h)
                continue;
            auto v = mosaic ? mosaic->area(i, canvas) : canvas;
            if (v.x >= screenW || v.y >= screenH || v.x + v.w <= 0 || v.y + v.h <= 0)
                continue;
            D3D11_VIEWPORT area = {float(v.x), float(v.y), float(v.w), float(v.h), 0, 1};
            context->RSSetViewports(1, &area);
            ID3D11ShaderResourceView *views[] = {tile.planes[0].Get(), tile.planes[1].Get()};
            context->PSSetShaderResources(0, 2, views);
            context->Draw(3, 0);
#ifdef AD_PATTERN_ONLY
            if (!mosaic && geometry.zoom() == 1 && width >= 80 && height >= 80)
                sampleMarker(area);
#endif
        }
        auto hr = swap->Present(0, 0);
        check(hr);
        if (hr == S_OK)
            mappingDirty = false;
        else if (mappingDirty)
            redraw = true;
        return hr == S_OK;
    }
};
} // namespace video
