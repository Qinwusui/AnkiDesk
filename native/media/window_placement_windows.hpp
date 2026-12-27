#pragma once
#include "window_placement.hpp"
#include <array>
#include <windows.h>
namespace ad::display {
// Local Viewer only. Menu IDs select monitor handles from this process, never
// an index provided over the data channel. Don't hold an HMONITOR across a
// display configuration change. Keep menu callbacks bounded and nonthrowing.
class LocalDisplays {
    static constexpr UINT first = 0xb000, stride = 16;
    std::array<HMONITOR, 64> monitors{};
    unsigned count = 0;
    HMONITOR current = nullptr;
    HMENU menu = nullptr;
    bool placing = false, repairPending = false, repairOnRestore = false, inMove = false;
    // Work-area snapshots are separate from the system menu. Never repopulate
    // the menu's command table while a stale click might still be queued.
    struct Areas {
        std::array<Rect, 64> values{};
        size_t count = 0;
    };
    static Rect bounds(const RECT &r) {
        return {double(r.left), double(r.top), double(r.right) - r.left, double(r.bottom) - r.top};
    }
    static BOOL CALLBACK collectWork(HMONITOR monitor, HDC, LPRECT, LPARAM ctx) {
        auto &areas = *reinterpret_cast<Areas *>(ctx);
        MONITORINFOEXW mi{};
        if (areas.count == areas.values.size() || !info(monitor, mi))
            return FALSE;
        areas.values[areas.count++] = bounds(mi.rcWork);
        return TRUE;
    }
    static BOOL CALLBACK collect(HMONITOR monitor, HDC, LPRECT, LPARAM ctx) {
        auto &self = *reinterpret_cast<LocalDisplays *>(ctx);
        if (self.count == self.monitors.size())
            return FALSE;
        self.monitors[self.count++] = monitor;
        return TRUE;
    }
    static bool info(HMONITOR monitor, MONITORINFOEXW &mi) {
        mi.cbSize = sizeof(mi);
        return monitor && GetMonitorInfoW(monitor, &mi) && mi.rcWork.right > mi.rcWork.left &&
               mi.rcWork.bottom > mi.rcWork.top;
    }
    void refresh(HWND window) {
        count = 0;
        if (!menu)
            return;
        while (GetMenuItemCount(menu) > 0)
            if (!DeleteMenu(menu, 0, MF_BYPOSITION))
                return;
        if (!EnumDisplayMonitors(nullptr, nullptr, collect, LPARAM(this))) {
            count = 0;
            return;
        }
        auto here = MonitorFromWindow(window, MONITOR_DEFAULTTONULL);
        for (unsigned i = 0; i < count; ++i) {
            MONITORINFOEXW mi{};
            if (!info(monitors[i], mi))
                continue;
            wchar_t label[128]{};
            auto id = wcsrchr(mi.szDevice, L'\\');
            swprintf(label, std::size(label), L"%ls  ·  %ld × %ld%ls", id ? id + 1 : mi.szDevice,
                     mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                     (mi.dwFlags & MONITORINFOF_PRIMARY) ? L"  ·  主屏幕" : L"");
            AppendMenuW(menu, MF_STRING | (monitors[i] == here ? MF_CHECKED : 0), first + stride * i, label);
        }
    }
    void place(HWND window, HMONITOR monitor, unsigned width, unsigned height) {
        MONITORINFOEXW mi{};
        if (!info(monitor, mi) || !width || !height)
            return;
        if (IsZoomed(window))
            ShowWindow(window, SW_RESTORE);
        if (!info(monitor, mi))
            return;
        const auto &work = mi.rcWork;
        // First move centers the window on the destination. Then query its
        // actual DPI, including mixed-DPI layouts, and fit the client frame.
        placing = true;
        for (int pass = 0; pass < 2; ++pass) {
            auto dpi = GetDpiForWindow(window);
            RECT outer{};
            if (!dpi || !AdjustWindowRectExForDpi(&outer, DWORD(GetWindowLongPtrW(window, GWL_STYLE)), FALSE,
                                                  DWORD(GetWindowLongPtrW(window, GWL_EXSTYLE)), dpi))
                break;
            auto rect = fitWindow({double(work.left), double(work.top), double(work.right - work.left),
                                   double(work.bottom - work.top)},
                                  {double(width), double(height)},
                                  {double(outer.right - outer.left), double(outer.bottom - outer.top)},
                                  MulDiv(460, dpi, 96));
            if (!rect ||
                !SetWindowPos(window, nullptr, int(rect->x), int(rect->y), int(rect->w), int(rect->h),
                              SWP_NOZORDER | SWP_NOACTIVATE) ||
                GetDpiForWindow(window) == dpi)
                break;
        }
        placing = false;
    }

