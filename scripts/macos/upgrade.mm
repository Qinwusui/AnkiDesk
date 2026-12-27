// Offline, user-initiated preview switcher, separate from the client. Only
// complete, build-pinned signed bundles can take either side of the swap.
#import <AppKit/AppKit.h>
#import <Security/Security.h>
#include <CommonCrypto/CommonDigest.h>
#include <array>
#include <fcntl.h>
#include <filesystem>
#include <map>
#include <libproc.h>
#include <stdexcept>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#include "upgrade_input.hpp"

namespace offline {
namespace fs = std::filesystem;
constexpr char appName[] = "AnkiDesk Community Preview.app";
enum class Version { absent, previous, current };
enum class Action { upgrade, rollback };
void require(bool ok, const char *reason = "程序内容与已核验的预览版不一致。请保留原件并检查来源。") {
    if (!ok)
        throw std::runtime_error(reason);
}
struct Descriptor {
    const int value;
    explicit Descriptor(int fd) : value(fd) { require(value >= 0, "无法安全打开程序或目录。请检查权限和位置。"); }
    Descriptor(const Descriptor &) = delete;
    ~Descriptor() { close(value); }
};
class Digest {
    CC_SHA256_CTX ctx{};
  public:
    Digest() { require(CC_SHA256_Init(&ctx)); }
    void add(const void *data, size_t size) {
        require(size <= UINT32_MAX && CC_SHA256_Update(&ctx, data, CC_LONG(size)));
    }
    std::string finish() {
        unsigned char bytes[CC_SHA256_DIGEST_LENGTH];
        require(CC_SHA256_Final(bytes, &ctx));
        std::string output;
        constexpr char alphabet[] = "0123456789abcdef";
        for (auto v : bytes) {
            output.push_back(alphabet[v >> 4]);
            output.push_back(alphabet[v & 15]);
        }
        return output;
    }
};
bool same(const struct stat &a, const struct stat &b) {
    return a.st_ino == b.st_ino && a.st_dev == b.st_dev;
}
struct stat metadata(const fs::path &path) {
    struct stat info{};
    require(lstat(path.c_str(), &info) == 0);
    return info;
}
std::string fileHash(const fs::path &path, const struct stat &before) {
    Descriptor file(open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
    struct stat now{};
    require(fstat(file.value, &now) == 0 && same(before, now) && S_ISREG(now.st_mode) && now.st_nlink == 1);
    Digest digest;
    std::array<uint8_t, 65536> buffer;
    off_t count = 0;
    while (true) {
        auto size = read(file.value, buffer.data(), buffer.size());
        if (size == -1 && errno == EINTR)
            continue;
        require(size >= 0 && size <= now.st_size - count);
        if (!size)
            break;
        count += size;
        digest.add(buffer.data(), size_t(size));
    }
    require(count == now.st_size);
    return digest.finish();
}
// Same canonical records as mac_upgrade.fingerprint. Never traverse a framework
// link. The target itself, executable bits, directory set and all bytes count.
std::string fingerprint(const fs::path &path, const struct stat &base) {
    std::map<std::string, std::string> entries;
    uint64_t total = 0;
    for (const auto &entry : fs::recursive_directory_iterator(path)) {
        auto name = entry.path().lexically_relative(path).native();
        auto info = metadata(entry.path());
        require(info.st_dev == base.st_dev && entries.size() < 1024 && name.size() <= 1024);
        std::string value;
        char kind;
        if (S_ISLNK(info.st_mode)) {
            auto target = fs::read_symlink(entry.path());
            require(!target.is_absolute());
            for (const auto &part : target)
                require(part != "..");
            value = target.native();
            kind = 'l';
        } else if (S_ISDIR(info.st_mode)) {
            kind = 'd';
        } else {
            require(S_ISREG(info.st_mode) && info.st_size >= 0 && !(info.st_mode & (S_ISUID | S_ISGID)));
            total += uint64_t(info.st_size);
            require(total <= 512ull * 1024 * 1024);
            kind = (info.st_mode & 0111) ? 'x' : 'f';
            value = fileHash(entry.path(), info);
        }
        require(entries.emplace(name, kind + name + '\0' + value + '\0').second);
    }
    Digest digest;
    for (auto &[name, row] : entries)
        digest.add(row.data(), row.size());
    return digest.finish();
}
NSURL *url(const fs::path &path) {
    return [NSURL fileURLWithFileSystemRepresentation:path.c_str() isDirectory:YES relativeToURL:nil];
}
void verifySignature(const fs::path &path) {
    SecStaticCodeRef code = nullptr;
    require(SecStaticCodeCreateWithPath((__bridge CFURLRef)url(path), kSecCSDefaultFlags, &code) == errSecSuccess && code);
    const SecCSFlags flags = kSecCSCheckAllArchitectures | kSecCSCheckNestedCode | kSecCSStrictValidate | kSecCSNoNetworkAccess;
    auto status = SecStaticCodeCheckValidity(code, flags, nullptr);
    CFRelease(code);
    require(status == errSecSuccess, "程序签名验证失败。请重新核对安装包。");
}
// Only inspect a bundle after its complete fingerprint and signature have
// matched. The previous image may require a newer OS than the new client.
NSOperatingSystemVersion minimumSystem(const fs::path &app) {
    auto plist = url(app / "Contents/Info.plist");
    NSDictionary *info = [NSDictionary dictionaryWithContentsOfURL:plist error:nil];
    NSString *text = info[@"LSMinimumSystemVersion"];
    require([text isKindOfClass:NSString.class] && !info[@"LSMinimumSystemVersionByArchitecture"]);
    NSArray<NSString *> *parts = [text componentsSeparatedByString:@"."];
    require(parts.count == 2 || parts.count == 3);
    NSCharacterSet *other = [[NSCharacterSet characterSetWithCharactersInString:@"0123456789"] invertedSet];
    for (NSString *part in parts)
        require(part.length && part.length <= 4 && [part rangeOfCharacterFromSet:other].location == NSNotFound);
    require(parts.firstObject.integerValue >= 11);
    return {parts[0].integerValue, parts[1].integerValue, parts.count == 3 ? parts[2].integerValue : 0};
}
static bool runnable(NSOperatingSystemVersion system, NSOperatingSystemVersion minimum) {
    auto version = [](NSOperatingSystemVersion v) {
        return std::array<NSInteger, 3>{v.majorVersion, v.minorVersion, v.patchVersion};
    };
    return version(system) >= version(minimum);
}
void ensureRunnable(const fs::path &app, NSOperatingSystemVersion system) {
    require(runnable(system, minimumSystem(app)), "目标程序需要更高版本的 macOS。已保留当前程序。");
}
struct Image {
    Version version = Version::absent;
    struct stat identity{};
    bool operator==(const Image &other) const {
        return version == other.version && same(identity, other.identity);
    }
};
Image inspect(const fs::path &path) {
    struct stat before{};
    if (lstat(path.c_str(), &before) < 0) {
        require(errno == ENOENT);
        return {};
    }
    require(S_ISDIR(before.st_mode));
    auto hash = fingerprint(path, before);
    require(hash == currentDigest || hash == previousDigest);
    verifySignature(path);
    require(same(before, metadata(path)));
    return {hash == currentDigest ? Version::current : Version::previous, before};
}
struct Plan {
    Image live, rollback;
    Action action;
    bool operator==(const Plan &) const = default;
};
Plan review(const fs::path &folder) {
    Image live = inspect(folder / appName);
    Image rollback = inspect(folder / backupName);
    if (live.version == Version::previous && rollback.version != Version::previous)
        return {live, rollback, Action::upgrade};
    require(live.version == Version::current && rollback.version == Version::previous,
            "没有可切换的程序备份。首次安装请将预览应用拖入应用程序文件夹。");
    return {live, rollback, Action::rollback};
}
// The menu-bar app can be hidden. Check the five known local binaries as
// well, including a worker that has not yet exited. No process is signalled.
void ensureIdle(const fs::path &image) {
    for (auto name : {"AnkiDesk", "AnkiDeskQt", "AnkiDeskHost", "AnkiDeskViewer", "AnkiDeskTransfer"}) {
        auto file = image / "Contents/MacOS" / name;
        pid_t holders[16]{};
        int bytes = proc_listpidspath(PROC_UID_ONLY, getuid(), file.c_str(), PROC_LISTPIDSPATH_EXCLUDE_EVTONLY,
                                      holders, sizeof(holders));
        require(bytes == 0, "程序或工作进程仍在使用。请先从菜单栏退出预览版，稍后重试。");
    }
}
struct Directory {
    const fs::path path;
    Descriptor fd;
    struct stat identity{};
    explicit Directory(const fs::path &folder) : path(folder), fd(open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)) {
        require(path.is_absolute() && path == fs::canonical(path) && fstat(fd.value, &identity) == 0 &&
                flock(fd.value, LOCK_EX | LOCK_NB) == 0, "应用目录不安全或正在更新，请稍后重试。");
    }
    void check() const {
        require(same(identity, metadata(path)), "程序目录已改变，请重新确认。");
    }
    void exchange(const Image &a, const Image &b) const {
        check();
        require(same(a.identity, metadata(path / appName)) && same(b.identity, metadata(path / backupName)) &&
                renameatx_np(fd.value, appName, fd.value, backupName, RENAME_SWAP) == 0,
                "无法原子切换程序目录。请保留原件和备份并检查文件系统与写入权限。");
    }
};
// No remove-then-rename fallback. A stop before the atomic exchange leaves
// the old app live. After the exchange both complete images still exist.
void apply(const fs::path &source, const Directory &folder, const Plan &approved, auto ensureStopped, auto afterSwap,
           NSOperatingSystemVersion system = NSProcessInfo.processInfo.operatingSystemVersion) {
    folder.check();
    require(inspect(source).version == Version::current);
    require(review(folder.path) == approved, "确认后程序发生变化，已取消。请重新检查。");
    ensureRunnable(approved.action == Action::upgrade ? source : folder.path / backupName, system);
    ensureStopped();
    ensureIdle(folder.path / appName);
    Image next = approved.rollback;
    if (next.version == Version::absent) {
        require(approved.action == Action::upgrade);
        auto pending = folder.path / backupName;
        // The copy API refuses an existing destination, including a symlink.
        require([NSFileManager.defaultManager copyItemAtURL:url(source) toURL:url(pending) error:nullptr],
                "暂存失败。原程序未替换，请检查权限、剩余空间或备份目录。");
        next = inspect(pending);
        require(next.version == Version::current);
    }
    require(inspect(folder.path / appName) == approved.live && inspect(folder.path / backupName) == next);
    ensureStopped();
    ensureIdle(folder.path / appName);
    ensureIdle(folder.path / backupName);
    ensureRunnable(folder.path / backupName, system);
    folder.exchange(approved.live, next);
    try {
        afterSwap();
        require(inspect(folder.path / appName) == next && inspect(folder.path / backupName) == approved.live);
    } catch (...) {
        require(inspect(folder.path / backupName) == approved.live, "无法确认备份，请保留两个程序目录并人工核对。");
        folder.exchange(next, approved.live);
        require(inspect(folder.path / appName) == approved.live);
        throw std::runtime_error("切换后复核失败，原程序已恢复。");
    }
}
} // namespace offline

