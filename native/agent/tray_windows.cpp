#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <thread>
#include "../ui/menu_windows.hpp"
#include "login_item.hpp"
#ifndef AD_TEST_ORIGIN
#include "login_windows.hpp"
#endif

namespace {
constexpr UINT callback = WM_APP + 17, reopen = WM_APP + 18;
#ifndef AD_TEST_ORIGIN
constexpr UINT loginAction = 105;
constexpr auto trayClass = L"AnkiDesk.Tray";
#else
constexpr auto trayClass = L"AnkiDesk.Tray.Lab";
#endif
constexpr UINT quitAction = 101, openAction = 102, logoutAction = 103, stopSharingAction = 104;
struct Tray {
    ad::State *state;
    NOTIFYICONDATAW icon{};
    ad::Phase current = ad::Phase::starting;
    ad::RenewalCommit renewal = ad::RenewalCommit::clean;
    bool controlling = false, sharing = false;
    UINT taskbar = RegisterWindowMessageW(L"TaskbarCreated");
    bool registered = false;
    unsigned missing = 0;
};
const wchar_t *title(ad::Phase phase) {
    switch (phase) {
    case ad::Phase::signIn:
    case ad::Phase::verify:
    case ad::Phase::denied:
    case ad::Phase::unavailable:
        return L"AnkiDesk · 等待登录";
    case ad::Phase::online:
        return L"AnkiDesk · 在线";
    case ad::Phase::retrying:
        return L"AnkiDesk · 重新连接中";
    default:
        return L"AnkiDesk · 正在启动";
    }
}
LRESULT CALLBACK handle(HWND window, UINT opt, WPARAM w, LPARAM l) {
    auto *t = reinterpret_cast<Tray *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!t)
        return DefWindowProcW(window, opt, w, l);
    if (t->taskbar && opt == t->taskbar) {
        t->registered = Shell_NotifyIconW(NIM_ADD, &t->icon) || Shell_NotifyIconW(NIM_MODIFY, &t->icon);
        return 0;
    }
    if (opt == reopen && t->state->interactive) {
        t->state->windowRequests.request();
        return 0;
    }
    if (opt == WM_CLOSE) {
        t->state->quit = true;
        return 0;
    }
    if (opt == WM_TIMER) {
        if (t->state->quit) {
            PostQuitMessage(0);
            return 0;
        }
#ifndef AD_TEST_ORIGIN
        if (t->state->loginRequest != ad::login::Request::idle) {
            ad::login::Apartment apartment;
            ad::login::service(*t->state, [&] {
                return SUCCEEDED(apartment.result) ? ad::login::settings().read() : ad::login::Status::unavailable;
            }, [&](ad::login::Status shown) { ad::login::toggle(window, *t->state, shown); });
        }
#endif
        auto next = t->state->phase.load();
        const auto renewal = t->state->renewal.load();
        if (t->current != next || t->renewal != renewal || t->state->controlling != t->controlling ||
            t->state->sharing != t->sharing) {
            t->controlling = t->state->controlling;
            t->sharing = t->state->sharing;
            t->current = next;
            t->renewal = renewal;
            lstrcpynW(t->icon.szTip,
                      t->controlling ? L"AnkiDesk · 正在共享 · 远程控制中"
                      : t->sharing   ? L"AnkiDesk · 正在共享 · 仅查看"
                      : renewal == ad::RenewalCommit::memory ? L"AnkiDesk · 登录续期未保存，请勿退出"
                      : renewal == ad::RenewalCommit::journal ? L"AnkiDesk · 登录续期已暂存，正在重试"
                                                              : title(next),
                      128);
            t->registered = Shell_NotifyIconW(NIM_MODIFY, &t->icon);
        }
        if (!t->registered) {
            t->registered = Shell_NotifyIconW(NIM_ADD, &t->icon) || Shell_NotifyIconW(NIM_MODIFY, &t->icon);
            if (!t->registered && ++t->missing >= 20)
                t->state->quit = true;
        } else {
            t->missing = 0;
        }
        return 0;
    }
    if (opt == callback && l == WM_LBUTTONUP && t->state->frontend) {
        t->state->windowRequests.request();
        return 0;
    }
    if (opt == callback && l == WM_RBUTTONUP) {
        POINT p{};
        GetCursorPos(&p);
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING | MF_DISABLED, 0, t->icon.szTip);
        if (t->state->sharing)
            AppendMenuW(menu, MF_STRING, stopSharingAction, L"立即停止共享");
        if (t->state->frontend)
            AppendMenuW(menu, MF_STRING, openAction, L"打开 AnkiDesk");
#ifndef AD_TEST_ORIGIN
        ad::login::Apartment apartment;
        auto shown =
            SUCCEEDED(apartment.result) ? ad::login::settings().read() : ad::login::Status::unavailable;
        t->state->loginStatus = shown;
        auto flags =
            MF_STRING | (shown == ad::login::Status::on ? MF_CHECKED : 0) |
            (ad::login::actionable(shown) && ad::login::available(*t->state) ? MF_ENABLED : MF_GRAYED);
        AppendMenuW(menu, flags, loginAction, ad::login::caption(shown));
#endif
        AppendMenuW(menu, MF_STRING, logoutAction, L"注销并退出");
        AppendMenuW(menu, MF_STRING, quitAction, L"退出 AnkiDesk");
        SetForegroundWindow(window);
        auto choice = ad::fluent::Menu::tray(window, menu, p);
#ifndef AD_TEST_ORIGIN
        if (choice == loginAction && SUCCEEDED(apartment.result)) {
            ad::login::toggle(window, *t->state, shown);
            t->state->loginStatus = ad::login::settings().read();
        }
#endif
        if (choice == stopSharingAction)
            t->state->stopSharing = true;
        if (choice == openAction)
            t->state->windowRequests.request();
        if (choice == logoutAction)
            t->state->logout = true;
        if (choice == quitAction || choice == logoutAction)
            t->state->quit = true;
        DestroyMenu(menu);
        return 0;
    }
    return DefWindowProcW(window, opt, w, l);
}
} // namespace
#ifndef AD_TEST_ORIGIN
bool ad::registeredLoginLaunch() {
    login::Apartment apartment;
    return SUCCEEDED(apartment.result) && login::settings().read() == login::Status::on;
}
#endif
int ad::tray(State &state, std::function<void()> work) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = handle;
    wc.lpszClassName = trayClass;
