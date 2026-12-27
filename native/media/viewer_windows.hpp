#pragma once
#include "../session/input_session.hpp"
#include "viewport.hpp"
#include <windows.h>
#include <shellapi.h>
#include <string>
#include <vector>
namespace ad::input {
// Process only messages addressed to the active viewer itself. No global hooks,
// background forwarding, raw input registration, or clipboard access.
class WinViewer {
    ViewerInput remote;
    bool permitted = false, suspended = false, composing = false, userPaused = false;
    static constexpr UINT toggle = 0xa000, firstShortcut = 0xa100;
    HMENU actions = nullptr; // Owned by the window system menu after insertion.
    void updateActions(bool active) const {
        if (!actions)
            return;
        for (unsigned j = 0; j < shortcuts.size(); ++j)
            if (shortcut(remote.peer(), j))
                EnableMenuItem(actions, firstShortcut + 16 * j, MF_BYCOMMAND | (active ? MF_ENABLED : MF_GRAYED));
    }
    void installActions(HMENU menu) {
        auto submenu = CreatePopupMenu();
        if (!submenu)
            return;
        for (unsigned j = 0; j < shortcuts.size(); ++j) {
            auto item = shortcut(remote.peer(), j);
            if (!item)
                continue;
            wchar_t name[48]{};
            if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, item->label, -1, name, 24)) {
                DestroyMenu(submenu);
                return;
            }
            if (item->edit) {
                auto offset = wcslen(name);
                swprintf(name + offset, std::size(name) - offset, L"\t%ls%lc",
                         remote.peer() == KeyTarget::mac ? L"⌘" : L"Ctrl+", wchar_t('A' + item->usage - 4));
            }
            if (GetMenuItemCount(submenu) > 0 && (j == 3 || j == 8))
                AppendMenuW(submenu, MF_SEPARATOR, 0, nullptr);
            if (!AppendMenuW(submenu, MF_STRING | MF_GRAYED, firstShortcut + 16 * j, name)) {
                DestroyMenu(submenu);
                return;
            }
        }
        if (AppendMenuW(menu, MF_POPUP, UINT_PTR(submenu), L"发送按键"))
            actions = submenu;
        else
            DestroyMenu(submenu);
    }
    std::function<void()> pasteFiles;
    std::function<void(const std::vector<std::string> &)> dropFiles;
    wchar_t high = 0;
    static std::optional<Position> map(const display::Viewport &viewport, POINT p) {
        auto value = viewport.map({double(p.x), double(p.y)});
        if (!value)
            return {};
        return Position{float(value->x), float(value->y)};
    }
    void pause(HWND hwnd) {
        remote.focus(false);
        updateActions(false);
        high = 0;
        if (GetCapture() == hwnd)
            ReleaseCapture();
        SetWindowTextW(hwnd, L"AnkiDesk · 仅查看 · F8 启用控制");
    }
    void text(wchar_t c) {
        if (IS_HIGH_SURROGATE(c)) {
            high = c;
            return;
        }
        wchar_t pair[2]{high, c};
        high = 0;
        if (c < 32 || c == 127 || (IS_LOW_SURROGATE(c) && !pair[0]))
            return;
        bool two = !!IS_LOW_SURROGATE(c);
        char bytes[4];
        int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, pair + (two ? 0 : 1), two ? 2 : 1, bytes,
                                    sizeof(bytes), nullptr, nullptr);
        if (n > 0)
            remote.text(View(bytes, size_t(n)));
    }

  public:
    void bind(HWND h, std::function<bool(const Frame &)> send, KeyTarget target) {
        remote.bind(std::move(send), target);
        permitted = true;
        userPaused = false;
        auto menu = GetSystemMenu(h, FALSE);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, toggle, L"切换键鼠控制\tF8");
        installActions(menu);
        if (!suspended && GetForegroundWindow() == h && GetFocus() == h && !IsIconic(h)) {
            remote.focus(true);
            updateActions(remote.canChoose());
            SetWindowTextW(h, L"AnkiDesk · 远程控制");
        } else {
            pause(h);
        }
    }
    void showShortcutMenu(HWND hwnd, int x, int y) {
        if (!actions || !permitted || suspended)
            return;
        TrackPopupMenu(actions, TPM_LEFTALIGN | TPM_TOPALIGN, x, y, 0, hwnd, nullptr);
    }
    void setDropFiles(std::function<void(const std::vector<std::string> &)> cb) {
        dropFiles = std::move(cb);
    }
    void changingScreen(HWND hwnd) {
        if (!suspended && permitted && remote.enabled())
            pause(hwnd);
        if (GetCapture() == hwnd)
            ReleaseCapture();
    }
    void setPaste(std::function<void()> request) { pasteFiles = std::move(request); }
    void suspend(HWND hwnd, bool value) {
        if (permitted)
            pause(hwnd);
        suspended = value;
        SetWindowTextW(hwnd, value       ? L"AnkiDesk · 数据中断，正在恢复"
                             : permitted ? L"AnkiDesk · 仅查看 · F8 启用控制"
                                         : L"AnkiDesk · 仅查看");
    }
    bool good() const { return remote.good(); }
    void close() {
        remote.disconnect();
        actions = nullptr;
        permitted = false;
    }
    bool handle(HWND h, UINT msg, WPARAM w, LPARAM l, const display::Viewport &viewport, bool stable) {
        return dispatch(h, msg, w, l, viewport, stable, GetForegroundWindow());
    }

  private:
