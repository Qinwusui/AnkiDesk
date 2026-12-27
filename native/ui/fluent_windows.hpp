#pragma once
// Lightweight desktop surfaces shared by the tray and the two media workers.
// No Qt dependency and no capture of the desktop to simulate a backdrop.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include "desktop_theme.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace ad::fluent {
inline int px(int n, UINT dpi) { return MulDiv(n, dpi, 96); }
inline POINT point(LPARAM p) { return {short(LOWORD(p)), short(HIWORD(p))}; }
inline RECT rect(int x, int y, int w, int h) { return {x, y, x + w, y + h}; }
inline bool contrast() {
    HIGHCONTRASTW hc{sizeof(HIGHCONTRASTW), 0, nullptr};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
           (hc.dwFlags & HCF_HIGHCONTRASTON);
}
enum class IconKind { display, clipboard, fileUp, keys, disconnect, pause, play };
struct Theme {
    bool high = contrast();
    bool dark = !high && ad::theme::isDark();
    COLORREF bg = high ? GetSysColor(COLOR_WINDOW) : dark ? RGB(13, 15, 18) : RGB(243, 245, 247);
    COLORREF card = high ? bg : dark ? RGB(22, 25, 30) : RGB(255, 255, 255);
    COLORREF line = high ? GetSysColor(COLOR_WINDOWTEXT) : dark ? RGB(36, 41, 49) : RGB(226, 231, 235);
    COLORREF ink = high ? GetSysColor(COLOR_WINDOWTEXT) : dark ? RGB(237, 241, 242) : RGB(17, 22, 25);
    COLORREF muted = high ? ink : dark ? RGB(147, 159, 166) : RGB(85, 98, 107);
    COLORREF accent = high ? GetSysColor(COLOR_HIGHLIGHT) : dark ? RGB(20, 184, 166) : RGB(12, 116, 108);
    COLORREF onAccent = high ? GetSysColor(COLOR_HIGHLIGHTTEXT) : dark ? RGB(4, 26, 24) : RGB(255, 255, 255);
    COLORREF hover = high ? accent : dark ? RGB(28, 32, 38) : RGB(235, 240, 243);
    COLORREF danger = high ? accent : dark ? RGB(220, 38, 38) : RGB(200, 30, 30);
    COLORREF accentTint = high ? accent : dark ? RGB(16, 40, 39) : RGB(231, 245, 243);
    COLORREF onHover() const { return high ? onAccent : ink; }
};
inline bool backdrop(HWND h, int /*material*/ = 1) {
    // Unified Linear/Raycast matte surfaces: keep DWM rounded corners & dark-mode attribute
    // with 100% opaque crisp surfaces matching Qt and mobile clients.
    const BOOL darkMode = Theme().dark ? TRUE : FALSE;
    DwmSetWindowAttribute(h, 20, &darkMode, sizeof(darkMode));
    const int round = 2;
    DwmSetWindowAttribute(h, 33, &round, sizeof(round));
    const int none = 1;
    DwmSetWindowAttribute(h, 38, &none, sizeof(none));
    MARGINS margin{0, 0, 0, 0};
    DwmExtendFrameIntoClientArea(h, &margin);
    return false;
}
inline void shape(HWND h, int w, int height, int radius, bool glass) {
    if (glass) {
        SetWindowRgn(h, nullptr, FALSE);
        return;
    }
    auto region = CreateRoundRectRgn(0, 0, w + 1, height + 1, radius * 2, radius * 2);
    if (region && !SetWindowRgn(h, region, FALSE))
        DeleteObject(region);
}
inline std::wstring wide(std::string_view text) {
    if (text.empty() || text.size() > 512)
        return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), nullptr, 0);
    std::wstring out(n, L' ');
    if (n)
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), int(text.size()), out.data(), n);
    for (auto &ch : out)
        if (ch < 32 || (ch >= 0x202a && ch <= 0x202e) || (ch >= 0x2066 && ch <= 0x2069))
            ch = L' ';
    return out;
}
// Double-buffered, DPI independent GDI. Only the outer material is translucent;
// glyphs, controls and high-contrast colours are always fully opaque.
class Canvas {
    HDC output, dc;
    HBITMAP bitmap{};
    HGDIOBJ prior{};
    uint32_t *bits = nullptr;
    int width, height;
    bool glass;

