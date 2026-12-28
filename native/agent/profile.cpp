#include "profile.hpp"
#include <stdexcept>
#include <array>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <shlobj.h>
#else
#include <mach-o/dyld.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdlib>
#endif
namespace ad {
namespace fs = std::filesystem;
namespace {
bool serviceProfileEnabled = false;
#ifdef _WIN32
void applySystemAdminsDacl(const fs::path &path) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)", SDDL_REVISION_1, &sd, nullptr))
        return;
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = nullptr;
    if (GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) && present) {
        SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT,
                              DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                              nullptr, nullptr, dacl, nullptr);
    }
    LocalFree(sd);
}
#endif
} // namespace
void setServiceProfileMode(bool enabled) { serviceProfileEnabled = enabled; }
bool isServiceProfileMode() { return serviceProfileEnabled; }
fs::path executableDirectory() {
#ifdef _WIN32
    std::array<wchar_t, 32768> path{};
    DWORD size = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    if (!size || size >= path.size())
        throw std::runtime_error("image path");
#else
    std::array<char, 4096> path{};
    uint32_t size = path.size();
    if (_NSGetExecutablePath(path.data(), &size) != 0)
        throw std::runtime_error("image path");
#endif
    return fs::canonical(path.data()).parent_path();
}
fs::path profileDirectory() {
#ifdef _WIN32
    PWSTR raw = nullptr;
    REFKNOWNFOLDERID rootId = serviceProfileEnabled ? FOLDERID_ProgramData : FOLDERID_LocalAppData;
    if (FAILED(SHGetKnownFolderPath(rootId, 0, nullptr, &raw)))
        throw std::runtime_error("local application data");
    fs::path base(raw);
    CoTaskMemFree(raw);
#else
    const char *home = std::getenv("HOME");
    if (!home || !fs::path(home).is_absolute())
        throw std::runtime_error("home");
    auto base = fs::path(home) / "Library" / "Application Support";
    fs::create_directories(base);
#endif
    // Keep signed and development identities separate from each other and from retired clients.
#if defined(AD_SIGNED_UPGRADE) && !defined(AD_TEST_ORIGIN)
    auto dir = base / "io.github.ankidesk.desktop.signed";
#else
    auto dir = base / "io.github.ankidesk.desktop";
#endif
    for (auto &path : {dir, dir / "home", dir / "tmp"}) {
        fs::create_directory(path);
        if (!fs::is_directory(path) || fs::is_symlink(path))
            throw std::runtime_error("unsafe profile");
#ifdef _WIN32
        if (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)
            throw std::runtime_error("profile redirect");
        if (serviceProfileEnabled)
            applySystemAdminsDacl(path);
#else
        struct stat st{};
        if (lstat(path.c_str(), &st) != 0 || st.st_uid != getuid() || (st.st_mode & 077))
            throw std::runtime_error("private profile required");
#endif
    }
    return dir;
}
#ifdef _WIN32
namespace {
std::string wideToUtf8(const std::wstring &w) {
    if (w.empty())
        return {};
    int len = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), int(w.size()), nullptr, 0, nullptr,
                                  nullptr);
    if (len <= 0)
        return {};
    std::string out(size_t(len), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), int(w.size()), out.data(), len, nullptr,
                            nullptr) != len)
        return {};
    return out;
}
std::wstring utf8ToWide(const std::string &s) {
    if (s.empty() || s.find('\0') != s.npos)
        return {};
    int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    if (len <= 0)
        return {};
    std::wstring out(size_t(len), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), out.data(), len) != len)
        return {};
    return out;
}
} // namespace
std::string defaultDownloadDirectory() {
    PWSTR raw = nullptr;
    fs::path base;
    if (serviceProfileEnabled) {
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_PublicDownloads, 0, nullptr, &raw)) && raw) {
            base = fs::path(raw);
            CoTaskMemFree(raw);
        } else {
            return wideToUtf8((profileDirectory() / L"Downloads").wstring());
        }
    } else if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &raw)) && raw) {
        base = fs::path(raw);
        CoTaskMemFree(raw);
    } else if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &raw)) && raw) {
        base = fs::path(raw) / L"Downloads";
        CoTaskMemFree(raw);
    } else {
        base = profileDirectory() / L"Downloads";
    }
    return wideToUtf8((base / L"AnkiDesk").wstring());
}
bool ensureDirectory(const std::string &utf8Path) {
    auto wide = utf8ToWide(utf8Path);
    if (wide.empty())
        return false;
    fs::path p(wide);
    if (!p.is_absolute())
        return false;
    std::error_code ec;
    fs::create_directories(p, ec);
    if (ec)
        return false;
    DWORD attrs = GetFileAttributesW(p.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
           !(attrs & FILE_ATTRIBUTE_REPARSE_POINT);
}
#else
std::string defaultDownloadDirectory() {
    const char *home = std::getenv("HOME");
    if (home && fs::path(home).is_absolute())
        return (fs::path(home) / "Downloads" / "AnkiDesk").string();
    return (profileDirectory() / "Downloads").string();
}
bool ensureDirectory(const std::string &utf8Path) {
    if (utf8Path.empty() || utf8Path.find('\0') != utf8Path.npos)
        return false;
    fs::path p(utf8Path);
    if (!p.is_absolute())
        return false;
    std::error_code ec;
    fs::create_directories(p, ec);
    if (ec)
        return false;
    auto st = fs::symlink_status(p, ec);
    return !ec && st.type() == fs::file_type::directory;
}
#endif
} // namespace ad
