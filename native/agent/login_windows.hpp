#pragma once
#include "login_item.hpp"
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <array>
#include <filesystem>
#include <memory>
#include <string_view>

namespace ad::login {
namespace fs = std::filesystem;
constexpr auto shortcutName = L"AnkiDesk Community Preview.lnk";
constexpr auto description = L"AnkiDesk Community Preview (io.github.ankidesk.native.preview)";
constexpr auto argument = L"--login-item";
inline bool ordinary(const fs::path &path, bool directory) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_REPARSE_POINT) &&
           bool(a & FILE_ATTRIBUTE_DIRECTORY) == directory;
}
struct Apartment {
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~Apartment() {
        if (SUCCEEDED(result))
            CoUninitialize();
    }
};
struct Release {
    void operator()(IUnknown *p) const { p->Release(); }
};
// Never resolve a target or launch a shell helper. A different user's link or
// even just a changed argument is a conflict, not a setting we may overwrite.
class Shortcut {
    std::unique_ptr<IShellLinkW, Release> link;
    std::unique_ptr<IPersistFile, Release> file;

  public:
    Shortcut() {
        IShellLinkW *raw = nullptr;
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&raw))))
            return;
        link.reset(raw);
        IPersistFile *persist = nullptr;
        if (SUCCEEDED(raw->QueryInterface(IID_PPV_ARGS(&persist))))
            file.reset(persist);
    }
    bool matches(const fs::path &path, const fs::path &exe) {
        if (!file || FAILED(file->Load(path.c_str(), STGM_READ)))
            return false;
        std::array<wchar_t, MAX_PATH> target{}, label{};
        std::wstring args(32768, L'\0');
        return link->GetPath(target.data(), int(target.size()), nullptr, SLGP_RAWPATH) == S_OK &&
               CompareStringOrdinal(target.data(), -1, exe.c_str(), -1, TRUE) == CSTR_EQUAL &&
               link->GetArguments(args.data(), int(args.size())) == S_OK &&
               std::wstring_view(args.c_str()) == argument &&
               link->GetDescription(label.data(), int(label.size())) == S_OK &&
               std::wstring_view(label.data()) == description;
    }
    bool save(const fs::path &path, const fs::path &exe) {
        return file && SUCCEEDED(link->SetPath(exe.c_str())) && SUCCEEDED(link->SetArguments(argument)) &&
               SUCCEEDED(link->SetWorkingDirectory(exe.parent_path().c_str())) &&
               SUCCEEDED(link->SetDescription(description)) && SUCCEEDED(file->Save(path.c_str(), TRUE));
    }
};
struct Settings {
    fs::path exe, folder;
    bool valid() const {
        return !exe.empty() && !folder.empty() && exe.native().size() < MAX_PATH &&
               (folder / shortcutName).native().size() < MAX_PATH && ordinary(exe, false) &&
               ordinary(exe.parent_path(), true) && ordinary(folder, true);
    }
    Status read() const {
        if (exe.empty())
            return Status::notInstalled;
        if (!valid())
            return Status::unavailable;
        auto path = folder / shortcutName;
        auto attr = GetFileAttributesW(path.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES)
            return GetLastError() == ERROR_FILE_NOT_FOUND ? Status::off : Status::unavailable;
        return ordinary(path, false) && Shortcut().matches(path, exe) ? Status::on : Status::conflict;
    }
    bool write(bool enable) const {
        if (read() != (enable ? Status::off : Status::on))
            return false;
        auto dest = folder / shortcutName;
        if (!enable) {
            // Validate and delete the very same file, even if the entry is
            // replaced while the user is answering the confirmation dialog.
            BY_HANDLE_FILE_INFORMATION before{}, info{};
            {
                auto read = CreateFileW(dest.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                if (read == INVALID_HANDLE_VALUE)
                    return false;
                std::unique_ptr<void, decltype(&CloseHandle)> pin(read, CloseHandle);
                if (!GetFileInformationByHandle(read, &before) || before.nNumberOfLinks != 1 ||
                    (before.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
                    !Shortcut().matches(dest, exe))
                    return false;
            }
            auto file = CreateFileW(dest.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (file == INVALID_HANDLE_VALUE)
                return false;
            std::unique_ptr<void, decltype(&CloseHandle)> close(file, CloseHandle);
            if (!GetFileInformationByHandle(file, &info) || info.nNumberOfLinks != 1 ||
                (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
                before.dwVolumeSerialNumber != info.dwVolumeSerialNumber ||
                before.nFileIndexHigh != info.nFileIndexHigh || before.nFileIndexLow != info.nFileIndexLow ||
                CompareFileTime(&before.ftLastWriteTime, &info.ftLastWriteTime))
                return false;
            FILE_DISPOSITION_INFO dispose{TRUE};
            return SetFileInformationByHandle(file, FileDispositionInfo, &dispose, sizeof(dispose)) != 0;
        }
        // Save in a new private staging directory, never directly over a
        // pre-existing entry in Startup. Publish only a validated shortcut.
        GUID id{};
        wchar_t unique[40]{};
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, unique, 40))
            return false;
        auto temp = exe.parent_path() / unique;
        if (!CreateDirectoryW(temp.c_str(), nullptr))
            return false;
        auto staging = temp / shortcutName;
        const bool ok = Shortcut().save(staging, exe) && ordinary(staging, false) &&
                        Shortcut().matches(staging, exe) &&
                        MoveFileExW(staging.c_str(), dest.c_str(), MOVEFILE_WRITE_THROUGH);
        if (!ok)
            DeleteFileW(staging.c_str());
        RemoveDirectoryW(temp.c_str());
        return ok;
    }
};
#ifndef AD_SHORTCUT_FIXTURE
inline fs::path known(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    auto result = SHGetKnownFolderPath(id, 0, nullptr, &raw);
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> buffer(raw, CoTaskMemFree);
    if (FAILED(result) || !raw)
        return {};
    return fs::path(raw);
}
inline Settings settings() {
    auto base = known(FOLDERID_LocalAppData);
    if (base.empty())
        return {};
    auto install = base / L"Programs" / L"AnkiDesk Community Preview";
    auto exe = install / L"AnkiDesk.exe";
    std::array<wchar_t, MAX_PATH> actual{};
    auto n = GetModuleFileNameW(nullptr, actual.data(), DWORD(actual.size()));
    if (!n || n >= actual.size() ||
        CompareStringOrdinal(actual.data(), -1, exe.c_str(), -1, TRUE) != CSTR_EQUAL ||
        !ordinary(install / L".ankidesk-preview", false) || !ordinary(install / L"Uninstall.exe", false))
        return {};
    return {exe, known(FOLDERID_Startup)};
}
inline const wchar_t *caption(Status s) {
    switch (s) {
    case Status::on:
    case Status::off:
        return L"登录时启动到托盘…";
    case Status::notInstalled:
        return L"安装后可设置登录启动";
    case Status::conflict:
        return L"启动文件夹中已有同名项";
    default:
        return L"登录启动暂不可用";
    }
}
inline void toggle(HWND parent, State &state, Status shown) {
    if (!available(state))
        return;
    auto answer = [&](bool enable) {
        const auto text = enable ? L"登录 Windows 时启动 "
                                   L"AnkiDesk？\n\n仅在当前用户的启动文件夹添加快捷方式。登录后显示托盘图标，"
                                   L"恢复已有账号，不会授予新的远控或文件权限。系统启动设置优先。"
                                 : L"移除 AnkiDesk 的登录启动快捷方式？当前连接不受影响。";
        return MessageBoxW(parent, text, L"AnkiDesk · 登录时启动",
                           MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
    };
    auto result = change(
        state, shown, [] { return settings().read(); }, answer,
        [](bool enable) { return settings().write(enable); });
    if (result != Result::changed && result != Result::cancelled && available(state))
        MessageBoxW(parent, L"无法确认变更，请检查系统启动设置及快捷方式。", L"AnkiDesk",
                    MB_OK | MB_ICONWARNING);
}
#endif
} // namespace ad::login
