#pragma once
#ifndef AD_PATTERN_ONLY
#include "display_windows.hpp"
#include "control_windows.hpp"
#include <sddl.h>
#include <tlhelp32.h>
#include <wtsapi32.h>
#include <atomic>
#include <bit>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace ad::console {

inline constexpr uint32_t frameMagic = 0x41444346u; // "ADCF"
inline constexpr uint32_t maxFrameWidth = 3840;
inline constexpr uint32_t maxFrameHeight = 2160;
inline constexpr size_t maxBgraBytes = size_t(maxFrameWidth) * maxFrameHeight * 4;
inline constexpr size_t maxControlPacket = 8192;

enum class EngineKind : uint32_t { none = 0, dxgi = 1, gdi = 2 };
enum class DesktopKind : uint32_t { unknown = 0, defaultDesktop = 1, winlogon = 2, other = 3 };
enum class ControlKind : uint8_t { move = 1, button = 2, wheel = 3, key = 4, text = 5, refresh = 6, stop = 7 };

struct ConsoleFrameHeader {
    uint32_t magic;
    uint32_t seq;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t engine;
    uint32_t desktopKind;
    uint32_t noDisplay;
    uint32_t activeMonitors;
    uint32_t forceRefresh;
};

struct Handle {
    HANDLE value = nullptr;
    Handle() = default;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    Handle(Handle &&other) noexcept : value(other.value) { other.value = nullptr; }
    Handle &operator=(Handle &&other) noexcept {
        if (this != &other) {
            reset();
            value = other.value;
            other.value = nullptr;
        }
        return *this;
    }
    ~Handle() { reset(); }
    void reset(HANDLE next = nullptr) noexcept {
        if (value && value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
        value = next;
    }
    bool valid() const noexcept { return value && value != INVALID_HANDLE_VALUE; }
};

struct SystemSecurity {
    SECURITY_ATTRIBUTES sa{};
    PSECURITY_DESCRIPTOR sd = nullptr;
    SystemSecurity() {
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = FALSE;
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)", SDDL_REVISION_1, &sd,
                                                                 nullptr))
            sa.lpSecurityDescriptor = sd;
    }
    SystemSecurity(const SystemSecurity &) = delete;
    ~SystemSecurity() {
        if (sd)
            LocalFree(sd);
    }
    SECURITY_ATTRIBUTES *get() noexcept { return sd ? &sa : nullptr; }
};

inline bool validNonce(std::string_view nonce) {
    if (nonce.size() < 16 || nonce.size() > 64)
        return false;
    for (unsigned char c : nonce)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return false;
    return true;
}

inline std::wstring wideNonce(std::string_view nonce) { return {nonce.begin(), nonce.end()}; }
inline std::wstring mapName(const std::wstring &n) { return L"Global\\AnkiDesk.ConsoleFrame." + n; }
inline std::wstring lockName(const std::wstring &n) { return L"Global\\AnkiDesk.ConsoleLock." + n; }
inline std::wstring readyName(const std::wstring &n) { return L"Global\\AnkiDesk.ConsoleReady." + n; }
inline std::wstring pipeName(const std::wstring &n) { return L"\\\\.\\pipe\\AnkiDesk.ConsoleCtl." + n; }

inline void appendBytes(std::vector<uint8_t> &out, const void *data, size_t n) {
    const auto *p = static_cast<const uint8_t *>(data);
    out.insert(out.end(), p, p + n);
}

inline bool encodeControl(const ad::input::Event &event, std::vector<uint8_t> &out) {
    out.clear();
    if (auto m = std::get_if<ad::input::Move>(&event)) {
        out.push_back(uint8_t(ControlKind::move));
        appendBytes(out, &m->seq, sizeof(m->seq));
        appendBytes(out, &m->point.x, sizeof(m->point.x));
        appendBytes(out, &m->point.y, sizeof(m->point.y));
        return true;
    }
    if (auto b = std::get_if<ad::input::Button>(&event)) {
        out.push_back(uint8_t(ControlKind::button));
        out.push_back(uint8_t(b->button));
        out.push_back(uint8_t(b->down ? 1 : 0));
        appendBytes(out, &b->point.x, sizeof(b->point.x));
        appendBytes(out, &b->point.y, sizeof(b->point.y));
        return true;
    }
    if (auto w = std::get_if<ad::input::Wheel>(&event)) {
        out.push_back(uint8_t(ControlKind::wheel));
        appendBytes(out, &w->dx, sizeof(w->dx));
        appendBytes(out, &w->dy, sizeof(w->dy));
        appendBytes(out, &w->point.x, sizeof(w->point.x));
        appendBytes(out, &w->point.y, sizeof(w->point.y));
        return true;
    }
    if (auto k = std::get_if<ad::input::Key>(&event)) {
        out.push_back(uint8_t(ControlKind::key));
        uint32_t usage = k->usage;
        appendBytes(out, &usage, sizeof(usage));
        out.push_back(uint8_t(k->down ? 1 : 0));
        return true;
    }
    if (auto t = std::get_if<ad::input::Text>(&event)) {
        if (t->content.empty() || t->content.size() > 4096)
            return false;
        out.push_back(uint8_t(ControlKind::text));
        uint32_t len = uint32_t(t->content.size());
        appendBytes(out, &len, sizeof(len));
        appendBytes(out, t->content.data(), t->content.size());
        return true;
    }
    return false;
}

