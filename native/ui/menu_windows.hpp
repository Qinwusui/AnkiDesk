#pragma once
#include "fluent_windows.hpp"
#include <utility>

namespace ad::fluent {
// Reuse the existing HMENU as a command/permission model only. Viewer menus
// are modeless: a menu left open must not stall the worker's heartbeat.
class Menu {
    struct Row {
        std::wstring text;
        UINT id;
        HMENU child;
        bool disabled, checked, separator;
        RECT area;
    };
    std::vector<Row> rows;
    HWND hwnd = nullptr, owner = nullptr;
    bool modal = false, glass = false, centered = false;
    int hot = -1, pressed = -1;
    UINT result = 0, dpi = 96;
    std::wstring message;
    int hit(POINT p) const {
        for (int i = 0; i < int(rows.size()); ++i)
            if (PtInRect(&rows[i].area, p) && !rows[i].disabled)
                return i;
        return -1;
    }
    void select(int i) {
        if (hot == i)
            return;
        hot = i;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void paint(HDC dc) {
        RECT r{};
        GetClientRect(hwnd, &r);
        Canvas c(hwnd, dc, r.right, r.bottom, glass);
        auto &t = c.color;
        c.fill(r, t.bg, 12, t.line);
        if (!message.empty()) {
            c.text(c.box(22, 16, 338, 26), L"AnkiDesk  ·  登录时启动", t.ink, 16, true);
            c.text(c.box(22, 52, 338, 103), message, t.ink, 14, false, DT_LEFT, true);
        }
        for (int i = 0; i < int(rows.size()); ++i) {
            const auto &item = rows[i];
            auto a = item.area;
            if (item.separator) {
                a.top = (a.bottom + a.top) / 2;
                a.bottom = a.top + 1;
                c.fill(a, t.line);
                continue;
            }
            if (!message.empty()) {
                c.button(a, item.text, hot == i, false, item.id == IDYES);
                continue;
            }
            if (i == hot)
                c.fill(a, t.hover, 7);
            auto fg = i == hot ? t.onHover() : item.disabled ? t.muted : t.ink;
            auto label = a;
            label.left += c.scale(26);
            label.right -= c.scale(22);
            auto pos = item.text.find(L'\t');
            auto text = std::wstring_view(item.text);
            if (pos != text.npos) {
                c.text(label, text.substr(pos + 1), fg, 12, false, DT_RIGHT);
                label.right -= c.scale(76);
            }
            c.text(label, text.substr(0, pos), fg, 13, item.checked);
            if (item.checked)
                c.text({a.left, a.top, label.left, a.bottom}, L"✓", fg, 14, true, DT_CENTER);
            if (item.child)
                c.text({a.right - c.scale(26), a.top, a.right, a.bottom}, L"›", fg, 18, true, DT_CENTER);
        }
    }
    void layout(HMENU model, POINT at) {
        rows.clear();
        hot = pressed = -1;
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &mi);
        auto scale = [&](int n) { return px(n, dpi); };
        const bool dialog = !message.empty();
        int w = scale(dialog ? 382 : 256), y = scale(dialog ? 154 : 7);
        int count = GetMenuItemCount(model);
        if (!modal)
            SendMessageW(owner, WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(model), 0);
        for (int i = 0; i < count; ++i) {
            wchar_t label[256]{};
            MENUITEMINFOW info{};
            info.cbSize = sizeof(info);
            info.fMask = MIIM_STATE | MIIM_SUBMENU | MIIM_ID | MIIM_STRING | MIIM_FTYPE;
            info.dwTypeData = label;
            info.cch = 255;
            if (!GetMenuItemInfoW(model, i, TRUE, &info))
                continue;
            bool sep = info.fType & MFT_SEPARATOR;
            std::wstring text(label);
            std::erase(text, L'&');
            auto a = rect(scale(7), y, w - scale(14), scale(sep ? 9 : 34));
            if (dialog)
                a = rect(w - scale(118 * (count - i) + 12), y, scale(110), scale(34));
            else
                y = a.bottom;
            rows.push_back({std::move(text), info.wID, info.hSubMenu, sep || bool(info.fState & MFS_DISABLED),
                            bool(info.fState & MFS_CHECKED), sep, a});
        }
        int height = y + scale(dialog ? 49 : 7);
        auto work = mi.rcWork;
        if (centered)
            at = {(work.left + work.right - w) / 2, (work.top + work.bottom - height) / 2};
        if (at.y + height > work.bottom)
            at.y -= height;
        at.x = std::max(work.left, std::min(at.x, work.right - w));
        at.y = std::max(work.top, std::min(at.y, work.bottom - height));
        SetWindowPos(hwnd, HWND_TOP, at.x, at.y, w, height, SWP_NOACTIVATE);
        shape(hwnd, w, height, scale(12), glass);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    void choose(int i) {
        if (i < 0 || i >= int(rows.size()) || rows[i].disabled)
            return;
        if (rows[i].child) {
            RECT r{};
            GetWindowRect(hwnd, &r);
            layout(rows[i].child, {r.left, r.top});
            return;
        }
        result = rows[i].id;
        close();
        if (!modal && result && IsWindow(owner))
            PostMessageW(owner, WM_SYSCOMMAND, result, 0);
    }
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        auto self = reinterpret_cast<Menu *>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (!self)
            return DefWindowProcW(h, m, w, l);
        if (m == WM_PAINT) {
            PAINTSTRUCT ps{};
            auto dc = BeginPaint(h, &ps);
            self->paint(dc);
            EndPaint(h, &ps);
            return 0;
        }
        if (m == WM_PRINTCLIENT) {
            self->paint(reinterpret_cast<HDC>(w));
            return 0;
        }
        if (m == WM_ERASEBKGND)
            return 1;
        if (m == WM_NCDESTROY)
            self->hwnd = nullptr;
        if (m == WM_TIMER && !self->modal && GetForegroundWindow() != self->owner)
            self->close();
        if (m == WM_CAPTURECHANGED || m == WM_CLOSE || m == WM_CANCELMODE ||
            (m == WM_KILLFOCUS && self->modal)) {
            self->close();
            return 0;
        }
        if (m == WM_KEYDOWN && self->key(w))
            return 0;
        if (m == WM_MOUSEMOVE) {
            self->select(self->hit(point(l)));
            return 0;
        }
        if (m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN) {
            auto p = point(l);
            RECT area{};
            GetClientRect(h, &area);
            if (!PtInRect(&area, p))
                self->close();
            else
                self->pressed = self->hit(p);
            return 0;
        }
        if (m == WM_LBUTTONUP || m == WM_RBUTTONUP) {
            int i = std::exchange(self->pressed, -1);
            if (i >= 0 && i == self->hit(point(l)))
                self->choose(i);
            return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }

  public:
    Menu() = default;
    Menu(const Menu &) = delete;
    ~Menu() { close(); }
    bool visible() const { return hwnd != nullptr; }
    void close() {
        if (auto h = std::exchange(hwnd, nullptr)) {
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            if (GetCapture() == h)
                ReleaseCapture();
            DestroyWindow(h);
        }
    }
    bool key(WPARAM w) {
        if (!hwnd)
            return false;
        if (w == VK_ESCAPE || w == VK_MENU)
            close();
        else if (w == VK_RETURN || w == VK_SPACE)
            choose(hot);
        else if (w == VK_DOWN || w == VK_UP || w == VK_TAB || w == VK_LEFT || w == VK_RIGHT) {
            int n = int(rows.size()), i = hot;
            for (int k = 0; k < n; ++k) {
                i = (w == VK_UP || w == VK_LEFT) ? (i <= 0 ? n - 1 : i - 1) : (i + 1) % n;
                if (!rows[i].disabled) {
                    select(i);
                    break;
                }
            }
        }
        return true;
    }
    void open(HWND parent, HMENU model, POINT at) {
        close();
        owner = parent;
        constexpr auto name = L"AnkiDesk.Flyout";
        if (!model || !registerWindow(name, proc))
            return;
        hwnd =
            CreateWindowExW(WS_EX_TOOLWINDOW | (modal ? WS_EX_TOPMOST : WS_EX_NOACTIVATE), name, L"AnkiDesk",
                            WS_POPUP, at.x, at.y, 1, 1, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!hwnd)
            return;
        dpi = GetDpiForWindow(hwnd);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        glass = backdrop(hwnd);
        layout(model, at);
        if (!message.empty())
            select(0); // Default to Cancel, never opt in on Enter.
        ShowWindow(hwnd, modal ? SW_SHOW : SW_SHOWNOACTIVATE);
        if (modal) {
            SetForegroundWindow(hwnd);
            SetFocus(hwnd);
        } else
            SetTimer(hwnd, 1, 150, nullptr);
        SetCapture(hwnd);
    }
    // Tray runs on a dedicated UI thread and must revalidate the setting
    // after confirmation. Never use this blocking form in a media worker.
    static UINT tray(HWND parent, HMENU model, POINT at, const wchar_t *prompt = nullptr) {
        Menu m;
        m.modal = true;
        if (prompt) {
            m.message = prompt;
            m.centered = true;
        }
        m.open(parent, model, at);
        MSG msg{};
        while (m.visible()) {
            int status = GetMessageW(&msg, nullptr, 0, 0);
            if (status <= 0) {
                if (!status)
                    PostQuitMessage(int(msg.wParam));
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return m.result;
    }
    static bool confirm(HWND parent, const wchar_t *text, bool ask = true) {
        POINT at{};
        GetCursorPos(&at);
        auto list = CreatePopupMenu();
        if (!list)
            return false;
        AppendMenuW(list, MF_STRING, IDCANCEL, ask ? L"取消" : L"知道了");
        if (ask)
            AppendMenuW(list, MF_STRING, IDYES, L"确认");
        auto id = tray(parent, list, at, text);
        DestroyMenu(list);
        return id == IDYES;
    }
};
} // namespace ad::fluent