#ifdef AD_TEST_EVENT_SINK
    friend struct PrivateViewerTest;
#endif
    bool dispatch(HWND h, UINT msg, WPARAM w, LPARAM l, const display::Viewport &viewport, bool stable,
                  HWND foreground) {
        if (msg == WM_IME_STARTCOMPOSITION) {
            high = 0;
            composing = true;
        }
        if (msg == WM_IME_ENDCOMPOSITION || msg == WM_KILLFOCUS)
            composing = false;
        if (msg == WM_INITMENUPOPUP && actions && HMENU(w) == actions) {
            updateActions(stable && !suspended && foreground == h && GetFocus() == h &&
                          !IsIconic(h) && !high && !composing && remote.canChoose());
            return true;
        }
        const auto command = w & ~WPARAM(15);
        if (msg == WM_SYSCOMMAND && command >= firstShortcut && command < firstShortcut + 16 * shortcuts.size()) {
            // A queued menu choice cannot activate control, survive a focus
            // loss, or send a local clipboard payload as a side effect.
            if (actions && stable && permitted && !suspended && !high && !composing && foreground == h &&
                GetFocus() == h && !IsIconic(h))
                remote.choose(unsigned(command - firstShortcut) / 16);
            return true;
        }
        if (suspended)
            return false;
        if (stable && !composing && !high && (dropFiles || pasteFiles) && msg == WM_KEYDOWN && w == 'V' &&
            !(l & (1L << 30)) && foreground == h && GetFocus() == h && !IsIconic(h) &&
            (GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_MENU) & 0x8000) &&
            !(GetKeyState(VK_SHIFT) & 0x8000) && IsClipboardFormatAvailable(CF_HDROP)) {
            if (dropFiles && OpenClipboard(h)) {
                std::vector<std::string> paths;
                if (HANDLE data = GetClipboardData(CF_HDROP)) {
                    HDROP hdrop = static_cast<HDROP>(data);
                    UINT count = DragQueryFileW(hdrop, 0xFFFFFFFF, nullptr, 0);
                    if (count > 64)
                        count = 64;
                    for (UINT i = 0; i < count; ++i) {
                        UINT len = DragQueryFileW(hdrop, i, nullptr, 0);
                        if (!len || len >= 2048)
                            continue;
                        std::wstring wide(size_t(len) + 1, L'\0');
                        if (DragQueryFileW(hdrop, i, wide.data(), len + 1) == len) {
                            int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), int(len),
                                                        nullptr, 0, nullptr, nullptr);
                            if (n > 0 && n < 4096) {
                                std::string utf8(size_t(n), '\0');
                                if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), int(len),
                                                        utf8.data(), n, nullptr, nullptr) == n)
                                    paths.push_back(std::move(utf8));
                            }
                        }
                    }
                }
                CloseClipboard();
                if (!paths.empty()) {
                    dropFiles(paths);
                    return true;
                }
            }
            if (pasteFiles) {
                if (permitted)
                    pause(h);
                pasteFiles();
                return true;
            }
        }
        if (!permitted)
            return false;
        if (msg == WM_KILLFOCUS || msg == WM_CANCELMODE || msg == WM_CLOSE || msg == WM_DESTROY ||
            (msg == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE) || (msg == WM_SIZE && w == SIZE_MINIMIZED) ||
            (msg == WM_CAPTURECHANGED && remote.dragging())) {
            pause(h);
            return false;
        }
        if (msg == WM_SETFOCUS || (msg == WM_ACTIVATE && LOWORD(w) != WA_INACTIVE)) {
            if (!userPaused && stable && !composing && !suspended && foreground == h && !IsIconic(h) &&
                !remote.enabled()) {
                remote.focus(true);
                updateActions(remote.canChoose());
                SetWindowTextW(h, L"AnkiDesk · 远程控制");
            }
            return false;
        }
        if (foreground != h || GetFocus() != h || IsIconic(h))
            return false;
        if ((msg == WM_KEYDOWN && w == VK_F8) || (msg == WM_SYSCOMMAND && command == toggle)) {
            if (msg == WM_KEYDOWN && (l & (1L << 30)))
                return true;
            if (remote.enabled()) {
                userPaused = true;
                pause(h);
            } else if (stable && !composing) {
                userPaused = false;
                remote.focus(true);
                updateActions(remote.canChoose());
                SetWindowTextW(h, L"AnkiDesk · 远程控制 · F8 切换");
            }
            return true;
        }
        if (!stable || !remote.enabled())
            return false;
        POINT p{short(LOWORD(l)), short(HIWORD(l))};
        if (msg == WM_MOUSEMOVE) {
            if (auto pt = map(viewport, p))
                remote.move(*pt);
            return true;
        }
        if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) {
            if (ScreenToClient(h, &p))
                if (auto pt = map(viewport, p)) {
                    const float d = float(short(HIWORD(w))) / WHEEL_DELTA;
                    remote.wheel(msg == WM_MOUSEHWHEEL ? d : 0, msg == WM_MOUSEWHEEL ? d : 0, *pt);
                }
            return true;
        }
        if (msg >= WM_LBUTTONDOWN && msg <= WM_MBUTTONDBLCLK) {
            auto button = 1 + (msg - WM_LBUTTONDOWN) / 3;
            bool down = (msg - WM_LBUTTONDOWN) % 3 != 1;
            remote.button(button, down, map(viewport, p));
            if (remote.dragging())
                SetCapture(h);
            else if (GetCapture() == h)
                ReleaseCapture();
            return true;
        }
        if (msg == WM_CHAR || msg == WM_IME_CHAR) {
            // Consume the committed UTF-16 unit once. In particular, do not
            // also let DefWindowProc translate WM_IME_CHAR into WM_CHAR.
            if (w <= 0xffff && !remote.pressed(0xe0) && !remote.pressed(0xe4) &&
                !remote.pressed(0xe3) && !remote.pressed(0xe7))
                text(wchar_t(w));
            else
                high = 0;
            return true;
        }
        if (msg == WM_SYSCHAR)
            return true;
        if (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP) {
            if (msg == WM_SYSKEYDOWN && w == VK_F4) {
                pause(h);
                return false;
            }
            if (w == VK_F8)
                return true;
            if (w == VK_PROCESSKEY || w == VK_PACKET)
                return false; // the scan field is not a physical command
            unsigned usage = winUsage((unsigned(l) >> 16) & 0x1ff);
            if (!usage)
                return false;
            bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
            if (composing) {
                // Candidate navigation/confirmation belongs to the local IME.
                // A key held before composition must still be releasable.
                if (!down && remote.pressed(usage))
                    remote.key(usage, false);
                return false;
            }
            bool shortcut = remote.pressed(0xe0) || remote.pressed(0xe4) || remote.pressed(0xe2) ||
                            remote.pressed(0xe6) || remote.pressed(0xe3) || remote.pressed(0xe7);
            bool printable = usage < 40 || (usage >= 44 && usage <= 56) ||
                             (usage >= 84 && usage <= 87) || (usage >= 89 && usage <= 99);
            if (!down || !printable || shortcut)
                remote.key(usage, down);
            return true;
        }
        return false;
    }
};
} // namespace ad::input