inline bool decodeControl(const uint8_t *buf, size_t n, ControlKind &kind, ad::input::Event &event) {
    if (!n)
        return false;
    kind = ControlKind(buf[0]);
    if (kind == ControlKind::refresh || kind == ControlKind::stop)
        return n == 1;
    auto read = [&](size_t &off, void *dst, size_t len) {
        if (off + len > n)
            return false;
        std::memcpy(dst, buf + off, len);
        off += len;
        return true;
    };
    size_t off = 1;
    try {
        if (kind == ControlKind::move) {
            uint64_t seq = 0;
            float x = 0, y = 0;
            if (!read(off, &seq, sizeof(seq)) || !read(off, &x, sizeof(x)) || !read(off, &y, sizeof(y)) ||
                off != n)
                return false;
            ad::input::Move m{seq, {x, y}};
            ad::input::validate(m);
            event = m;
            return true;
        }
        if (kind == ControlKind::button) {
            uint8_t button = 0, down = 0;
            float x = 0, y = 0;
            if (!read(off, &button, 1) || !read(off, &down, 1) || !read(off, &x, sizeof(x)) ||
                !read(off, &y, sizeof(y)) || off != n || down > 1)
                return false;
            ad::input::Button b{button, down != 0, {x, y}};
            ad::input::validate(b);
            event = b;
            return true;
        }
        if (kind == ControlKind::wheel) {
            float dx = 0, dy = 0, x = 0, y = 0;
            if (!read(off, &dx, sizeof(dx)) || !read(off, &dy, sizeof(dy)) || !read(off, &x, sizeof(x)) ||
                !read(off, &y, sizeof(y)) || off != n)
                return false;
            ad::input::Wheel w{dx, dy, {x, y}};
            ad::input::validate(w);
            event = w;
            return true;
        }
        if (kind == ControlKind::key) {
            uint32_t usage = 0;
            uint8_t down = 0;
            if (!read(off, &usage, sizeof(usage)) || !read(off, &down, 1) || off != n || down > 1)
                return false;
            ad::input::Key k{usage, down != 0};
            ad::input::validate(k);
            event = k;
            return true;
        }
        if (kind == ControlKind::text) {
            uint32_t len = 0;
            if (!read(off, &len, sizeof(len)) || !len || len > 4096 || off + len != n)
                return false;
            ad::input::Text t{std::string(reinterpret_cast<const char *>(buf + off), len)};
            ad::input::validate(t);
            event = std::move(t);
            return true;
        }
    } catch (...) {
        return false;
    }
    return false;
}

inline uint64_t sampleHash(const uint8_t *bgra, uint32_t width, uint32_t height, uint32_t pitch) {
    uint64_t h = 14695981039346656037ULL;
    const uint32_t stepY = std::max<uint32_t>(1, height / 64);
    const uint32_t stepX = std::max<uint32_t>(1, width / 64);
    for (uint32_t y = 0; y < height; y += stepY) {
        const uint8_t *row = bgra + size_t(y) * pitch;
        for (uint32_t x = 0; x < width; x += stepX) {
            uint32_t px = 0;
            std::memcpy(&px, row + size_t(x) * 4, 4);
            h ^= px;
            h *= 1099511628211ULL;
        }
    }
    return h;
}

inline bool enablePrivilege(const wchar_t *name) noexcept {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &raw))
        return false;
    Handle token(raw);
    LUID luid{};
    if (!LookupPrivilegeValueW(nullptr, name, &luid))
        return false;
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!AdjustTokenPrivileges(token.value, FALSE, &tp, sizeof(tp), nullptr, nullptr))
        return false;
    return GetLastError() == ERROR_SUCCESS;
}

inline DWORD findWinlogonPid(DWORD sessionId) noexcept {
    Handle snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snap.valid())
        return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(snap.value, &entry))
        return 0;
    do {
        if (CompareStringOrdinal(entry.szExeFile, -1, L"winlogon.exe", -1, TRUE) == CSTR_EQUAL) {
            DWORD sid = 0xFFFFFFFFu;
            if (ProcessIdToSessionId(entry.th32ProcessID, &sid) && sid == sessionId)
                return entry.th32ProcessID;
        }
    } while (Process32NextW(snap.value, &entry));
    return 0;
}

class ConsoleCapturer {
    // DXGI Desktop Duplication state (Default desktop only)
    video::ComPtr<ID3D11Device> device;
    video::ComPtr<ID3D11DeviceContext> context;
    video::ComPtr<IDXGIOutputDuplication> duplication;
    video::ComPtr<ID3D11Texture2D> staging;
    ad::display::Bounds dxgiScreen{0, 0, 0, 0};
    std::unique_ptr<ad::display::DesktopPixels> dxgiSampler;
    unsigned dxgiW = 0, dxgiH = 0;
    ULONGLONG dxgiRetryAt = 0;

    // GDI fallback state (Winlogon / UAC / Proxmox virtual GPU)
    HDC memDc = nullptr;
    HBITMAP dib = nullptr;
    HGDIOBJ oldObj = nullptr;
    void *dibBits = nullptr;
    uint32_t gdiW = 0, gdiH = 0;

    // Reusable upright BGRA buffer for DXGI rotation/copy
    std::vector<uint8_t> scratch;
    uint64_t lastHash = 0;
    bool hasHash = false;
    ULONGLONG lastPublish = 0;

    void releaseGdi() noexcept {
        if (memDc && oldObj)
            SelectObject(memDc, oldObj);
        oldObj = nullptr;
        if (dib)
            DeleteObject(dib);
        dib = nullptr;
        dibBits = nullptr;
        if (memDc)
            DeleteDC(memDc);
        memDc = nullptr;
        gdiW = gdiH = 0;
    }

