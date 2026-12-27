#pragma once
#include "../ui/fluent_windows.hpp"
#include <cstdio>

namespace ad::notice {
// The host thread owns this session state; no Win32 callback may call the
// encoder, a file picker or a transport directly (including during a drag).
struct Session {
    ULONGLONG started = GetTickCount64();
    std::wstring peer;
    bool active = false, control = false, holding = false, paused = false, clipboard = false, relay = false;
    bool toggleInput = false, toggleClipboard = false, transfers = false;
    int rtt = -1;
};
class Panel {
    enum Hit { none, header, fold, pin, input, clip, files, stop };
    HWND hwnd = nullptr;
    HMONITOR monitor{};
    Session *session{};
    bool expanded = true, pinned = false, glass = false, dragging = false;
    Hit hover = none, pressed = none;
    POINT origin{}, offset{}, anchor{};
    ULONGLONG idle = 0, shownSecond = 0;
    unsigned width = 0, height = 0, fps10 = 0, kbps = 0;
    UINT dpi = 96;
    static constexpr int panelW = 300, panelH = 256, tagW = 132, tagH = 38;
    static RECT area(Hit hit) {
        switch (hit) {
        case fold:
            return {256, 7, 290, 39};
        case pin:
            return {194, 9, 250, 37};
        case input:
            return {16, 133, 148, 166};
        case clip:
            return {152, 133, 284, 166};
        case files:
            return {16, 172, 284, 203};
        case stop:
            return {16, 211, 284, 244};
        default:
            return {};
        }
    }
    RECT scaled(Hit part) const {
        auto r = area(part);
        return {fluent::px(r.left, dpi), fluent::px(r.top, dpi), fluent::px(r.right, dpi),
                fluent::px(r.bottom, dpi)};
    }
    Hit hit(POINT p) const {
        RECT r{};
        GetClientRect(hwnd, &r);
        if (!PtInRect(&r, p))
            return none;
        if (!expanded)
            return fold;
        for (Hit part : {fold, pin, input, clip, files, stop}) {
            RECT a = scaled(part);
            if (PtInRect(&a, p))
                return part;
        }
        return header;
    }
    void place(bool reset) {
        MONITORINFO m{};
        m.cbSize = sizeof(m);
        if (!GetMonitorInfoW(monitor, &m)) {
            DestroyWindow(hwnd);
            return;
        }
        dpi = GetDpiForWindow(hwnd);
        auto &r = m.rcWork;
        const int w = fluent::px(expanded ? panelW : tagW, dpi),
                  h = fluent::px(expanded ? panelH : tagH, dpi);
        const int gap = fluent::px(14, dpi);
        if (reset)
            anchor = {r.right - gap, r.bottom - gap};
        // Retain the bottom-right anchor as the panel folds upwards. Do not
        // enter a modal move loop: the same thread services RTC heartbeats.
        anchor.x = std::clamp(anchor.x, std::min(r.right, r.left + w), r.right);
        anchor.y = std::clamp(anchor.y, std::min(r.bottom, r.top + h), r.bottom);
        if (!SetWindowPos(hwnd, HWND_TOPMOST, anchor.x - w, anchor.y - h, w, h, SWP_NOACTIVATE)) {
            DestroyWindow(hwnd);
            return;
        }
        if (!dragging)
            fluent::shape(hwnd, w, h, fluent::px(expanded ? 14 : 18, dpi), glass);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void paint(HDC dc) {
        RECT r{};
        GetClientRect(hwnd, &r);
        fluent::Canvas c(hwnd, dc, r.right, r.bottom, glass);
        auto &t = c.color;
        auto &s = *session;
        const bool controlling = s.control && !s.paused && !s.holding;
        auto label = !s.active   ? L"正在连接"
                     : s.holding ? L"正在恢复"
                     : s.paused  ? L"控制已暂停"
                     : s.control ? L"正在被控"
                                 : L"只读共享";
        c.fill(r, t.bg, expanded ? 14 : 18, t.line);
        int y = expanded ? 23 : 19;
        c.fill(c.box(15, y - 4, 8, 8), controlling ? t.danger : t.accent, 4);
        c.text(c.box(31, y - 14, 82, 28), label, t.ink, 14, true);
        int x = expanded ? 273 : 112;
        if (hover == fold)
            c.fill(c.box(x - 12, y - 12, 24, 24), t.hover, 7);
        auto fg = hover == fold ? t.onHover() : t.ink;
        int delta = expanded ? 3 : -3;
        c.line(x - 5, y - delta, x, y + delta, fg, 2);
        c.line(x, y + delta, x + 5, y - delta, fg, 2);
        if (!expanded)
            return;
        auto seconds = (GetTickCount64() - s.started) / 1000;
        wchar_t duration[32];
        swprintf(duration, 32, L"%02llu:%02llu:%02llu", seconds / 3600, seconds / 60 % 60, seconds % 60);
        c.text(c.box(114, 9, 78, 28), duration, t.muted, 12);
        c.button(scaled(pin), pinned ? L"已固定" : L"固定", hover == pin, false, pinned);
        c.fill(c.box(16, 47, 268, 78), t.card, 9, t.line);
        c.text(c.box(27, 53, 242, 22), s.peer.empty() ? L"远程设备" : s.peer, t.ink, 14, true);
        std::wstring route = s.relay ? L"中继" : L"直连";
        if (s.rtt >= 0)
            route += L"  ·  " + std::to_wstring(s.rtt) + L" ms";
        if (kbps)
            route += L"  ·  " + std::to_wstring(kbps) + L" kbps";
        c.text(c.box(27, 77, 244, 19), s.holding ? L"等待网络恢复…" : route, t.muted, 12);
        auto quality = width ? std::to_wstring(width) + L" × " + std::to_wstring(height) + L"  ·  " +
                                   std::to_wstring((fps10 + 5) / 10) + L" FPS  ·  H.264"
                             : L"正在获取画质信息…";
        c.text(c.box(27, 97, 244, 19), quality, t.muted, 12);
        if (!s.active || s.holding)
            c.text(scaled(input), L"等待连接", t.muted, 13, false, DT_CENTER);
        else if (s.control)
            c.button(scaled(input), s.paused ? L"恢复控制" : L"暂停控制", hover == input, false, s.paused);
        else
            c.text(scaled(input), L"仅查看", t.muted, 13, false, DT_CENTER);
        if (s.active && !s.holding) {
            c.button(scaled(clip), s.clipboard ? L"剪贴板同步：开" : L"剪贴板同步：关", hover == clip);
            c.button(scaled(files), L"文件传输", hover == files);
        } else {
            c.text(scaled(clip), L"剪贴板同步", t.muted, 13, false, DT_CENTER);
            c.text(scaled(files), L"文件传输", t.muted, 13, false, DT_CENTER);
        }
        c.button(scaled(stop), L"停止共享", hover == stop, true);
    }
    void click(Hit target) {
        auto &s = *session;
        if (target == fold) {
            expanded = !expanded;
            if (!expanded)
                pinned = false;
            hover = none;
            place(false);
        } else if (target == stop) {
            std::fputs("host stop: local button\n", stderr);
            DestroyWindow(hwnd);
        } else if (target == pin)
            pinned = !pinned;
        else if (s.active && !s.holding) {
            if (target == input && s.control)
                s.toggleInput = true;
            if (target == clip)
                s.toggleClipboard = true;
            if (target == files)
                s.transfers = true;
        }
    }
    LRESULT message(UINT msg, WPARAM w, LPARAM l) {
        switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PRINTCLIENT:
            paint(reinterpret_cast<HDC>(w));
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            auto dc = BeginPaint(hwnd, &ps);
            paint(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_DPICHANGED:
        case WM_THEMECHANGED:
            glass = fluent::backdrop(hwnd);
            place(msg != WM_THEMECHANGED);
            return 0;
        case WM_DISPLAYCHANGE:
        case WM_CLOSE:
            std::fputs(msg == WM_CLOSE ? "host stop: local close\n" : "host stop: display changed\n", stderr);
            DestroyWindow(hwnd);
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_TIMER:
            if (session->active && expanded && !pinned && pressed == none && hover == none &&
                GetTickCount64() - std::max(idle, session->started) >= 5000) {
                expanded = false;
                place(false);
            } else if (expanded && shownSecond != (GetTickCount64() - session->started) / 1000) {
                shownSecond = (GetTickCount64() - session->started) / 1000;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_MOUSELEAVE:
            hover = none;
            idle = GetTickCount64();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_LBUTTONDOWN:
            pressed = hit(fluent::point(l));
            GetCursorPos(&origin);
            offset = {anchor.x - origin.x, anchor.y - origin.y};
            SetCapture(hwnd);
            return 0;
        case WM_CAPTURECHANGED:
            dragging = false;
            pressed = none;
            return 0;
        case WM_MOUSEMOVE: {
            POINT p{};
            GetCursorPos(&p);
            if (pressed == header || (!expanded && pressed == fold)) {
                if (dragging || std::abs(p.x - origin.x) + std::abs(p.y - origin.y) > fluent::px(4, dpi)) {
                    dragging = true;
                    anchor = {p.x + offset.x, p.y + offset.y};
                    place(false);
                    return 0;
                }
            }
            auto next = hit(fluent::point(l));
            if (hover != next) {
                hover = next;
                fluent::trackLeave(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            auto target = pressed;
            bool moved = dragging;
            pressed = none;
            dragging = false;
            idle = GetTickCount64();
            if (GetCapture() == hwnd)
                ReleaseCapture();
            if (!moved && target == hit(fluent::point(l)))
                click(target);
            if (IsWindow(hwnd))
                InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        }
        return DefWindowProcW(hwnd, msg, w, l);
    }
    static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
        auto self = reinterpret_cast<Panel *>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (self && msg == WM_NCDESTROY) {
            self->hwnd = nullptr;
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            return DefWindowProcW(h, msg, w, l);
        }
        return self ? self->message(msg, w, l) : DefWindowProcW(h, msg, w, l);
    }

  public:
    Panel() = default;
    Panel(const Panel &) = delete;
    ~Panel() {
        if (hwnd && IsWindow(hwnd))
            DestroyWindow(hwnd);
    }
    bool open(Session &state, HMONITOR output) {
        constexpr auto name = L"AnkiDeskShareNotice";
        MONITORINFO m{};
        m.cbSize = sizeof(m);
        if (!GetMonitorInfoW(output, &m) || !fluent::registerWindow(name, proc))
            return false;
        session = &state;
        monitor = output;
        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, name,
                               L"AnkiDesk · 共享状态", WS_POPUP, m.rcWork.left, m.rcWork.top, tagW, tagH,
                               nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!hwnd)
            return false;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        glass = fluent::backdrop(hwnd);
        idle = GetTickCount64();
        place(true);
        if (!IsWindow(hwnd) || !SetTimer(hwnd, 1, 250, nullptr))
            return false;
        // Show the stop surface explicitly, without stealing keyboard focus.
        if (!SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                          SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_SHOWWINDOW))
            return false;
        UpdateWindow(hwnd);
        return visible();
    }
    bool visible() const { return IsWindowVisible(hwnd) && !IsIconic(hwnd); }
    void update(unsigned w, unsigned h, unsigned rate, unsigned bandwidth) {
        width = w;
        height = h;
        fps10 = rate;
        kbps = bandwidth;
    }
    void refresh() {
        if (visible())
            InvalidateRect(hwnd, nullptr, FALSE);
    }
};
} // namespace ad::notice
