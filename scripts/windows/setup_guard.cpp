// Read-only verifier run from the NSIS private plugins directory. It never
// invokes the old program, loads its DLLs, executes its uninstaller or updates
// user data. Only the wizard may decide to publish a directory after consent.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <shellapi.h>
#include <array>
#include <filesystem>
#include <set>
#include <string>
#include <nlohmann/json.hpp>
#include "setup_input.hpp"

namespace fs = std::filesystem;
namespace {
enum Result { previous = 20, current = 21, absent = 22, unsafe = 23 };
void require(bool ok) {
    if (!ok)
        throw unsafe;
}
struct File {
    HANDLE h;
    ~File() {
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
};
struct Algorithm {
    BCRYPT_ALG_HANDLE h{};
    ~Algorithm() {
        if (h)
            BCryptCloseAlgorithmProvider(h, 0);
    }
};
struct Hash {
    BCRYPT_HASH_HANDLE h{};
    ~Hash() {
        if (h)
            BCryptDestroyHash(h);
    }
};
std::string digest(BCRYPT_ALG_HANDLE algorithm, const fs::path &path, std::string *text = nullptr,
                   bool installation = true) {
    // Refuse a mapped image, a lock held by a running application, and
    // hardlinks. No bytes are written, even to a file opened for preflight.
    DWORD access = GENERIC_READ;
    if (installation) {
        access |= DELETE;
        if (path.extension() == L".exe" || path.extension() == L".dll")
            access |= GENERIC_WRITE;
    }
    File file{CreateFileW(path.c_str(), access, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                          FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
    BY_HANDLE_FILE_INFORMATION info{};
    require(file.h != INVALID_HANDLE_VALUE && GetFileType(file.h) == FILE_TYPE_DISK &&
            GetFileInformationByHandle(file.h, &info) && info.nNumberOfLinks == 1 &&
            !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
            info.nFileSizeHigh == 0 && info.nFileSizeLow <= (text ? 65536u : 128u * 1024 * 1024));
    Hash hash;
    require(BCryptCreateHash(algorithm, &hash.h, nullptr, 0, nullptr, 0, 0) == 0);
    std::array<unsigned char, 65536> buffer;
    DWORD count = 0;
    for (;;) {
        DWORD n = 0;
        require(ReadFile(file.h, buffer.data(), DWORD(buffer.size()), &n, nullptr));
        if (!n)
            break;
        require(n <= info.nFileSizeLow - count && BCryptHashData(hash.h, buffer.data(), n, 0) == 0);
        if (text)
            text->append(reinterpret_cast<const char *>(buffer.data()), n);
        count += n;
    }
    std::array<unsigned char, 32> result;
    require(count == info.nFileSizeLow && BCryptFinishHash(hash.h, result.data(), ULONG(result.size()), 0) == 0);
    const char *alphabet = "0123456789abcdef";
    std::string hex;
    for (auto byte : result) {
        hex += alphabet[byte >> 4];
        hex += alphabet[byte & 15];
    }
    return hex;
}
bool directory(const fs::path &p, bool allowMissing = false) {
    const auto attrs = GetFileAttributesW(p.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES && allowMissing && GetLastError() == ERROR_FILE_NOT_FOUND)
        return false;
    require(attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
            !(attrs & FILE_ATTRIBUTE_REPARSE_POINT));
    return true;
}
fs::path root(const wchar_t *supplied) {
    wchar_t shell[MAX_PATH]{};
#ifdef SETUP_FIXTURE
    require(SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr, SHGFP_TYPE_CURRENT, shell)));
    const auto path = fs::path(shell) / setup::sandbox;
#else
    require(SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, shell)));
    const auto path = fs::path(shell) / L"Programs";
#endif
    require(path.is_absolute() && path.root_name().native().size() == 2 &&
            CompareStringOrdinal(supplied, -1, path.c_str(), -1, TRUE) == CSTR_EQUAL);
    fs::path prefix = path.root_path();
    for (const auto &part : path.relative_path()) {
        prefix /= part;
        directory(prefix);
    }
    return path;
}
int inspect(const fs::path &folder) {
    if (!directory(folder, true))
        return absent;
    Algorithm alg;
    require(BCryptOpenAlgorithmProvider(&alg.h, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0);
    std::string manifest;
    const auto hash = digest(alg.h, folder / L"manifest.json", &manifest);
    const bool isNew = hash == setup::candidate;
    require(isNew || hash == setup::previous);
    // Parse only an exact build-pinned manifest. Neither a user-editable
    // marker nor a self-consistent replacement manifest proves ownership.
    const auto meta = nlohmann::json::parse(manifest);
    const auto &entries = meta.at("sha256");
    require(meta.at("variant") == "preview" && meta.at("platform") == "windows-x86_64" &&
            entries.is_object() && entries.size() == setup::fileCount);
    std::set<std::string> files{"manifest.json", ".ankidesk-preview", "Uninstall.exe"}, dirs;
#ifdef SETUP_FIXTURE
    files.emplace(".installer-test");
#endif
    for (const auto &[name, value] : entries.items()) {
        const auto p = fs::path(name);
        require(value.is_string() && !p.has_root_path() && name == p.generic_string() &&
                name.find("..") == std::string::npos && name.find(':') == std::string::npos &&
                files.insert(name).second);
        for (auto parent = p.parent_path(); !parent.empty(); parent = parent.parent_path())
            dirs.insert(parent.generic_string());
    }
    for (const auto &entry : fs::recursive_directory_iterator(folder)) {
        const auto name = entry.path().lexically_relative(folder).generic_string();
        auto attr = GetFileAttributesW(entry.path().c_str());
        require(attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_REPARSE_POINT));
        if (attr & FILE_ATTRIBUTE_DIRECTORY)
            require(dirs.erase(name) == 1);
        else
            require(files.erase(name) == 1);
    }
    require(files.empty() && dirs.empty());
    std::string marker;
    digest(alg.h, folder / L".ankidesk-preview", &marker);
    require(marker == (isNew ? setup::marker : setup::previousMarker));
#ifdef SETUP_FIXTURE
    std::string test;
    digest(alg.h, folder / L".installer-test", &test);
    require(test == "isolated installer");
#endif
    auto uninstall = digest(alg.h, folder / L"Uninstall.exe");
    if (isNew) {
        // NSIS emits its own uninstaller into the private plug-in directory.
        // Never take the expected hash from the installation being checked.
        wchar_t exe[MAX_PATH]{};
        auto n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        require(n && n < MAX_PATH);
        require(uninstall == digest(alg.h, fs::path(exe).parent_path() / L"Uninstall.exe", nullptr, false));
    } else {
        require(uninstall == setup::previousUninstaller);
    }
    for (const auto &[name, expected] : entries.items())
        require(digest(alg.h, folder / name) == expected.get<std::string>());
    return isNew ? current : previous;
}
} // namespace

int main() {
    try {
        int argc = 0;
        auto args = CommandLineToArgvW(GetCommandLineW(), &argc);
        require(args && argc == 3);
        auto base = root(args[1]);
        const std::wstring slot(args[2]);
        LocalFree(args);
        require(slot == L"live" || slot == L"stage" || slot == L"previous");
        const auto suffix = slot == L"live" ? L"" : slot == L"stage" ? L".installing" : setup::previousSuffix;
        return inspect(base / (std::wstring(L"AnkiDesk Community Preview") + suffix));
    } catch (...) {
        return unsafe;
    }
}