    bool ensureGdi(uint32_t w, uint32_t h) noexcept {
        if (memDc && dib && dibBits && gdiW == w && gdiH == h)
            return true;
        releaseGdi();
        HDC screen = GetDC(nullptr);
        if (!screen)
            return false;
        memDc = CreateCompatibleDC(screen);
        ReleaseDC(nullptr, screen);
        if (!memDc)
            return false;
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = LONG(w);
        bmi.bmiHeader.biHeight = -LONG(h); // top-down BGRA32
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &dibBits, nullptr, 0);
        if (!dib || !dibBits) {
            releaseGdi();
            return false;
        }
        oldObj = SelectObject(memDc, dib);
        gdiW = w;
        gdiH = h;
        return true;
    }

    void drawCursor(int originX, int originY) noexcept {
        CURSORINFO ci{};
        ci.cbSize = sizeof(ci);
        if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING) || !ci.hCursor)
            return;
        ICONINFO ii{};
        if (!GetIconInfo(ci.hCursor, &ii))
            return;
        int x = ci.ptScreenPos.x - originX - int(ii.xHotspot);
        int y = ci.ptScreenPos.y - originY - int(ii.yHotspot);
        DrawIconEx(memDc, x, y, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
        if (ii.hbmMask)
            DeleteObject(ii.hbmMask);
        if (ii.hbmColor)
            DeleteObject(ii.hbmColor);
    }

    bool initDxgi() noexcept {
        releaseDxgi();
        if (GetTickCount64() < dxgiRetryAt)
            return false;
        try {
            auto avail = ad::display::WindowsDisplay::available();
            if (avail.empty()) {
                dxgiRetryAt = GetTickCount64() + 3000;
                return false;
            }
            const auto &d = avail.front();
            if (d.screen.w < 16 || d.screen.h < 16 || uint32_t(d.screen.w) > maxFrameWidth ||
                uint32_t(d.screen.h) > maxFrameHeight) {
                dxgiRetryAt = GetTickCount64() + 3000;
                return false;
            }
            HRESULT hr = D3D11CreateDevice(d.adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                                           D3D11_SDK_VERSION, &device, nullptr, &context);
            if (FAILED(hr)) {
                releaseDxgi();
                dxgiRetryAt = GetTickCount64() + 3000;
                return false;
            }
            hr = d.output->DuplicateOutput(device.Get(), &duplication);
            if (FAILED(hr)) {
                releaseDxgi();
                dxgiRetryAt = GetTickCount64() + 3000;
                return false;
            }
            DXGI_OUTDUPL_DESC desc{};
            duplication->GetDesc(&desc);
            if (desc.ModeDesc.Format != DXGI_FORMAT_B8G8R8A8_UNORM ||
                d.orientation(desc.Rotation) != ad::display::Rotation::upright) {
                // Keep rotated outputs on GDI BitBlt which returns upright desktop pixels directly.
                releaseDxgi();
                dxgiRetryAt = GetTickCount64() + 3000;
                return false;
            }
            dxgiScreen = d.screen;
            dxgiW = uint32_t(d.screen.w) & ~1u;
            dxgiH = uint32_t(d.screen.h) & ~1u;
            return true;
        } catch (...) {
            releaseDxgi();
            dxgiRetryAt = GetTickCount64() + 3000;
            return false;
        }
    }

  public:
    ~ConsoleCapturer() {
        releaseDxgi();
        releaseGdi();
    }

    void releaseDxgi() noexcept {
        staging.Reset();
        duplication.Reset();
        context.Reset();
        device.Reset();
        dxgiSampler.reset();
        dxgiW = dxgiH = 0;
        dxgiScreen = {0, 0, 0, 0};
    }

    void resetAll() noexcept {
        releaseDxgi();
        releaseGdi();
        hasHash = false;
        lastPublish = 0;
        dxgiRetryAt = 0;
    }

    struct Result {
        bool published = false;
        bool noDisplay = false;
        EngineKind engine = EngineKind::none;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t pitch = 0;
        uint32_t monitors = 0;
        const uint8_t *bgra = nullptr;
    };

    Result capture(DesktopKind desktop, bool forceRefresh) noexcept {
        Result res{};
        const int monCount = GetSystemMetrics(SM_CMONITORS);
        res.monitors = monCount > 0 ? uint32_t(monCount) : 0;

        if (desktop == DesktopKind::defaultDesktop) {
            if (!duplication)
                initDxgi();
            if (duplication) {
                DXGI_OUTDUPL_FRAME_INFO info{};
                video::ComPtr<IDXGIResource> frame;
                HRESULT hr = duplication->AcquireNextFrame(12, &info, &frame);
                if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
                    if (forceRefresh && !scratch.empty() && dxgiW >= 16 && dxgiH >= 16) {
                        res.published = true;
                        res.engine = EngineKind::dxgi;
                        res.width = dxgiW;
                        res.height = dxgiH;
                        res.pitch = dxgiW * 4;
                        res.bgra = scratch.data();
                        lastPublish = GetTickCount64();
                        return res;
                    }
                    // Fall through to GDI only if we have never produced a DXGI frame yet.
                    if (!scratch.empty())
                        return res;
                } else if (SUCCEEDED(hr)) {
                    struct Release {
                        IDXGIOutputDuplication *d;
                        ~Release() { d->ReleaseFrame(); }
                    } release{duplication.Get()};
                    if (!info.LastPresentTime.QuadPart && !scratch.empty() && !forceRefresh)
                        return res;
                    video::ComPtr<ID3D11Texture2D> texture;
                    if (SUCCEEDED(frame.As(&texture))) {
                        D3D11_TEXTURE2D_DESC desc{};
                        texture->GetDesc(&desc);
                        if (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM && desc.Width >= dxgiW &&
                            desc.Height >= dxgiH) {
                            if (!staging) {
                                desc.Usage = D3D11_USAGE_STAGING;
                                desc.BindFlags = desc.MiscFlags = 0;
                                desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                                device->CreateTexture2D(&desc, nullptr, &staging);
                            }
                            if (staging) {
                                context->CopyResource(staging.Get(), texture.Get());
                                D3D11_MAPPED_SUBRESOURCE map{};
                                if (SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)) &&
                                    map.pData) {
                                    const size_t pitch = size_t(dxgiW) * 4;
                                    if (scratch.size() != pitch * dxgiH)
                                        scratch.resize(pitch * dxgiH);
                                    for (uint32_t y = 0; y < dxgiH; ++y)
                                        std::memcpy(scratch.data() + y * pitch,
                                                    static_cast<const uint8_t *>(map.pData) +
                                                        size_t(y) * map.RowPitch,
                                                    pitch);
                                    context->Unmap(staging.Get(), 0);
                                    res.published = true;
                                    res.engine = EngineKind::dxgi;
                                    res.width = dxgiW;
                                    res.height = dxgiH;
                                    res.pitch = uint32_t(pitch);
                                    res.bgra = scratch.data();
                                    lastPublish = GetTickCount64();
                                    hasHash = false;
                                    return res;
                                }
                            }
                        }
                    }
                    releaseDxgi();
                    dxgiRetryAt = GetTickCount64() + 3000;
                } else {
                    releaseDxgi();
                    dxgiRetryAt = GetTickCount64() + 3000;
                }
            }
        } else if (duplication) {
            releaseDxgi();
        }

        // Engine 2: GDI BitBlt + cursor overlay (works on Winlogon, UAC & Proxmox virtual GPUs).
        const int rawW = GetSystemMetrics(SM_CXSCREEN);
        const int rawH = GetSystemMetrics(SM_CYSCREEN);
        if (rawW < 16 || rawH < 16) {
            res.noDisplay = true;
            return res;
        }
        const uint32_t w = std::min<uint32_t>(uint32_t(rawW), maxFrameWidth) & ~1u;
        const uint32_t h = std::min<uint32_t>(uint32_t(rawH), maxFrameHeight) & ~1u;
        if (w < 16 || h < 16 || !ensureGdi(w, h)) {
            res.noDisplay = true;
            return res;
        }
        HDC screen = GetDC(nullptr);
        if (!screen) {
            res.noDisplay = true;
            return res;
        }
        BOOL copied = BitBlt(memDc, 0, 0, int(w), int(h), screen, 0, 0, SRCCOPY | CAPTUREBLT);
        ReleaseDC(nullptr, screen);
        if (!copied) {
            res.noDisplay = true;
            return res;
        }
        drawCursor(0, 0);
        const uint32_t pitch = w * 4;
        const auto *pixels = static_cast<const uint8_t *>(dibBits);
        const uint64_t hash = sampleHash(pixels, w, h, pitch);
        const ULONGLONG now = GetTickCount64();
        if (!forceRefresh && hasHash && hash == lastHash && now - lastPublish < 1000)
            return res;
        hasHash = true;
        lastHash = hash;
        lastPublish = now;
        res.published = true;
        res.engine = EngineKind::gdi;
        res.width = w;
        res.height = h;
        res.pitch = pitch;
        res.bgra = pixels;
        return res;
    }
};