  public:
    bool transitioning() const { return placing || inMove || repairPending; }
    // Process the latest topology after draining system messages. Never move
    // an iconic or maximized window; repair its normal frame on restore.
    void settle(HWND window) {
        if (!repairPending || placing || inMove || IsIconic(window))
            return;
        if (IsZoomed(window)) {
            repairOnRestore = true;
            repairPending = false;
            return;
        }
        RECT previous{};
        Areas areas;
        if (!GetWindowRect(window, &previous) ||
            !EnumDisplayMonitors(nullptr, nullptr, collectWork, LPARAM(&areas)))
            return;
        auto target = recoverWindow(bounds(previous), std::span(areas.values).first(areas.count));
        if (!target)
            return;
        repairPending = false;
        if (target->x == previous.left && target->y == previous.top &&
            target->x + target->w == previous.right && target->y + target->h == previous.bottom)
            return;
        placing = true;
        if (!SetWindowPos(window, nullptr, int(target->x), int(target->y), int(target->w), int(target->h),
                          SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER))
            repairPending = true;
        placing = false;
    }
    void install(HWND window) {
        current = MonitorFromWindow(window, MONITOR_DEFAULTTONULL);
        const auto system = GetSystemMenu(window, FALSE);
        menu = CreatePopupMenu();
        if (!menu)
            return;
        if (!system || !AppendMenuW(system, MF_POPUP, UINT_PTR(menu), L"移到本机屏幕")) {
            DestroyMenu(menu);
            menu = nullptr;
        }
        // Ownership passes to the system menu on success. Seed its contents
        // so the submenu is reachable before the first WM_INITMENUPOPUP.
        refresh(window);
    }
    bool handle(HWND window, UINT msg, WPARAM w, LPARAM l, unsigned width, unsigned height, auto reset) {
        if (msg == WM_INITMENUPOPUP && menu && HMENU(w) == menu) {
            refresh(window);
        } else if (msg == WM_SYSCOMMAND && w >= first && w < first + stride * monitors.size()) {
            auto index = (w - first) / stride;
            if (index < count && !IsIconic(window) && GetForegroundWindow() == window) {
                reset();
                place(window, monitors[index], width, height);
            }
            count = 0;
            return true;
        } else if (msg == WM_ENTERSIZEMOVE) {
            inMove = true;
            reset();
        } else if (msg == WM_EXITSIZEMOVE) {
            inMove = false;
        } else if (msg == WM_SIZE && w == SIZE_RESTORED && repairOnRestore) {
            repairOnRestore = false;
            repairPending = true;
            reset();
        } else if (msg == WM_DISPLAYCHANGE || msg == WM_DPICHANGED ||
                   (msg == WM_SETTINGCHANGE && w == SPI_SETWORKAREA)) {
            count = 0;
            current = nullptr;
            if (msg != WM_DPICHANGED || (!inMove && !placing))
                repairPending = true;
            reset();
            if (msg == WM_DPICHANGED) {
                auto rect = reinterpret_cast<const RECT *>(l);
                if (rect && !placing && !IsIconic(window) && !IsZoomed(window) && validLocalRect(bounds(*rect))) {
                    placing = true;
                    SetWindowPos(window, nullptr, rect->left, rect->top, rect->right - rect->left,
                                 rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
                    placing = false;
                }
                return true;
            }
        } else if (msg == WM_WINDOWPOSCHANGED && !IsIconic(window)) {
            auto here = MonitorFromWindow(window, MONITOR_DEFAULTTONULL);
            if (here != current) {
                current = here;
                reset();
            }
        }
        return false;
    }
};
} // namespace ad::display
