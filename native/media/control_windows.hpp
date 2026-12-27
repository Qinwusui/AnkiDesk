#pragma once
#include "../session/input_session.hpp"
#include <windows.h>
#include "display_geometry.hpp"
namespace ad::input {
class WinSink {
    double wheelX = 0, wheelY = 0;
    std::function<UINT(UINT, INPUT *)> dispatch;
    display::Bounds screen, desktop;
    std::function<bool()> keyboardFocus;
    INPUT mouse(Position p, DWORD flags = 0, DWORD data = 0) const {
        INPUT in{};
        in.type = INPUT_MOUSE;
        auto [x, y] = desktop.absolute(screen, p.x, p.y);
        in.mi.dx = x;
        in.mi.dy = y;
        in.mi.dwFlags = MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK | MOUSEEVENTF_MOVE | flags;
        in.mi.mouseData = data;
        return in;
    }
    static INPUT key(WORD scan, DWORD mode, bool down) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wScan = scan;
        in.ki.dwFlags = mode | (down ? 0 : KEYEVENTF_KEYUP);
        return in;
    }
    bool text(const Text &value) {
        auto &s = value.content;
        int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
        if (n < 1 || n > 4096)
            return false;
        std::wstring chars(n, L'\0');
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), chars.data(), n) != n)
            return false;
        std::vector<INPUT> inputs;
        inputs.reserve(n * 2);
        for (auto c : chars) {
            inputs.push_back(key(c, KEYEVENTF_UNICODE, true));
            inputs.push_back(key(c, KEYEVENTF_UNICODE, false));
        }
        UINT sent = dispatch(UINT(inputs.size()), inputs.data());
        if (sent < inputs.size() && (sent & 1))
            dispatch(1, &inputs[sent]);
        return sent == inputs.size();
    }

  public:
#ifdef AD_TEST_EVENT_SINK
    WinSink(std::function<UINT(UINT, INPUT *)> sink, display::Bounds target, display::Bounds all,
            std::function<bool()> focus)
        : dispatch(std::move(sink)), screen(target), desktop(all), keyboardFocus(std::move(focus)) {}
#else
    WinSink(display::Bounds target, display::Bounds all, HMONITOR selected, int count)
        : dispatch([](UINT n, INPUT *data) { return SendInput(n, data, sizeof(INPUT)); }), screen(target),
          desktop(all), keyboardFocus([selected, count] {
              if (count == 1)
                  return true;
              const auto front = GetForegroundWindow();
              return front && !IsIconic(front) && MonitorFromWindow(front, MONITOR_DEFAULTTONULL) == selected;
          }) {}
#endif
    bool operator()(const Event &event, bool cleanup) {
        if (!cleanup && (std::holds_alternative<Key>(event) || std::holds_alternative<Text>(event)) &&
            !keyboardFocus())
            return false;
        INPUT in{};
        if (auto v = std::get_if<Move>(&event))
            in = mouse(v->point);
        else if (auto b = std::get_if<Button>(&event)) {
            static constexpr DWORD flags[][2] = {{0, 0},
                                                 {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_LEFTDOWN},
                                                 {MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_RIGHTDOWN},
                                                 {MOUSEEVENTF_MIDDLEUP, MOUSEEVENTF_MIDDLEDOWN}};
            auto flag = flags[b->button][b->down];
            in = mouse(b->point, flag);
            if (cleanup)
                in.mi.dwFlags = flag;
        } else if (auto k = std::get_if<Key>(&event)) {
            auto map = nativeKey(k->usage);
            if (!map)
                return false;
            in = key(WORD(map->scan & 255),
                     KEYEVENTF_SCANCODE | (map->scan & 256 ? KEYEVENTF_EXTENDEDKEY : 0), k->down);
        } else if (auto wheel = std::get_if<Wheel>(&event)) {
            wheelX += wheel->dx * WHEEL_DELTA;
            wheelY += wheel->dy * WHEEL_DELTA;
            auto x = LONG(wheelX), y = LONG(wheelY);
            wheelX -= x;
            wheelY -= y;
            if (y) {
                in = mouse(wheel->point, MOUSEEVENTF_WHEEL, DWORD(y));
                if (dispatch(1, &in) != 1)
                    return false;
            }
            if (!x)
                return true;
            in = mouse(wheel->point, MOUSEEVENTF_HWHEEL, DWORD(x));
        } else if (auto t = std::get_if<Text>(&event))
            return text(*t);
        else
            return false;
        // Respect Windows integrity boundaries and report partial sends as failure.
        return dispatch(1, &in) == 1;
    }
};
} // namespace ad::input