#ifndef AD_TEST_OFFLINE_INSTALLER
namespace offline {
void stopped() {
    require(![NSRunningApplication runningApplicationsWithBundleIdentifier:@"io.github.ankidesk.native.preview"].count,
            "请先从菜单栏完整退出 AnkiDesk 预览版，再进行切换。");
}
fs::path installedFolder() {
    auto home = fs::path(NSHomeDirectory().fileSystemRepresentation);
    fs::path chosen;
    for (const auto &folder : {home / "Applications", fs::path("/Applications")}) {
        struct stat info{};
        if (lstat((folder / appName).c_str(), &info) < 0) {
            require(errno == ENOENT, "无法检查应用程序文件夹。请检查访问权限。");
            continue;
        }
        require(chosen.empty(), "存在两份预览程序。请先确认并只保留需要切换的一份。");
        chosen = folder;
    }
    require(!chosen.empty(), "未发现已安装的预览版。首次安装请将预览应用拖到应用程序文件夹。");
    return chosen;
}
bool alert(NSString *title, NSString *details, NSString *action = nil) {
    auto alert = [NSAlert new];
    alert.messageText = title;
    alert.informativeText = details;
    auto first = [alert addButtonWithTitle:action ? @"取消" : @"好"];
    first.keyEquivalent = @"\r";
    if (action)
        [alert addButtonWithTitle:action];
    return [alert runModal] == NSAlertSecondButtonReturn;
}
void interact(const fs::path &source) {
    require(getuid() != 0 && geteuid() == getuid(), "仅支持以当前用户身份更新，请勿提权运行。");
    struct statfs volume{};
    require(statfs(source.c_str(), &volume) == 0 && (volume.f_flags & MNT_RDONLY),
            "请从原始只读 DMG 运行本工具。");
    require(inspect(source).version == Version::current);
    stopped();
    Directory folder(installedFolder());
    auto plan = review(folder.path);
    bool upgrade = plan.action == Action::upgrade;
    const auto system = NSProcessInfo.processInfo.operatingSystemVersion;
    ensureRunnable(upgrade ? source : folder.path / backupName, system);
    const bool canReturn = runnable(system, minimumSystem(folder.path / appName));
    NSString *message = [NSString stringWithFormat:
        @"%@\n\n将切换以上预览程序，不更改账号或文件，也不会自动启动。另一份程序将保留在同目录的 %s。%@",
        url(folder.path / appName).path, backupName,
        canReturn ? @"再次运行此磁盘映像中的工具可以切回。" : @"备份需要更高版本的 macOS，当前系统无法切回。"];

    NSString *title = [NSString stringWithFormat:@"%@ AnkiDesk 预览版 %s？", upgrade ? @"升级到" : @"还原到",
                                                 upgrade ? newVersion : oldVersion];
    if (!alert(title,
               message, upgrade ? @"确认升级" : @"确认还原"))
        return;
    apply(source, folder, plan, stopped, [] {});
    alert(upgrade ? @"升级已完成" : @"已还原上一版", @"程序签名和文件已复核。请从应用程序文件夹打开预览版。");
}
} // namespace offline
int main(int argc, char **argv) {
    @autoreleasepool {
        bool check = argc == 2 && std::string_view(argv[1]) == "--verify-payload";
        if (!check && argc != 1)
            return 64;
        if (!check) {
            [NSApplication sharedApplication];
            [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
            [NSApp activate];
        }
        try {
            auto dir = NSBundle.mainBundle.bundleURL.URLByDeletingLastPathComponent;
            offline::fs::path app = offline::fs::path(dir.fileSystemRepresentation) / offline::appName;
            if (check)
                return offline::inspect(app).version == offline::Version::current ? 0 : 1;
            offline::interact(app);
            return 0;
        } catch (const std::exception &e) {
            if (!check)
                offline::alert(@"未完成程序切换", [NSString stringWithUTF8String:e.what()] ?: @"请检查安装目录和访问权限。");
            return 1;
        }
    }
}
#endif
