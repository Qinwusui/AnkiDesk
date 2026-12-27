// Interactive-desktop smoke test. Does not start the agent, capture the
// desktop, inject global input or connect to a peer. Paint only our own UI.
#include "../media/share_notice_windows.hpp"
#include "../ui/frame_windows.hpp"
#include <iostream>
#include <fstream>
#include <stdexcept>
using namespace ad;
static void check(bool ok, const char *what) {
    if (!ok)
        throw std::runtime_error(what);
}
static HWND owned(const wchar_t *name) {
    struct Search {
        const wchar_t *name;
        HWND found{};
    } data{name};
    EnumThreadWindows(
        GetCurrentThreadId(),
        [](HWND h, LPARAM l) -> BOOL {
            auto &s = *reinterpret_cast<Search *>(l);
            wchar_t actual[100]{};
            if (GetClassNameW(h, actual, 100) && !wcscmp(s.name, actual)) {
                s.found = h;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&data));
    return data.found;
}
static RECT bounds(HWND h) {
    RECT r{};
    check(GetWindowRect(h, &r), "window rect");
    return r;
}
static void pump(DWORD ms) {
    auto until = GetTickCount64() + ms;
    do {
        MSG m{};
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        Sleep(5);
    } while (GetTickCount64() < until);
}
static void click(HWND h, int x, int y) {
    auto dpi = GetDpiForWindow(h);
    LPARAM p = MAKELPARAM(fluent::px(x, dpi), fluent::px(y, dpi));
    SendMessageW(h, WM_LBUTTONDOWN, 0, p);
    SendMessageW(h, WM_LBUTTONUP, 0, p);
    if (IsWindow(h))
        SendMessageW(h, WM_MOUSELEAVE, 0, 0);
}
static void render(HWND h, const char *file) {
    RECT r{};
    GetClientRect(h, &r);
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), r.right, -r.bottom, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void *pixels = nullptr;
    auto bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &pixels, nullptr, 0);
    check(bmp && pixels, "bitmap");
    auto old = SelectObject(dc, bmp);
    SendMessageW(h, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
    GdiFlush();
    DWORD offset = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER), bytes = r.right * r.bottom * 4;
    BITMAPFILEHEADER fh{0x4d42, offset + bytes, 0, 0, offset};
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<char *>(&fh), sizeof(fh));
    out.write(reinterpret_cast<char *>(&bi.bmiHeader), sizeof(bi.bmiHeader));
    out.write(static_cast<char *>(pixels), bytes);
    check(out.good(), "paint output");
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
}
int main(int argc, char **argv) try {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    bool images = argc == 2 && std::string_view(argv[1]) == "--render";
    auto m = MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    check(GetMonitorInfoW(m, &info), "test monitor");
    auto dpi = GetDpiForSystem();
    auto px = [&](int n) { return fluent::px(n, dpi); };
    {
        notice::Session s;
        s.active = s.control = s.clipboard = true;
        s.peer = L"MacBook Pro";
        s.rtt = 6;
        notice::Panel panel;
        check(panel.open(s, m), "open notice (requires an interactive user desktop)");
        panel.update(1920, 1080, 299, 2240);
        auto h = owned(L"AnkiDeskShareNotice");
        check(h && !(GetWindowLongPtrW(h, GWL_STYLE) & WS_CAPTION) && !GetWindow(h, GW_CHILD),
              "no native frame/button");
        auto a = bounds(h);
        dpi = GetDpiForWindow(h);
        check(a.right == info.rcWork.right - px(14) && a.bottom == info.rcWork.bottom - px(14),
              "work-area anchor");
        if (images)
            render(h, "expanded.bmp");
        for (int i = 0; i < 40; ++i) {
            click(h, 270, 20);
            check(panel.visible(), "fold does not hide notice");
            click(h, 110, 19);
            check(panel.visible(), "unfold does not hide notice");
        }
        click(h, 220, 20);
        pump(5550);
        check(bounds(h).left == a.left, "pin holds");
        click(h, 220, 20);
        pump(5800);
        auto b = bounds(h);
        check(panel.visible() && b.right == a.right && b.bottom == a.bottom && b.right - b.left == px(132),
              "idle fold");
        if (images)
            render(h, "folded.bmp");
        click(h, 110, 19);
        check(bounds(h).left == a.left, "unfold");
        click(h, 60, 148);
        click(h, 230, 148);
        click(h, 120, 187);
        check(s.toggleInput && s.toggleClipboard && s.transfers, "menu commands");
        s.toggleInput = false;
        s.control = false;
        click(h, 60, 148);
        check(!s.toggleInput, "view-only cannot request control");
        click(h, 150, 228);
        check(!panel.visible(), "stop");
        notice::Panel other;
        check(other.open(s, m), "second notice");
        SendMessageW(owned(L"AnkiDeskShareNotice"), WM_DISPLAYCHANGE, 0, 0);
        check(!other.visible(), "display revocation");
    }
    auto cls = L"AnkiDesk.TestFrame";
    check(fluent::registerWindow(cls, DefWindowProcW), "class");
    auto owner = CreateWindowExW(0, cls, L"AnkiDesk", WS_OVERLAPPEDWINDOW, 20, 20, 720, 470, nullptr, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
    fluent::Frame frame;
    check(frame.attach(owner), "custom frame");
    ShowWindow(owner, SW_SHOWNOACTIVATE);
    pump(50);
    auto r = bounds(owner);
    POINT client{};
    ClientToScreen(owner, &client);
    check(client.y - r.top == px(38), "caption/client boundary");
    auto hit = [&](int x, int y) {
        return SendMessageW(owner, WM_NCHITTEST, 0, MAKELPARAM(r.left + px(x), r.top + px(y)));
    };
    check(hit(100, 17) == HTCAPTION && hit(1, 1) == HTTOPLEFT && hit(50, 65) == HTCLIENT,
          "drag/resize/content");
    auto w = MulDiv(r.right - r.left, 96, dpi);
    check(hit(w - 22, 19) == HTCLOSE && hit(w - 68, 19) == HTMAXBUTTON && hit(w - 115, 19) == HTMINBUTTON,
          "caption targets");
    ShowWindow(owner, SW_MAXIMIZE);
    pump(40);
    RECT content{};
    GetClientRect(owner, &content);
    POINT origin{};
    ClientToScreen(owner, &origin);
    RECT visible{origin.x, origin.y - px(38), origin.x + content.right, origin.y + content.bottom};
    check(IsZoomed(owner) && EqualRect(&visible, &info.rcWork), "maximize into work area");
    check(SendMessageW(owner, WM_NCHITTEST, 0,
                       MAKELPARAM(info.rcWork.right - px(10), info.rcWork.top + px(22))) == HTCLOSE,
          "maximized caption position");
    ShowWindow(owner, SW_RESTORE);
    pump(40);
    check(!IsZoomed(owner), "restore");
    frame.menu.open(owner, GetSystemMenu(owner, FALSE), {80, 80});
    check(frame.menu.visible(), "flyout");
    if (images)
        render(owned(L"AnkiDesk.Flyout"), "menu.bmp");
    frame.menu.key(VK_ESCAPE);
    check(!frame.menu.visible(), "dismiss");
    auto chooseCancel = SetTimer(nullptr, 0, 80, [](HWND, UINT, UINT_PTR timer, DWORD) {
        KillTimer(nullptr, timer);
        auto menu = owned(L"AnkiDesk.Flyout");
        if (menu)
            SendMessageW(menu, WM_KEYDOWN, VK_RETURN, 0);
    });
    check(chooseCancel && !fluent::Menu::confirm(owner, L"测试窗口：按默认按钮取消。"),
          "confirmation defaults to cancel");
    DestroyWindow(owner);
    std::cout << "PASS notice fold/pin/stop, view-only, display change, frame hit tests and flyout. DPI="
              << dpi << std::endl;
    return 0;
} catch (const std::exception &e) {
    std::cerr << "FAIL: " << e.what() << " error=" << GetLastError() << std::endl;
    return 1;
}
