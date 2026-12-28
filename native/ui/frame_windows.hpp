#pragma once
#include "menu_windows.hpp"
#include <commctrl.h>

namespace ad::fluent {
// Keep a real resizable top-level window for snap, keyboard move/size,
// minimize, DPI transitions and accessibility. Only the non-client area is
// replaced; the Qt content / D3D swap-chain still starts at client (0,0).
class Frame {
    HWND hwnd = nullptr;
    int hot = 0, pressed = 0;
    bool glass = false;
    int border() const {
        if (IsZoomed(hwnd))
            return 0;
        const UINT dpi = GetDpiForWindow(hwnd);
        RECT adj{0, 0, 0, 0};
        const DWORD style = DWORD(GetWindowLongPtrW(hwnd, GWL_STYLE));
        const DWORD exStyle = DWORD(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
        if (AdjustWindowRectExForDpi(&adj, style, FALSE, exStyle, dpi) && adj.right > 0)
            return int(adj.right);
        const int sys = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) +
                        GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        return sys > 0 ? sys : px(8, dpi);
    }
    int caption() const { return px(38, GetDpiForWindow(hwnd)); }
    void material() {
        glass = backdrop(hwnd, 2);
        MARGINS top{0, 0, glass ? caption() : 0, 0};
        DwmExtendFrameIntoClientArea(hwnd, &top);
    }
    RECT visibleRect() const {
        RECT r{};
        GetWindowRect(hwnd, &r);
        // Windows 10 maximizes a thick frame several pixels past the work
        // area. Both painting and hit testing must ignore that invisible rim.
        MONITORINFO mon{};
        mon.cbSize = sizeof(mon);
        if (IsZoomed(hwnd) && GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mon))
            r = mon.rcWork;
        return r;
    }
    int test(POINT p) const {
        auto wr = visibleRect();
        int x = p.x - wr.left, y = p.y - wr.top, w = wr.right - wr.left, h = wr.bottom - wr.top;
        UINT dpi = GetDpiForWindow(hwnd);
        if (!IsZoomed(hwnd)) {
            int grip = border();
            if (y < grip)
                return x < grip ? HTTOPLEFT : x >= w - grip ? HTTOPRIGHT : HTTOP;
            if (y >= h - grip)
                return x < grip ? HTBOTTOMLEFT : x >= w - grip ? HTBOTTOMRIGHT : HTBOTTOM;
            if (x < grip)
                return HTLEFT;
            if (x >= w - grip)
                return HTRIGHT;
        }
        if (y >= caption())
            return HTCLIENT;
        if (x < px(40, dpi))
            return HTSYSMENU;
        auto span = px(46, dpi);
        return x >= w - span       ? HTCLOSE
               : x >= w - 2 * span ? HTMAXBUTTON
               : x >= w - 3 * span ? HTMINBUTTON
                                   : HTCAPTION;
    }
    static bool action(int part) {
        return part == HTCLOSE || part == HTMAXBUTTON || part == HTMINBUTTON || part == HTSYSMENU;
    }
    void draw() const {
        if (!hwnd || IsIconic(hwnd))
            return;
        auto wr = visibleRect();
        RECT outer{};
        GetWindowRect(hwnd, &outer);
        const int width = wr.right - wr.left, height = wr.bottom - wr.top;
        if (width < 1 || height < 1)
            return;
        auto dc = GetWindowDC(hwnd);
        if (!dc)
            return;
        POINT prior{};
        SetViewportOrgEx(dc, wr.left - outer.left, wr.top - outer.top, &prior);
        {
            Canvas c(hwnd, dc, width, caption(), glass);
            auto &t = c.color;
            auto span = c.scale(46);
            auto box = c.box(10, 8, 23, 23);
            c.fill(box, hot == HTSYSMENU ? t.ink : t.accent, 6);
            c.text(box, L"AD", t.onAccent, 11, true, DT_CENTER);
            wchar_t title[512]{};
            GetWindowTextW(hwnd, title, 512);
            c.text({c.scale(42), 0, width - 3 * span - c.scale(8), caption()}, title, t.ink, 13, true);
            for (int i = 0; i < 3; ++i) {
                int part = i == 0 ? HTCLOSE : i == 1 ? HTMAXBUTTON : HTMINBUTTON;
                int left = width - (i + 1) * span;
                auto ink = t.ink;
                if (hot == part) {
                    c.fill({left, c.scale(3), left + span - 2, caption() - c.scale(3)},
                           i == 0 ? t.danger : t.hover, 6);
                    ink = i == 0 ? t.onAccent : t.onHover();
                }
                int x = MulDiv(left + span / 2, 96, c.dpi);
                if (!i) {
                    c.line(x - 5, 14, x + 6, 25, ink);
                    c.line(x - 5, 24, x + 6, 13, ink);
                } else if (i == 1) {
                    bool zoom = IsZoomed(hwnd);
                    if (zoom) {
                        c.line(x - 3, 13, x + 6, 13, ink);
                        c.line(x + 6, 13, x + 6, 22, ink);
                    }
                    c.fill(c.box(x - 5, zoom ? 15 : 14, zoom ? 10 : 11, zoom ? 10 : 11),
                           hot == part ? t.hover : t.bg, 1, ink);
                } else
                    c.line(x - 5, 19, x + 6, 19, ink);
            }
        }
        if (border()) {
            RECT r{0, 0, width, height};
            Theme colors;
            RECT left{0, caption(), border(), height}, right{width - border(), caption(), width, height};
            RECT bottom{0, height - border(), width, height};
            auto fill = CreateSolidBrush(colors.bg);
            for (const auto &side : {left, right, bottom})
                FillRect(dc, &side, fill);
            DeleteObject(fill);
            auto brush = CreateSolidBrush(colors.line);
            FrameRect(dc, &r, brush);
            DeleteObject(brush);
        }
        SetViewportOrgEx(dc, prior.x, prior.y, nullptr);
        ReleaseDC(hwnd, dc);
    }
    void showSystem(POINT at) {
        auto model = GetSystemMenu(hwnd, FALSE);
        if (!model)
            return;
        bool zoom = IsZoomed(hwnd);
        for (UINT cmd : {SC_RESTORE, SC_MOVE, SC_SIZE, SC_MAXIMIZE})
            EnableMenuItem(model, cmd, MF_BYCOMMAND | ((cmd == SC_RESTORE) == zoom ? MF_ENABLED : MF_GRAYED));
        menu.open(hwnd, model, at);
    }
    LRESULT handle(UINT m, WPARAM w, LPARAM l) {
        if (menu.visible() && (m == WM_KEYDOWN || m == WM_SYSKEYDOWN) && menu.key(w))
            return 0;
        if (menu.visible() && m >= WM_KEYFIRST && m <= WM_KEYLAST)
            return 0;
        switch (m) {
        case WM_NCCALCSIZE: {
            auto r = reinterpret_cast<RECT *>(l);
            if (IsZoomed(hwnd)) {
                MONITORINFO mon{};
                mon.cbSize = sizeof(mon);
                if (GetMonitorInfoW(MonitorFromRect(r, MONITOR_DEFAULTTONEAREST), &mon))
                    *r = mon.rcWork;
            } else
                InflateRect(r, -border(), -border());
            r->top += caption() - border();
            return 0;
        }
        case WM_NCHITTEST:
            return test(point(l));
        case WM_NCPAINT:
            draw();
            return 0;
        case WM_NCACTIVATE:
            draw();
            return TRUE;
        case WM_NCMOUSEMOVE:
            if (hot != int(w)) {
                hot = int(w);
                trackLeave(hwnd, true);
                draw();
            }
            if (action(int(w)))
                return 0;
            break;
        case WM_NCMOUSELEAVE:
            hot = 0;
            draw();
            return 0;
        case WM_NCLBUTTONDOWN:
            if (action(int(w))) {
                pressed = hot = int(w);
                SetCapture(hwnd);
                draw();
                return 0;
            }
            break;
        case WM_NCLBUTTONDBLCLK:
            if (w == HTSYSMENU) {
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
                return 0;
            }
            if (action(int(w)))
                return 0;
            break;
        case WM_MOUSEMOVE:
            if (pressed) {
                POINT p = point(l);
                ClientToScreen(hwnd, &p);
                hot = test(p);
                draw();
                return 0;
            }
            break;
        case WM_LBUTTONUP:
            if (pressed) {
                int saved = std::exchange(pressed, 0);
                POINT p = point(l);
                ClientToScreen(hwnd, &p);
                ReleaseCapture();
                if (test(p) == saved) {
                    if (saved == HTSYSMENU)
                        showSystem(p);
                    else
                        PostMessageW(hwnd, WM_SYSCOMMAND,
                                     saved == HTCLOSE       ? SC_CLOSE
                                     : saved == HTMINBUTTON ? SC_MINIMIZE
                                     : IsZoomed(hwnd)       ? SC_RESTORE
                                                            : SC_MAXIMIZE,
                                     0);
                }
                return 0;
            }
            break;
        case WM_CAPTURECHANGED:
            pressed = 0;
            break;
        case WM_NCRBUTTONUP:
            if (w == HTCAPTION || w == HTSYSMENU) {
                showSystem(point(l));
                return 0;
            }
            break;
        case WM_SYSKEYDOWN:
            if (w != VK_SPACE)
                break;
            [[fallthrough]];
        case WM_SYSCOMMAND:
            if (m == WM_SYSKEYDOWN || ((w & 0xfff0) == SC_KEYMENU && l == VK_SPACE)) {
                POINT p{};
                ClientToScreen(hwnd, &p);
                showSystem(p);
                return 0;
            }
            break;
        case WM_GETMINMAXINFO: {
            auto answer = DefSubclassProc(hwnd, m, w, l);
            auto info = reinterpret_cast<MINMAXINFO *>(l);
            auto dpi = GetDpiForWindow(hwnd);
            info->ptMinTrackSize.x = std::max<LONG>(info->ptMinTrackSize.x, px(460, dpi));
            info->ptMinTrackSize.y = std::max<LONG>(info->ptMinTrackSize.y, px(210, dpi));
            MONITORINFO mon{};
            mon.cbSize = sizeof(mon);
            if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mon)) {
                auto a = mon.rcWork;
                info->ptMaxPosition = {a.left - mon.rcMonitor.left, a.top - mon.rcMonitor.top};
                info->ptMaxSize = {a.right - a.left, a.bottom - a.top};
            }
            return answer;
        }
        case WM_ACTIVATEAPP:
            if (!w)
                menu.close();
            break;
        case WM_NCDESTROY: {
            auto h = std::exchange(hwnd, nullptr);
            menu.close();
            RemoveWindowSubclass(h, proc, 1);
            return DefSubclassProc(h, m, w, l);
        }
        }
        auto result = DefSubclassProc(hwnd, m, w, l);
        if (hwnd && (m == WM_THEMECHANGED || m == WM_SETTINGCHANGE || m == WM_DPICHANGED))
            material();
        if (m == WM_SIZE || m == WM_SETTEXT || m == WM_SHOWWINDOW || m == WM_THEMECHANGED ||
            m == WM_DPICHANGED)
            draw();
        return result;
    }
    static LRESULT CALLBACK proc(HWND, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        return reinterpret_cast<Frame *>(data)->handle(m, w, l);
    }

  public:
    Menu menu;
    ~Frame() {
        if (hwnd)
            RemoveWindowSubclass(hwnd, proc, 1);
    }
    bool attach(HWND h) {
        if (!h || !SetWindowSubclass(h, proc, 1, reinterpret_cast<DWORD_PTR>(this)))
            return false;
        hwnd = h;
        material();
        return SetWindowPos(h, nullptr, 0, 0, 0, 0,
                            SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
    }
    void syncFrame() {
        if (!hwnd)
            return;
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
        draw();
    }
    void refreshTheme() {
        if (!hwnd)
            return;
        material();
        draw();
        RedrawWindow(hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
    }
};
} // namespace ad::fluent