class ConsoleDesktopTracker {
    HDESK current = nullptr;
    std::wstring name;
    DesktopKind kind = DesktopKind::unknown;

    static DesktopKind classify(const std::wstring &n) noexcept {
        if (CompareStringOrdinal(n.c_str(), -1, L"Default", -1, TRUE) == CSTR_EQUAL)
            return DesktopKind::defaultDesktop;
        if (CompareStringOrdinal(n.c_str(), -1, L"Winlogon", -1, TRUE) == CSTR_EQUAL)
            return DesktopKind::winlogon;
        return DesktopKind::other;
    }

  public:
    ~ConsoleDesktopTracker() {
        if (current)
            CloseDesktop(current);
    }
    DesktopKind currentKind() const noexcept { return kind; }
    // Must be called on a thread that owns ZERO HWNDs (otherwise SetThreadDesktop fails with ERROR_BUSY).
    bool sync(ConsoleCapturer &capturer) noexcept {
        HDESK next = OpenInputDesktop(0, FALSE, MAXIMUM_ALLOWED);
        if (!next)
            next = OpenInputDesktop(0, FALSE,
                                    DESKTOP_READOBJECTS | DESKTOP_SWITCHDESKTOP | DESKTOP_WRITEOBJECTS |
                                        DESKTOP_ENUMERATE | DESKTOP_CREATEWINDOW | DESKTOP_HOOKCONTROL |
                                        DESKTOP_JOURNALRECORD | DESKTOP_JOURNALPLAYBACK);
        if (!next)
            return false;
        wchar_t buf[128]{};
        DWORD needed = 0;
        if (!GetUserObjectInformationW(next, UOI_NAME, buf, sizeof(buf) - sizeof(wchar_t), &needed)) {
            CloseDesktop(next);
            return false;
        }
        std::wstring nextName(buf);
        if (current && CompareStringOrdinal(name.c_str(), -1, nextName.c_str(), -1, TRUE) == CSTR_EQUAL) {
            CloseDesktop(next);
            return false;
        }
        capturer.resetAll();
        if (!SetThreadDesktop(next)) {
            std::cerr << "console-worker SetThreadDesktop failed err=" << GetLastError() << std::endl;
            CloseDesktop(next);
            return false;
        }
        if (current)
            CloseDesktop(current);
        current = next;
        name = std::move(nextName);
        kind = classify(name);
        std::string ascii;
        ascii.reserve(name.size());
        for (wchar_t ch : name)
            ascii.push_back(ch >= 32 && ch < 127 ? char(ch) : '?');
        std::cerr << "console-worker desktop=" << ascii << std::endl;
        return true;
    }
};

