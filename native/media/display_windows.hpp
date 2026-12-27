#pragma once
#include "display_geometry.hpp"
#include <dxgi1_2.h>
#include <functional>
#include <optional>
#include <string>

namespace ad::display {
// Local-only handles. Never accept an output ID, coordinates or adapter index
// supplied by the peer. Keep the selected COM objects until the session ends.
struct WindowsDisplay {
    video::ComPtr<IDXGIFactory1> factory;
    video::ComPtr<IDXGIAdapter1> adapter;
    video::ComPtr<IDXGIOutput1> output;
    HMONITOR monitor;
    Bounds screen, desktop;
    Rotation rotation;
    std::wstring name;
    bool primary;
    int count;
    static Bounds virtualDesktop() {
        return {GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN)};
    }
    static std::optional<Rotation> orientation(DXGI_MODE_ROTATION r) {
        switch (r) {
        case DXGI_MODE_ROTATION_IDENTITY:
            return Rotation::upright;
        case DXGI_MODE_ROTATION_ROTATE90:
            return Rotation::right;
        case DXGI_MODE_ROTATION_ROTATE180:
            return Rotation::inverted;
        case DXGI_MODE_ROTATION_ROTATE270:
            return Rotation::left;
        default:
            return {};
        }
    }
    bool current() const {
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        DXGI_OUTPUT_DESC desc{};
        return factory->IsCurrent() && GetSystemMetrics(SM_CMONITORS) == count &&
               desktop == virtualDesktop() && GetMonitorInfoW(monitor, &info) && name == info.szDevice &&
               bool(info.dwFlags & MONITORINFOF_PRIMARY) == primary && info.rcMonitor.left == screen.x &&
               info.rcMonitor.top == screen.y && info.rcMonitor.right == screen.x + screen.w &&
               info.rcMonitor.bottom == screen.y + screen.h && SUCCEEDED(output->GetDesc(&desc)) &&
               desc.AttachedToDesktop && desc.Monitor == monitor && name == desc.DeviceName &&
               EqualRect(&info.rcMonitor, &desc.DesktopCoordinates) && orientation(desc.Rotation) == rotation;
    }
    std::wstring label() const {
        auto id = name.substr(name.find_last_of(L'\\') + 1);
        return id + (primary ? L"  ·  主屏幕  ·  " : L"  ·  ") + std::to_wstring(screen.w) + L" × " +
               std::to_wstring(screen.h) + L"  ·  (" + std::to_wstring(screen.x) + L", " +
               std::to_wstring(screen.y) + L")";
    }
    static std::vector<WindowsDisplay> available() {
        std::vector<WindowsDisplay> result;
        video::ComPtr<IDXGIFactory1> factory;
        video::check(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())));
        const auto desktop = virtualDesktop();
        const int count = GetSystemMetrics(SM_CMONITORS);
        if (!desktop.valid() || count <= 0 || count > 64)
            return {};
        for (unsigned a = 0; a < 64; ++a) {
            video::ComPtr<IDXGIAdapter1> adapter;
            auto hr = factory->EnumAdapters1(a, &adapter);
            if (hr == DXGI_ERROR_NOT_FOUND)
                break;
            video::check(hr);
            for (unsigned i = 0; i < 64; ++i) {
                video::ComPtr<IDXGIOutput> raw;
                hr = adapter->EnumOutputs(i, &raw);
                if (hr == DXGI_ERROR_NOT_FOUND)
                    break;
                video::check(hr);
                DXGI_OUTPUT_DESC desc{};
                video::ComPtr<IDXGIOutput1> output;
                if (FAILED(raw->GetDesc(&desc)) || !desc.AttachedToDesktop || !desc.Monitor ||
                    FAILED(raw.As(&output)))
                    continue;
                const auto r = orientation(desc.Rotation);
                const auto &rect = desc.DesktopCoordinates;
                int64_t w = int64_t(rect.right) - rect.left, h = int64_t(rect.bottom) - rect.top;
                if (!r || w < 16 || h < 16 || w > 16384 || h > 16384)
                    continue;
                Bounds screen{rect.left, rect.top, int32_t(w), int32_t(h)};
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (!desktop.contains(screen) || !GetMonitorInfoW(desc.Monitor, &mi))
                    continue;
                WindowsDisplay item{factory,      adapter,         output,
                                    desc.Monitor, screen,          desktop,
                                    *r,           desc.DeviceName, bool(mi.dwFlags & MONITORINFOF_PRIMARY),
                                    count};
                if (!item.current())
                    continue;
                for (const auto &previous : result)
                    if (item.monitor == previous.monitor || item.name == previous.name ||
                        item.screen == previous.screen)
                        return {}; // Ambiguous clone: never guess which output was approved.
                result.push_back(std::move(item));
            }
        }
        std::stable_sort(result.begin(), result.end(),
                         [](const auto &a, const auto &b) { return a.primary > b.primary; });
        return result;
    }
};