  public:
    Theme color;
    UINT dpi;
    Canvas(HWND h, HDC target, int w, int ht, bool translucent = false)
        : output(target), dc(CreateCompatibleDC(target)), width(w), height(ht), glass(translucent),
          dpi(GetDpiForWindow(h)) {
        // Supersample the small chrome surfaces, never the video or desktop.
        // This also avoids GDI's aliased small CJK bitmap strikes at 96 DPI.
        if (w <= 0 || ht <= 0 || uint64_t(w) * ht > 4194304)
            return;
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), w * 2, -ht * 2, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        bitmap =
            CreateDIBSection(target, &info, DIB_RGB_COLORS, reinterpret_cast<void **>(&bits), nullptr, 0);
        if (!bitmap || !dc)
            return;
        prior = SelectObject(dc, bitmap);
        SetMapMode(dc, MM_ANISOTROPIC);
        SetWindowExtEx(dc, 1, 1, nullptr);
        SetViewportExtEx(dc, 2, 2, nullptr);
        SetBkMode(dc, TRANSPARENT);
        fill(rect(0, 0, w, ht), color.bg);
    }
    Canvas(const Canvas &) = delete;
    ~Canvas() {
        if (bits && prior) {
            GdiFlush();
            const uint32_t bg = RGB(GetBValue(color.bg), GetGValue(color.bg), GetRValue(color.bg));
            const uint32_t tint =
                0x66000000 | RGB(GetBValue(color.bg) * 102 / 255, GetGValue(color.bg) * 102 / 255,
                                 GetRValue(color.bg) * 102 / 255);
            for (int y = 0; y < height; ++y) {
                auto src = bits + 4 * y * width;
                auto dst = bits + 2 * y * width;
                for (int x = 0; x < width; ++x) {
                    const auto average = [&](uint32_t mask) {
                        return (((src[0] & mask) + (src[1] & mask) + (src[2 * width] & mask) +
                                 (src[2 * width + 1] & mask)) >>
                                2) &
                               mask;
                    };
                    auto p = average(0xff00ff) | average(0xff00);
                    dst[x] = (glass && !color.high && p == bg) ? tint : p | 0xff000000;
                    src += 2;
                }
            }
            SetMapMode(dc, MM_TEXT);
            BitBlt(output, 0, 0, width, height, dc, 0, 0, SRCCOPY);
            SelectObject(dc, prior);
        }
        if (bitmap)
            DeleteObject(bitmap);
        if (dc)
            DeleteDC(dc);
    }
    int scale(int v) const { return px(v, dpi); }
    RECT box(int x, int y, int w, int h) const { return {scale(x), scale(y), scale(x + w), scale(y + h)}; }
    void fill(RECT r, COLORREF bg, int radius = 0, COLORREF edge = CLR_INVALID) {
        auto brush = CreateSolidBrush(bg);
        auto pen = CreatePen(PS_SOLID, 1, edge == CLR_INVALID ? bg : edge);
        auto b = SelectObject(dc, brush), p = SelectObject(dc, pen);
        RoundRect(dc, r.left, r.top, r.right, r.bottom, scale(2 * radius), scale(2 * radius));
        SelectObject(dc, b);
        SelectObject(dc, p);
        DeleteObject(pen);
        DeleteObject(brush);
    }
    void text(RECT r, std::wstring_view s, COLORREF ink, int size = 13, bool strong = false,
              UINT align = DT_LEFT, bool wrap = false) {
        if (s.empty())
            return;
        auto font = CreateFontW(-scale(size), 0, 0, 0, strong ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                DEFAULT_PITCH, L"Microsoft YaHei UI");
        auto old = SelectObject(dc, font);
        SetTextColor(dc, ink);
        DrawTextW(dc, s.data(), int(s.size()), &r,
                  DT_NOPREFIX | align |
                      (wrap ? DT_WORDBREAK : (DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS)));
        SelectObject(dc, old);
        DeleteObject(font);
    }
    void line(int x, int y, int x2, int y2, COLORREF ink, int weight = 1) {
        auto pen = CreatePen(PS_SOLID, scale(weight), ink);
        auto priorPen = SelectObject(dc, pen);
        MoveToEx(dc, scale(x), scale(y), nullptr);
        LineTo(dc, scale(x2), scale(y2));
        SelectObject(dc, priorPen);
        DeleteObject(pen);
    }
    void button(RECT r, std::wstring_view label, bool hot, bool danger = false, bool active = false) {
        auto bg = danger   ? (hot && !color.high ? RGB(239, 68, 68) : color.danger)
                  : active ? color.accentTint
                  : hot    ? color.hover
                           : color.card;
        auto edge = danger ? color.danger : active ? color.accent : color.line;
        auto fg = danger   ? RGB(255, 255, 255)
                  : active ? color.accent
                  : hot    ? color.onHover()
                           : color.ink;
        fill(r, bg, 8, edge);
        text(r, label, fg, 13, true, DT_CENTER);
    }
    void iconButton(RECT r, IconKind kind, bool hot, bool danger = false, bool active = false) {
        auto bg = danger   ? (hot && !color.high ? RGB(239, 68, 68) : color.danger)
                  : active ? color.accentTint
                  : hot    ? color.hover
                           : color.card;
        auto edge = danger ? color.danger : active ? color.accent : color.line;
        auto fg = danger   ? RGB(255, 255, 255)
                  : active ? color.accent
                  : hot    ? color.onHover()
                           : color.ink;
        fill(r, bg, 14, edge);
        icon(r, kind, fg);
    }
    void icon(RECT r, IconKind kind, COLORREF ink) {
        const int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
        const int s = std::max(1, scale(1));
        auto pen = CreatePen(PS_SOLID, std::max(1, scale(14) / 10), ink);
        auto nullBrush = GetStockObject(NULL_BRUSH);
        auto priorPen = SelectObject(dc, pen);
        auto priorBrush = SelectObject(dc, nullBrush);
        auto pt = [&](int dx, int dy) { return POINT{cx + dx * s, cy + dy * s}; };
        auto seg = [&](int x1, int y1, int x2, int y2) {
            MoveToEx(dc, pt(x1, y1).x, pt(x1, y1).y, nullptr);
            LineTo(dc, pt(x2, y2).x, pt(x2, y2).y);
        };
        switch (kind) {
        case IconKind::display:
            RoundRect(dc, cx - 7 * s, cy - 5 * s, cx + 7 * s, cy + 3 * s, 3 * s, 3 * s);
            seg(-3, 6, 3, 6);
            seg(0, 3, 0, 6);
            break;
        case IconKind::clipboard:
            RoundRect(dc, cx - 5 * s, cy - 5 * s, cx + 5 * s, cy + 7 * s, 3 * s, 3 * s);
            RoundRect(dc, cx - 2 * s, cy - 7 * s, cx + 2 * s, cy - 4 * s, 2 * s, 2 * s);
            break;
        case IconKind::fileUp:
            RoundRect(dc, cx - 5 * s, cy - 6 * s, cx + 5 * s, cy + 6 * s, 2 * s, 2 * s);
            seg(0, 3, 0, -2);
            seg(-2, 0, 0, -2);
            seg(2, 0, 0, -2);
            break;
        case IconKind::keys:
            RoundRect(dc, cx - 7 * s, cy - 4 * s, cx + 7 * s, cy + 4 * s, 3 * s, 3 * s);
            seg(-4, -1, -3, -1);
            seg(0, -1, 1, -1);
            seg(3, -1, 4, -1);
            seg(-3, 2, 3, 2);
            break;
        case IconKind::disconnect:
            seg(-4, -4, 4, 4);
            seg(-4, 4, 4, -4);
            break;
        case IconKind::pause:
            seg(-2, -4, -2, 4);
            seg(2, -4, 2, 4);
            break;
        case IconKind::play:
            seg(-3, -4, 4, 0);
            seg(4, 0, -3, 4);
            seg(-3, 4, -3, -4);
            break;
        }
        SelectObject(dc, priorBrush);
        SelectObject(dc, priorPen);
        DeleteObject(pen);
    }
};
inline bool registerWindow(const wchar_t *name, WNDPROC proc) {
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = proc;
    wc.lpszClassName = name;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    return RegisterClassW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}
inline void trackLeave(HWND h, bool nc = false) {
    TRACKMOUSEEVENT e{sizeof(e), DWORD(TME_LEAVE | (nc ? TME_NONCLIENT : 0)), h, 0};
    TrackMouseEvent(&e);
}
} // namespace ad::fluent