#ifndef AD_TEST_ORIGIN
    if (auto other = FindWindowW(trayClass, L"AnkiDesk")) {
        DWORD pid = 0;
        GetWindowThreadProcessId(other, &pid);
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (process) {
            std::array<wchar_t, 32768> path{}, self{};
            DWORD len = DWORD(path.size());
            bool same = QueryFullProcessImageNameW(process, 0, path.data(), &len) &&
                        GetModuleFileNameW(nullptr, self.data(), DWORD(self.size())) &&
                        CompareStringOrdinal(path.data(), -1, self.data(), -1, TRUE) == CSTR_EQUAL;
            CloseHandle(process);
            if (same && (state.loginLaunch || PostMessageW(other, reopen, 0, 0)))
                return 0;
        }
    }
#endif
    if (!RegisterClassW(&wc))
        return 2;
    HWND h = CreateWindowW(wc.lpszClassName, L"AnkiDesk", 0, 0, 0, 0, 0, nullptr, nullptr,
                           wc.hInstance, nullptr);
    if (!h)
        return 2;
    Tray t{&state};
    SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&t));
    t.icon.cbSize = sizeof(t.icon);
    t.icon.hWnd = h;
    t.icon.uID = 1;
    t.icon.uCallbackMessage = callback;
    t.icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    t.icon.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
    if (!t.icon.hIcon)
        t.icon.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    lstrcpynW(t.icon.szTip, title(t.current), 128);
    t.registered = Shell_NotifyIconW(NIM_ADD, &t.icon);
    // Explorer can still be initializing during login. Do not start presence
    // or any workers until the local stop/exit surface exists.
    for (unsigned i = 0; state.loginLaunch && !t.registered && i < 20; ++i) {
        // Only dispatch tray messages while waiting for the shell; a quit
        // request or interactive reopen during login must not be lost.
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 500, QS_ALLINPUT);
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT)
                state.quit = true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (state.quit || t.registered)
            break;
        t.registered = Shell_NotifyIconW(NIM_ADD, &t.icon) || Shell_NotifyIconW(NIM_MODIFY, &t.icon);
    }
    if (state.quit || !t.registered || !SetTimer(h, 1, 150, nullptr)) {
        if (t.registered)
            Shell_NotifyIconW(NIM_DELETE, &t.icon);
        DestroyWindow(h);
#ifdef AD_TEST_ORIGIN
        if (!state.quit && !state.interactive && !t.registered) {
            work();
            state.quit = true;
            return 0;
        }
#endif
        return 2;
    }
    login::present(state, state.loginLaunch);
#ifndef AD_TEST_ORIGIN
    {
        login::Apartment apartment;
        state.loginStatus =
            SUCCEEDED(apartment.result) ? login::settings().read() : login::Status::unavailable;
    }
#endif
    std::thread worker(std::move(work));
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    state.quit = true;
    worker.join();
    Shell_NotifyIconW(NIM_DELETE, &t.icon);
    KillTimer(h, 1);
    DestroyWindow(h);
    return 0;
}