class DisplayPicker {
    std::vector<WindowsDisplay> displays = WindowsDisplay::available();
    std::function<bool()> connected;
    std::wstring identity;
    bool control;
    std::wstring previous;
    unsigned step = 0, total = 1;
    ULONGLONG expires = GetTickCount64() + 40000;
    std::optional<WindowsDisplay> selected;
    bool initialize(HWND h) const {
        const auto combo = GetDlgItem(h, 204);
        if (total > 1) {
            const auto title = L"AnkiDesk · 选择共享的显示器 (" + std::to_wstring(step + 1) + L" / " +
                               std::to_wstring(total) + L")";
            if (!SetWindowTextW(h, title.c_str()) ||
                !SetDlgItemTextW(h, 203, L"对方可切换或同时查看全部所选屏幕，包括通知。") ||
                !SetDlgItemTextW(h, 206, step + 1 == total ? L"确认全部共享" : L"选定并继续"))
                return false;
        }
        const auto detail = previous.empty() ? identity : identity + L"\n已选：" + previous;
        if (!combo || !SetDlgItemTextW(h, 202, detail.c_str()) ||
            !SetDlgItemTextW(h, 205,
                             control
                                 ? L"允许对方操作鼠标和键盘、打开应用和修改文件。键盘快捷键可能影响其他屏幕。"
                                   L"请先关闭敏感内容。可随时停止共享。"
                                 : L"仅允许查看，不允许操作键盘和鼠标。请先关闭敏感内容。可随时停止共享。"))
            return false;
        for (size_t i = 0; i < displays.size(); ++i) {
            const auto label = displays[i].label();
            if (SendMessageW(combo, CB_ADDSTRING, 0, LPARAM(label.c_str())) != LRESULT(i))
                return false;
        }
        if (!GetDlgItem(h, IDCANCEL) || !GetDlgItem(h, 206) || SendMessageW(combo, CB_SETCURSEL, 0, 0) != 0 ||
            !SetTimer(h, 1, 250, nullptr))
            return false;
        SendMessageW(h, DM_SETDEFID, IDCANCEL, 0);
        SetFocus(GetDlgItem(h, IDCANCEL));
        return GetFocus() == GetDlgItem(h, IDCANCEL);
    }
    bool live() const { return GetTickCount64() < expires && connected(); }
    static INT_PTR CALLBACK dialog(HWND h, UINT msg, WPARAM w, LPARAM l) noexcept {
        auto self = reinterpret_cast<DisplayPicker *>(GetWindowLongPtrW(h, DWLP_USER));
        try {
            if (msg == WM_INITDIALOG) {
                self = reinterpret_cast<DisplayPicker *>(l);
                SetWindowLongPtrW(h, DWLP_USER, l);
                if (!self->initialize(h))
                    EndDialog(h, IDCANCEL);
                return FALSE; // focus was explicitly placed on Cancel
            }
            if (!self)
                return FALSE;
            if (msg == WM_DISPLAYCHANGE || msg == WM_CLOSE || (msg == WM_TIMER && !self->live()) ||
                (msg == WM_COMMAND && LOWORD(w) == IDCANCEL)) {
                EndDialog(h, IDCANCEL);
                return TRUE;
            }
            if (msg == WM_COMMAND && LOWORD(w) == 206 && HIWORD(w) == BN_CLICKED &&
                reinterpret_cast<HWND>(l) == GetDlgItem(h, 206)) {
                const LRESULT idx = SendDlgItemMessageW(h, 204, CB_GETCURSEL, 0, 0);
                if (idx >= 0 && size_t(idx) < self->displays.size() && self->live() &&
                    self->displays[idx].current())
                    self->selected = self->displays[idx];
                EndDialog(h, self->selected ? IDOK : IDCANCEL);
                return TRUE;
            }
        } catch (...) {
            EndDialog(h, IDCANCEL);
            return TRUE;
        }
        return FALSE;
    }

  public:
    DisplayPicker(bool allowInput, const std::string &peer, std::function<bool()> alive)
        : connected(std::move(alive)), identity(L"请求设备：" + std::wstring(peer.begin(), peer.end())),
          control(allowInput) {}
    std::vector<WindowsDisplay> chooseMany(unsigned count) {
        if (count < 2 || count > 3 || displays.size() < count)
            return {};
        std::vector<WindowsDisplay> approved;
        total = count;
        for (step = 0; step < total; step++) {
            selected.reset();
            auto choice = choose();
            if (!choice)
                return {};
            auto monitor = choice->monitor;
            if (!previous.empty())
                previous += L"、";
            previous += choice->name.substr(choice->name.find_last_of(L'\\') + 1);
            std::erase_if(displays, [&](auto &d) { return d.monitor == monitor; });
            approved.push_back(std::move(*choice));
        }
        if (!std::all_of(approved.begin(), approved.end(), [](auto &d) { return d.current(); }))
            return {};
        std::stable_sort(approved.begin(), approved.end(),
                         [](auto &a, auto &b) { return a.primary > b.primary; });
        return approved;
    }
    std::optional<WindowsDisplay> choose() {
        if (displays.empty() || !live() ||
            DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(201), nullptr, dialog,
                            LPARAM(this)) != IDOK ||
            !selected || !live() || !selected->current())
            return {};
        return std::move(selected);
    }
};
} // namespace ad::display