inline int runWorker(const char *rawNonce) {
    if (!rawNonce || !validNonce(rawNonce))
        return 64;
    const auto nonce = wideNonce(rawNonce);
    Handle mapping(OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, mapName(nonce).c_str()));
    Handle mutex(OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, lockName(nonce).c_str()));
    Handle ready(OpenEventW(EVENT_MODIFY_STATE, FALSE, readyName(nonce).c_str()));
    if (!mapping.valid() || !mutex.valid() || !ready.valid())
        return 65;
    const size_t totalBytes = sizeof(ConsoleFrameHeader) + maxBgraBytes;
    void *view = MapViewOfFile(mapping.value, FILE_MAP_ALL_ACCESS, 0, 0, totalBytes);
    if (!view)
        return 66;
    struct UnmapView {
        void *p;
        ~UnmapView() { UnmapViewOfFile(p); }
    } unmap{view};
    auto *header = static_cast<ConsoleFrameHeader *>(view);
    auto *pixels = static_cast<uint8_t *>(view) + sizeof(ConsoleFrameHeader);
    if (header->magic != frameMagic)
        return 67;

    // Wait briefly for the Session 0 control pipe to become connectable.
    const auto pName = pipeName(nonce);
    Handle pipe;
    for (int i = 0; i < 60 && !pipe.valid(); ++i) {
        HANDLE h = CreateFileW(pName.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            pipe.reset(h);
            break;
        }
        const DWORD err = GetLastError();
        if (err == ERROR_PIPE_BUSY)
            WaitNamedPipeW(pName.c_str(), 100);
        else
            Sleep(50);
    }
    if (!pipe.valid())
        return 68;
    DWORD mode = PIPE_READMODE_MESSAGE;
    SetNamedPipeHandleState(pipe.value, &mode, nullptr, nullptr);

    ConsoleCapturer capturer;
    ConsoleDesktopTracker tracker;
    std::unique_ptr<ad::input::WinSink> sink;
    ad::display::Bounds lastScreen{0, 0, 0, 0}, lastDesktop{0, 0, 0, 0};
    auto ensureSink = [&] {
        ad::display::Bounds screen{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        ad::display::Bounds desktop{GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                                    GetSystemMetrics(SM_CXVIRTUALSCREEN),
                                    GetSystemMetrics(SM_CYVIRTUALSCREEN)};
        if (!screen.valid() || !desktop.valid() || !desktop.contains(screen))
            return false;
        if (!sink || !(screen == lastScreen) || !(desktop == lastDesktop)) {
            sink = std::make_unique<ad::input::WinSink>(screen, desktop, nullptr, 1);
            lastScreen = screen;
            lastDesktop = desktop;
        }
        return true;
    };

    bool forceRefresh = true;
    bool running = true;
    std::vector<uint8_t> packet(maxControlPacket);
    EngineKind reportedEngine = EngineKind::none;

    while (running) {
        if (tracker.sync(capturer))
            forceRefresh = true;

        // Drain pending input/control packets from Session 0 on the active input desktop.
        for (int i = 0; i < 64 && running; ++i) {
            DWORD avail = 0;
            if (!PeekNamedPipe(pipe.value, nullptr, 0, nullptr, &avail, nullptr)) {
                running = false;
                break;
            }
            if (!avail)
                break;
            DWORD read = 0;
            if (!ReadFile(pipe.value, packet.data(), DWORD(packet.size()), &read, nullptr)) {
                const DWORD err = GetLastError();
                if (err == ERROR_MORE_DATA)
                    continue;
                running = false;
                break;
            }
            ControlKind kind{};
            ad::input::Event ev{};
            if (decodeControl(packet.data(), read, kind, ev)) {
                if (kind == ControlKind::stop) {
                    running = false;
                } else if (kind == ControlKind::refresh) {
                    forceRefresh = true;
                } else if (ensureSink()) {
                    (*sink)(ev, false);
                }
            }
            if (read)
                SecureZeroMemory(packet.data(), read);
        }
        if (!running)
            break;

        if (WaitForSingleObject(mutex.value, 0) == WAIT_OBJECT_0) {
            if (header->forceRefresh) {
                forceRefresh = true;
                header->forceRefresh = 0;
            }
            ReleaseMutex(mutex.value);
        }

        auto frame = capturer.capture(tracker.currentKind(), forceRefresh);
        if (frame.noDisplay) {
            if (WaitForSingleObject(mutex.value, 25) == WAIT_OBJECT_0) {
                header->noDisplay = 1;
                header->activeMonitors = frame.monitors;
                header->desktopKind = uint32_t(tracker.currentKind());
                ReleaseMutex(mutex.value);
            }
            Sleep(100);
            continue;
        }
        if (frame.published) {
            forceRefresh = false;
            if (frame.engine != reportedEngine) {
                reportedEngine = frame.engine;
                std::cerr << "console-worker engine=" << (frame.engine == EngineKind::dxgi ? "dxgi" : "gdi")
                          << " size=" << frame.width << "x" << frame.height << std::endl;
            }
            if (WaitForSingleObject(mutex.value, 50) == WAIT_OBJECT_0) {
                const size_t copyPitch = size_t(frame.width) * 4;
                const size_t bytes = copyPitch * frame.height;
                if (bytes <= maxBgraBytes) {
                    if (frame.pitch == copyPitch) {
                        std::memcpy(pixels, frame.bgra, bytes);
                    } else {
                        for (uint32_t y = 0; y < frame.height; ++y)
                            std::memcpy(pixels + y * copyPitch, frame.bgra + size_t(y) * frame.pitch,
                                        copyPitch);
                    }
                    header->width = frame.width;
                    header->height = frame.height;
                    header->pitch = uint32_t(copyPitch);
                    header->engine = uint32_t(frame.engine);
                    header->desktopKind = uint32_t(tracker.currentKind());
                    header->noDisplay = 0;
                    header->activeMonitors = frame.monitors;
                    header->seq = header->seq + 1;
                }
                ReleaseMutex(mutex.value);
                SetEvent(ready.value);
            }
            if (frame.engine == EngineKind::gdi)
                Sleep(16);
        } else if (tracker.currentKind() != DesktopKind::defaultDesktop || reportedEngine != EngineKind::dxgi) {
            Sleep(16);
        }
    }
    return 0;
}

