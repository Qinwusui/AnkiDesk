#pragma once
// Lightweight desktop surfaces shared by the tray and the two media workers.
// No Qt dependency and no capture of the desktop to simulate a backdrop.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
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
struct Theme {
    bool high = contrast();
    COLORREF bg = high ? GetSysColor(COLOR_WINDOW) : RGB(242, 247, 250);
    COLORREF card = high ? bg : RGB(255, 255, 255);
    COLORREF line = high ? GetSysColor(COLOR_WINDOWTEXT) : RGB(205, 220, 228);
    COLORREF ink = high ? GetSysColor(COLOR_WINDOWTEXT) : RGB(23, 45, 62);
    COLORREF muted = high ? ink : RGB(71, 98, 116);
    COLORREF accent = high ? GetSysColor(COLOR_HIGHLIGHT) : RGB(0, 110, 112);
    COLORREF onAccent = high ? GetSysColor(COLOR_HIGHLIGHTTEXT) : RGB(255, 255, 255);
    COLORREF hover = high ? accent : RGB(217, 235, 240);
    COLORREF danger = high ? accent : RGB(180, 59, 47);
    COLORREF onHover() const { return high ? onAccent : ink; }
};
inline bool backdrop(HWND h, int material = 3) {
    // DWMWA_SYSTEMBACKDROP_TYPE: transient (Acrylic) or main window (Mica).
    // Older DWM rejects the attribute. Always keep an opaque, legible fallback.
    DWORD enabled = 1, n = sizeof(enabled);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &enabled, &n);
    if (contrast() || !enabled || GetSystemMetrics(SM_REMOTESESSION))
        material = 1;
    const int round = 2;
    DwmSetWindowAttribute(h, 33, &round, sizeof(round));
    const bool glass = SUCCEEDED(DwmSetWindowAttribute(h, 38, &material, sizeof(material))) && material != 1;
    MARGINS margin{glass ? -1 : 0, 0, 0, 0};
    return SUCCEEDED(DwmExtendFrameIntoClientArea(h, &margin)) && glass;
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
        auto bg = danger   ? (hot && !color.high ? RGB(149, 43, 34) : color.danger)
                  : active ? color.accent
                  : hot    ? color.hover
                           : color.card;
        fill(r, bg, 7, danger || active ? bg : color.line);
        text(r, label,
             danger || active ? color.onAccent
             : hot            ? color.onHover()
                              : color.ink,
             13, true, DT_CENTER);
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
