#pragma once
// Shared dark/light theme preference for Qt Quick and native viewer/host chrome.
// Header-only and zero Qt/shell32 dependency so every desktop binary reads the same file.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ad::theme {

inline std::filesystem::path filePath() {
#ifdef _WIN32
    if (const wchar_t *local = _wgetenv(L"LOCALAPPDATA"); local && *local)
        return std::filesystem::path(local) / L"AnkiDesk" / L"ui-theme.ini";
    if (const wchar_t *profile = _wgetenv(L"USERPROFILE"); profile && *profile)
        return std::filesystem::path(profile) / L"AppData" / L"Local" / L"AnkiDesk" / L"ui-theme.ini";
    return {};
#else
    if (const char *home = std::getenv("HOME"); home && *home)
        return std::filesystem::path(home) / "Library" / "Application Support" / "AnkiDesk" / "ui-theme.ini";
    return {};
#endif
}

inline bool systemPrefersDark() {
#ifdef _WIN32
    DWORD light = 1, size = sizeof(light);
    const LONG rc = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &light,
        &size);
    if (rc == ERROR_SUCCESS)
        return light == 0;
#endif
    return true;
}

inline std::string readMode() {
    const auto path = filePath();
    if (path.empty())
        return "dark";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
        return "dark";
    std::ifstream in(path);
    std::string line;
    if (!std::getline(in, line))
        return "dark";
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ' || line.back() == '\t'))
        line.pop_back();
    if (line == "light")
        return "light";
    if (line == "system")
        return "system";
    return "dark";
}

inline bool isDark() {
    const auto mode = readMode();
    if (mode == "light")
        return false;
    if (mode == "system")
        return systemPrefersDark();
    return true;
}

inline bool saveMode(std::string_view mode) {
    if (mode != "dark" && mode != "light" && mode != "system")
        return false;
    const auto path = filePath();
    if (path.empty())
        return false;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec)
        return false;
    std::ofstream out(path, std::ios::trunc);
    if (!out)
        return false;
    out << mode << '\n';
    out.flush();
    return bool(out);
}

} // namespace ad::theme