class Bridge {
    std::wstring nonce;
    Handle mapping, mutex, ready, pipe, job, workerProcess, pipeEvent;
    void *view = nullptr;
    ConsoleFrameHeader *header = nullptr;
    uint8_t *sharedPixels = nullptr;
    DWORD workerSessionId = 0xFFFFFFFFu;
    bool pipeConnected = false;
    bool pendingAccept = false;
    OVERLAPPED acceptOv{};
    ULONGLONG nextEnsureAt = 0;
    ULONGLONG lastSubmit = 0;

    std::vector<uint8_t> cachedBgra;
    uint32_t lastSeq = 0;
    uint32_t sourceW = 1280, sourceH = 720;
    uint32_t targetW = 1280, targetH = 720;
    bool hasFrame = false, resizePending = false;
    std::unique_ptr<ad::display::DesktopPixels> sampling;
    uint32_t lastLoggedEngine = 0xFFFFFFFFu;
    uint32_t lastLoggedDesktop = 0xFFFFFFFFu;
    uint32_t lastLoggedW = 0, lastLoggedH = 0;
    uint32_t lastLoggedNoDisplay = 0xFFFFFFFFu;

    void logState(const ConsoleFrameHeader &h) noexcept {
        if (h.noDisplay != lastLoggedNoDisplay || h.engine != lastLoggedEngine ||
            h.desktopKind != lastLoggedDesktop || h.width != lastLoggedW || h.height != lastLoggedH) {
            lastLoggedNoDisplay = h.noDisplay;
            lastLoggedEngine = h.engine;
            lastLoggedDesktop = h.desktopKind;
            lastLoggedW = h.width;
            lastLoggedH = h.height;
            const char *desk = h.desktopKind == uint32_t(DesktopKind::defaultDesktop) ? "Default"
                               : h.desktopKind == uint32_t(DesktopKind::winlogon)     ? "Winlogon"
                               : h.desktopKind == uint32_t(DesktopKind::other)        ? "other"
                                                                                      : "unknown";
            const char *eng = h.engine == uint32_t(EngineKind::dxgi) ? "dxgi"
                              : h.engine == uint32_t(EngineKind::gdi) ? "gdi"
                                                                      : "none";
            if (h.noDisplay) {
                std::cerr << "console-bridge desktop=" << desk << " noDisplay=1 monitors=" << h.activeMonitors
                          << std::endl;
            } else if (h.seq > 0) {
                std::cerr << "console-bridge desktop=" << desk << " engine=" << eng << " size=" << h.width
                          << "x" << h.height << " monitors=" << h.activeMonitors << std::endl;
            }
        }
    }

    static std::wstring makeNonce() {
        uint8_t buf[16]{};
        randombytes_buf(buf, sizeof(buf));
        char hex[33]{};
        sodium_bin2hex(hex, sizeof(hex), buf, sizeof(buf));
        return wideNonce(hex);
    }

    static bool isWorkerAlive(HANDLE proc) noexcept {
        return proc && WaitForSingleObject(proc, 0) == WAIT_TIMEOUT;
    }

