#include "upgrade.hpp"
#if !defined(AD_TEST_ORIGIN) && !defined(AD_SIGNED_UPGRADE)
#error The preview must never include a previous-profile reader
#endif
#include <filesystem>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <aclapi.h>
#include <shlobj.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <pwd.h>
#endif
namespace ad::upgrade {
namespace fs = std::filesystem;
static fs::path sourceFolder() {
#ifdef AD_TEST_ORIGIN
    // No path comes from Qt or from the source JSON. The lab recognizes
    // only a fixture under its disposable profile, never the home directory.
    return fs::current_path() / "upgrade-fixture";
#elif defined(_WIN32)
    PWSTR home = nullptr;
    check(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &home)));
    fs::path path(home);
    CoTaskMemFree(home);
    check(path.is_absolute() && GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED);
    return path / L".ankidesk";
#else
    std::array<char, 16384> buf{};
    passwd user{}, *found = nullptr;
    check(!getpwuid_r(getuid(), &user, buf.data(), buf.size(), &found) && found && user.pw_dir);
    fs::path home(user.pw_dir);
    check(home.is_absolute());
    return home / ".ankidesk";
#endif
}
#ifdef _WIN32
namespace {
struct File {
    HANDLE h = INVALID_HANDLE_VALUE;
    File(const fs::path &path, bool directory, bool lock = false) {
        h = CreateFileW(path.c_str(), GENERIC_READ | (lock ? GENERIC_WRITE : 0),
                        FILE_SHARE_READ | (lock ? FILE_SHARE_WRITE : 0), nullptr, OPEN_EXISTING,
                        FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr);
        check(h != INVALID_HANDLE_VALUE);
        try {
            BY_HANDLE_FILE_INFORMATION info{};
            check(GetFileType(h) == FILE_TYPE_DISK && GetFileInformationByHandle(h, &info) &&
                  !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                  bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == directory &&
                  (directory || info.nNumberOfLinks == 1));
            // The built-in owner rights check is not a substitute for rejecting
            // a redirected path or a second link to a different file.
            PSID owner = nullptr;
            PSECURITY_DESCRIPTOR security = nullptr;
            check(GetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr,
                                  nullptr, &security) == ERROR_SUCCESS);
            HANDLE token = nullptr;
            DWORD size = 0;
            alignas(TOKEN_USER) unsigned char bytes[512];
            bool own = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) &&
                       GetTokenInformation(token, TokenUser, bytes, sizeof(bytes), &size) && owner &&
                       EqualSid(owner, reinterpret_cast<TOKEN_USER *>(bytes)->User.Sid);
            if (token)
                CloseHandle(token);
            LocalFree(security);
            check(own);
        } catch (...) {
            CloseHandle(h);
            throw;
        }
    }
    File(const File &) = delete;
    ~File() { CloseHandle(h); }
};
} // namespace
struct Source::Handles {
    fs::path root = sourceFolder();
    File dir{root, true}, instance{root / L"instance.lock", false, true};
    Handles() {
        OVERLAPPED region{};
        if (!LockFileEx(instance.h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &region))
            throw Busy{};
    }
    size_t read(char *bytes, size_t capacity) const {
        File file(root / L"client-session.json", false);
        LARGE_INTEGER n{};
        check(GetFileSizeEx(file.h, &n) && n.QuadPart > 0 && uint64_t(n.QuadPart) <= capacity);
        DWORD used = 0;
        check(ReadFile(file.h, bytes, DWORD(n.QuadPart), &used, nullptr) && used == n.QuadPart);
        return used;
    }
};
#else
namespace {
struct File {
    int fd;
    explicit File(int descriptor, bool directory = false, bool lock = false) : fd(descriptor) {
        check(fd >= 0);
        struct stat st{};
        if (fstat(fd, &st) || st.st_uid != getuid() || (st.st_mode & (directory || lock ? 0022 : 0077)) ||
            (directory ? !S_ISDIR(st.st_mode) : (!S_ISREG(st.st_mode) || st.st_nlink != 1))) {
            close(fd);
            throw Refused{};
        }
    }
    File(const File &) = delete;
    ~File() { close(fd); }
};
} // namespace
struct Source::Handles {
    File dir{open(sourceFolder().c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_DIRECTORY), true};
    File instance{openat(dir.fd, "instance.lock", O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK), false, true};
    Handles() {
        struct flock region{};
        region.l_type = F_WRLCK;
        region.l_whence = SEEK_SET;
        // Use the same POSIX byte-range lock as the source desktop instance.
        if (fcntl(instance.fd, F_SETLK, &region) == -1)
            throw Busy{};
    }
    static void same(int fd, int parent, const char *name) {
        struct stat actual{}, named{};
        check(!fstat(fd, &actual) && !fstatat(parent, name, &named, AT_SYMLINK_NOFOLLOW) &&
              actual.st_dev == named.st_dev && actual.st_ino == named.st_ino);
    }
    size_t read(char *bytes, size_t capacity) const {
        same(dir.fd, AT_FDCWD, sourceFolder().c_str());
        same(instance.fd, dir.fd, "instance.lock");
        File file(openat(dir.fd, "client-session.json", O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
        struct stat st{};
        check(!fstat(file.fd, &st) && st.st_size > 0 && uint64_t(st.st_size) <= capacity);
        auto count = ::read(file.fd, bytes, capacity);
        check(count == st.st_size);
        same(file.fd, dir.fd, "client-session.json");
        return size_t(count);
    }
};
#endif
Source::Source() : handles(std::make_unique<Handles>()) {}
Source::~Source() = default;
void Source::read(const std::string &origin, Record &record) const {
    auth::Secret<32768> raw;
    auto buffer = reinterpret_cast<char *>(raw.data.data());
    auto n = handles->read(buffer, raw.data.size());
    decode({buffer, n}, origin, record);
}
} // namespace ad::upgrade