    void sendRaw(const uint8_t *data, size_t len) noexcept {
        if (!pipeConnected || !pipe.valid() || !len || len > maxControlPacket)
            return;
        OVERLAPPED ov{};
        Handle ev(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!ev.valid())
            return;
        ov.hEvent = ev.value;
        DWORD written = 0;
        if (!WriteFile(pipe.value, data, DWORD(len), &written, &ov)) {
            const DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                if (WaitForSingleObject(ev.value, 150) != WAIT_OBJECT_0) {
                    CancelIoEx(pipe.value, &ov);
                    return;
                }
                if (!GetOverlappedResult(pipe.value, &ov, &written, FALSE)) {
                    pipeConnected = false;
                    return;
                }
            } else {
                pipeConnected = false;
            }
        }
    }

    void stopWorker() noexcept {
        if (pipeConnected) {
            const uint8_t stopCmd = uint8_t(ControlKind::stop);
            sendRaw(&stopCmd, 1);
        }
        if (pendingAccept) {
            CancelIoEx(pipe.value, &acceptOv);
            pendingAccept = false;
        }
        if (pipeConnected) {
            DisconnectNamedPipe(pipe.value);
            pipeConnected = false;
        } else if (pipe.valid()) {
            DisconnectNamedPipe(pipe.value);
        }
        if (workerProcess.valid()) {
            if (WaitForSingleObject(workerProcess.value, 300) == WAIT_TIMEOUT) {
                TerminateProcess(workerProcess.value, 1);
                WaitForSingleObject(workerProcess.value, 500);
            }
            workerProcess.reset();
        }
        workerSessionId = 0xFFFFFFFFu;
    }

    bool spawnInConsole(DWORD consoleSid) noexcept {
        enablePrivilege(L"SeTcbPrivilege");
        enablePrivilege(L"SeAssignPrimaryTokenPrivilege");
        enablePrivilege(L"SeIncreaseQuotaPrivilege");

        std::array<wchar_t, 32768> selfExe{};
        DWORD exeLen = GetModuleFileNameW(nullptr, selfExe.data(), DWORD(selfExe.size()));
        if (!exeLen || exeLen >= selfExe.size())
            return false;

        auto launchWithToken = [&](HANDLE targetToken, const wchar_t *desktop) -> bool {
            std::wstring cmd = L"\"" + std::wstring(selfExe.data()) + L"\" --console-worker " + nonce;
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.lpDesktop = const_cast<LPWSTR>(desktop);
            PROCESS_INFORMATION pi{};
            if (!CreateProcessAsUserW(targetToken, selfExe.data(), cmd.data(), nullptr, nullptr, FALSE,
                                      CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
                return false;
            }
            Handle thread(pi.hThread);
            Handle proc(pi.hProcess);
            if (!AssignProcessToJobObject(job.value, proc.value)) {
                TerminateProcess(proc.value, 1);
                return false;
            }
            // Arm ConnectNamedPipe while the worker is still suspended so it cannot
            // race ahead of pipe listening after a session handoff.
            if (pendingAccept) {
                CancelIoEx(pipe.value, &acceptOv);
                pendingAccept = false;
            }
            DisconnectNamedPipe(pipe.value);
            ResetEvent(pipeEvent.value);
            acceptOv = {};
            acceptOv.hEvent = pipeEvent.value;
            pipeConnected = false;
            if (ConnectNamedPipe(pipe.value, &acceptOv)) {
                pipeConnected = true;
            } else {
                const DWORD err = GetLastError();
                if (err == ERROR_PIPE_CONNECTED)
                    pipeConnected = true;
                else if (err == ERROR_IO_PENDING)
                    pendingAccept = true;
            }
            if (ResumeThread(thread.value) == DWORD(-1)) {
                if (pendingAccept) {
                    CancelIoEx(pipe.value, &acceptOv);
                    pendingAccept = false;
                }
                DisconnectNamedPipe(pipe.value);
                pipeConnected = false;
                TerminateProcess(proc.value, 1);
                return false;
            }
            workerProcess = std::move(proc);
            workerSessionId = consoleSid;
            return true;
        };

        bool started = false;
        // Preferred: duplicate our own SYSTEM token and retarget it to consoleSid.
        HANDLE rawSelf = nullptr;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &rawSelf)) {
            Handle selfTok(rawSelf);
            HANDLE rawPrimary = nullptr;
            if (DuplicateTokenEx(selfTok.value, MAXIMUM_ALLOWED, nullptr, SecurityIdentification,
                                 TokenPrimary, &rawPrimary)) {
                Handle primary(rawPrimary);
                if (SetTokenInformation(primary.value, TokenSessionId, &consoleSid, sizeof(consoleSid)))
                    started = launchWithToken(primary.value, L"winsta0\\default") ||
                              launchWithToken(primary.value, L"winsta0\\Winlogon");
            }
        }
        // Fallback: borrow winlogon.exe token from consoleSid.
        if (!started) {
            const DWORD winlogonPid = findWinlogonPid(consoleSid);
            if (winlogonPid) {
                HANDLE rawProc = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, winlogonPid);
                if (!rawProc)
                    rawProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, winlogonPid);
                if (rawProc) {
                    Handle wlProc(rawProc);
                    HANDLE rawTok = nullptr;
                    if (OpenProcessToken(wlProc.value, TOKEN_DUPLICATE | TOKEN_QUERY, &rawTok)) {
                        Handle wlTok(rawTok);
                        HANDLE rawPrimary = nullptr;
                        if (DuplicateTokenEx(wlTok.value, MAXIMUM_ALLOWED, nullptr, SecurityIdentification,
                                             TokenPrimary, &rawPrimary)) {
                            Handle primary(rawPrimary);
                            started = launchWithToken(primary.value, L"winsta0\\Winlogon");
                        }
                    }
                }
            }
        }
        if (!started) {
            std::cerr << "console-bridge spawn failed sid=" << consoleSid << " err=" << GetLastError()
                      << std::endl;
            return false;
        }
        std::cerr << "console-bridge spawned sid=" << consoleSid << std::endl;
        if (WaitForSingleObject(mutex.value, 25) == WAIT_OBJECT_0) {
            header->forceRefresh = 1;
            ReleaseMutex(mutex.value);
        }
        return true;
    }

  public:
    Bridge() : nonce(makeNonce()) {
        SystemSecurity sec;
        const size_t totalBytes = sizeof(ConsoleFrameHeader) + maxBgraBytes;
        const DWORD hi = DWORD(totalBytes >> 32), lo = DWORD(totalBytes & 0xFFFFFFFFu);
        mapping.reset(CreateFileMappingW(INVALID_HANDLE_VALUE, sec.get(), PAGE_READWRITE, hi, lo,
                                         mapName(nonce).c_str()));
        t::require(mapping.valid());
        view = MapViewOfFile(mapping.value, FILE_MAP_ALL_ACCESS, 0, 0, totalBytes);
        t::require(view != nullptr);
        header = static_cast<ConsoleFrameHeader *>(view);
        sharedPixels = static_cast<uint8_t *>(view) + sizeof(ConsoleFrameHeader);
        std::memset(header, 0, sizeof(ConsoleFrameHeader));
        header->magic = frameMagic;
        header->forceRefresh = 1;

        mutex.reset(CreateMutexW(sec.get(), FALSE, lockName(nonce).c_str()));
        ready.reset(CreateEventW(sec.get(), FALSE, FALSE, readyName(nonce).c_str()));
        pipeEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        pipe.reset(CreateNamedPipeW(pipeName(nonce).c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED,
                                    PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT |
                                        PIPE_REJECT_REMOTE_CLIENTS,
                                    1, DWORD(maxControlPacket), 0, 0, sec.get()));
        job.reset(CreateJobObjectW(nullptr, nullptr));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION policy{};
        policy.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        t::require(mutex.valid() && ready.valid() && pipeEvent.valid() && pipe.valid() && job.valid() &&
                   SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &policy,
                                           sizeof(policy)));
        sampling = std::make_unique<ad::display::DesktopPixels>(sourceW, sourceH,
                                                                ad::display::Rotation::upright);
    }

    Bridge(const Bridge &) = delete;
    ~Bridge() {
        stopWorker();
        if (view)
            UnmapViewOfFile(view);
    }

    unsigned width() const noexcept { return sourceW; }
    unsigned height() const noexcept { return sourceH; }
    unsigned outputWidth() const noexcept { return targetW; }
    unsigned outputHeight() const noexcept { return targetH; }

    void resize(unsigned w, unsigned h) {
        t::require(w >= 16 && h >= 16 && w <= sourceW && h <= sourceH && w <= maxFrameWidth &&
                   h <= maxFrameHeight && !((w | h) & 1));
        if (w == targetW && h == targetH)
            return;
        targetW = w;
        targetH = h;
        resizePending = hasFrame;
    }

    void pump() noexcept {
        if (pendingAccept && WaitForSingleObject(pipeEvent.value, 0) == WAIT_OBJECT_0) {
            DWORD unused = 0;
            pendingAccept = false;
            pipeConnected = GetOverlappedResult(pipe.value, &acceptOv, &unused, FALSE) != FALSE;
        }
        const ULONGLONG now = GetTickCount64();
        if (now < nextEnsureAt)
            return;
        nextEnsureAt = now + 50;

        // Strictly bound to the physical/virtual Console session (never follows RDP).
        const DWORD consoleSid = WTSGetActiveConsoleSessionId();
        if (consoleSid == 0xFFFFFFFFu) {
            if (workerProcess.valid())
                stopWorker();
            return;
        }
        if (workerSessionId != consoleSid || !isWorkerAlive(workerProcess.value)) {
            if (workerProcess.valid()) {
                std::cerr << "console-bridge session handoff " << workerSessionId << " -> " << consoleSid
                          << std::endl;
                stopWorker();
            }
            spawnInConsole(consoleSid);
        }
    }

    void waitInitialDimensions(std::chrono::milliseconds timeout) noexcept {
        const auto until = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < until) {
            pump();
            if (WaitForSingleObject(mutex.value, 25) == WAIT_OBJECT_0) {
                const ConsoleFrameHeader snap = *header;
                ReleaseMutex(mutex.value);
                logState(snap);
                if (snap.seq > 0 && !snap.noDisplay && snap.width >= 16 && snap.height >= 16 &&
                    snap.width <= maxFrameWidth && snap.height <= maxFrameHeight) {
                    sourceW = targetW = snap.width;
                    sourceH = targetH = snap.height;
                    sampling = std::make_unique<ad::display::DesktopPixels>(
                        sourceW, sourceH, ad::display::Rotation::upright);
                    return;
                }
            }
            WaitForSingleObject(ready.value, 30);
        }
    }

    bool next(unsigned, bool key, std::span<unsigned char> nv12Out, bool &sizeChanged) {
        sizeChanged = false;
        pump();
        bool copied = false;
        if (WaitForSingleObject(mutex.value, 10) == WAIT_OBJECT_0) {
            const ConsoleFrameHeader snap = *header;
            const uint32_t seq = snap.seq;
            const uint32_t w = snap.width;
            const uint32_t h = snap.height;
            const uint32_t noDisp = snap.noDisplay;
            if (seq != 0 && !noDisp && w >= 16 && h >= 16 && w <= maxFrameWidth && h <= maxFrameHeight) {
                const size_t bytes = size_t(w) * h * 4;
                if (w != sourceW || h != sourceH) {
                    cachedBgra.resize(bytes);
                    std::memcpy(cachedBgra.data(), sharedPixels, bytes);
                    sourceW = w;
                    sourceH = h;
                    sampling = std::make_unique<ad::display::DesktopPixels>(
                        sourceW, sourceH, ad::display::Rotation::upright);
                    lastSeq = seq;
                    hasFrame = true;
                    sizeChanged = true;
                    ReleaseMutex(mutex.value);
                    logState(snap);
                    return false;
                }
                if (seq != lastSeq) {
                    if (cachedBgra.size() != bytes)
                        cachedBgra.resize(bytes);
                    std::memcpy(cachedBgra.data(), sharedPixels, bytes);
                    lastSeq = seq;
                    hasFrame = true;
                    copied = true;
                }
            }
            ReleaseMutex(mutex.value);
            logState(snap);
        }
        if (!hasFrame)
            return false;
        const ULONGLONG now = GetTickCount64();
        if (!copied && !key && !resizePending && now - lastSubmit < 1000)
            return false;
        t::require(nv12Out.size() == size_t(targetW) * targetH * 3 / 2);
        sampling->nv12(cachedBgra, size_t(sourceW) * 4, nv12Out, targetW, targetH);
        resizePending = false;
        lastSubmit = now;
        return true;
    }

    static bool sendSas() noexcept {
        using SendSasFn = VOID(WINAPI *)(BOOL);
        static HMODULE mod = LoadLibraryW(L"sas.dll");
        static auto fn = mod ? std::bit_cast<SendSasFn>(GetProcAddress(mod, "SendSAS")) : nullptr;
        if (!fn) {
            std::cerr << "console-bridge SendSAS unavailable" << std::endl;
            return false;
        }
        fn(FALSE);
        return true;
    }

    bool sendInput(const ad::input::Event &event, bool) noexcept {
        if (auto s = std::get_if<ad::input::System>(&event)) {
            if (s->action == 4)
                return sendSas();
            return true;
        }
        std::vector<uint8_t> packet;
        if (!encodeControl(event, packet))
            return true;
        sendRaw(packet.data(), packet.size());
        if (!packet.empty())
            SecureZeroMemory(packet.data(), packet.size());
        // Always return true across transient Console session switches so HostInput stays active.
        return true;
    }
};

} // namespace ad::console
#endif
