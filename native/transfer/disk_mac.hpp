#pragma once
// Descriptor-relative access beneath local user selections only. Paths and
// resumable receipts are private to the worker; they never go to signaling.
#include "batch.hpp"
#include "source_objects.hpp"
#include "inbox_directory.hpp"
#include "storage_space.hpp"
#include <CoreFoundation/CoreFoundation.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <map>
#include <memory>
#include <utility>
#include <cstdio>
namespace ad::transfer {
inline std::string utf8(std::u16string_view value) {
    auto s =
        CFStringCreateWithCharacters(nullptr, reinterpret_cast<const UniChar *>(value.data()), value.size());
    require(s);
    std::string bytes(value.size() * 4 + 1, 0);
    bool ok = CFStringGetCString(s, bytes.data(), bytes.size(), kCFStringEncodingUTF8);
    CFRelease(s);
    require(ok);
    bytes.resize(strlen(bytes.c_str()));
    return bytes;
}
inline std::u16string utf16(const std::string &value) {
    auto s = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8 *>(value.data()), value.size(),
                                     kCFStringEncodingUTF8, false);
    require(s);
    std::u16string text(CFStringGetLength(s), 0);
    CFStringGetCharacters(s, CFRangeMake(0, text.size()), reinterpret_cast<UniChar *>(text.data()));
    CFRelease(s);
    return text;
}
class Fd {
    int fd = -1;

  public:
    Fd() = default;
    explicit Fd(int n) : fd(n) { require(fd >= 0); }
    Fd(const Fd &) = delete;
    Fd(Fd &&other) noexcept : fd(std::exchange(other.fd, -1)) {}
    Fd &operator=(Fd &&other) noexcept {
        std::swap(fd, other.fd);
        return *this;
    }
    ~Fd() {
        if (fd >= 0)
            ::close(fd);
    }
    int get() const { return fd; }
    struct stat status() const {
        struct stat st{};
        require(!fstat(fd, &st));
        return st;
    }
    Fd child(const std::string &name, int flags) const {
        require(!name.empty() && name != "." && name != ".." && name.find('/') == name.npos &&
                name.find('\0') == name.npos);
        return Fd(openat(fd, name.c_str(), flags | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600));
    }
    static Fd directory(const std::string &full) {
        require(full.starts_with('/') && full.find('\0') == full.npos);
        // Confirm a canonical parent, then descend from / with no-follow at
        // every step. The final selection itself must not be a symlink.
        char path[PATH_MAX];
        require(realpath(full.c_str(), path));
        struct stat original{};
        require(!lstat(full.c_str(), &original) && S_ISDIR(original.st_mode));
        Fd dir(::open("/", O_DIRECTORY | O_RDONLY | O_CLOEXEC));
        std::string canonical(path);
        for (size_t i = 1; i < canonical.size();) {
            auto j = canonical.find('/', i);
            dir = dir.child(canonical.substr(i, j - i), O_RDONLY | O_DIRECTORY);
            if (j == canonical.npos)
                break;
            i = j + 1;
        }
        auto actual = dir.status();
        require(original.st_dev == actual.st_dev && original.st_ino == actual.st_ino);
        return dir;
    }
    void writeAll(View data) {
        while (!data.empty()) {
            auto n = ::write(fd, data.data(), data.size());
            if (n < 0 && errno == EINTR)
                continue;
            require(n > 0);
            data = data.subspan(n);
        }
    }
    Sha256 hash(uint64_t bytes) {
        Sha256 h;
        std::array<unsigned char, 131072> chunk{};
        uint64_t pos = 0;
        while (pos < bytes) {
            auto n = pread(fd, chunk.data(), std::min<uint64_t>(bytes - pos, chunk.size()), pos);
            if (n < 0 && errno == EINTR)
                continue;
            require(n > 0);
            h.add(View(chunk).first(n));
            pos += n;
        }
        return h;
    }
};
class DiskSource : public Source {
    struct Record {
        std::string name;
        dev_t dev;
        ino_t ino;
        timespec modified;
    };
    Fd parent, file;
    std::vector<Record> records;
    size_t current = 0;
    void visit(Fd &directory, const std::string &name, int prev, unsigned depth) {
        require(depth <= 64 && records.size() < 100000);
        struct stat st{};
        require(!fstatat(directory.get(), name.c_str(), &st, AT_SYMLINK_NOFOLLOW));
        bool folder = S_ISDIR(st.st_mode);
        require(folder || (S_ISREG(st.st_mode) && st.st_size >= 0));
        auto m = st.st_mtimespec;
        int index = static_cast<int>(records.size());
        manifest.add({prev, utf16(name), folder, folder ? 0 : uint64_t(st.st_size),
                      uint64_t(m.tv_sec) * 1000 + uint64_t(m.tv_nsec / 1000000)});
        objects.add(st.st_dev, st.st_ino, st.st_birthtimespec.tv_sec, st.st_birthtimespec.tv_nsec,
                    m.tv_sec, m.tv_nsec);
        records.push_back({name, st.st_dev, st.st_ino, m});
        if (!folder)
            return;
        auto dir = directory.child(name, O_DIRECTORY | O_RDONLY);
        auto opened = dir.status();
        require(opened.st_dev == st.st_dev && opened.st_ino == st.st_ino);
        int fd = dup(dir.get());
        require(fd >= 0);
        auto stream = fdopendir(fd);
        if (!stream) {
            ::close(fd);
            throw Interrupted("read folder");
        }
        std::unique_ptr<DIR, decltype(&closedir)> owner(stream, closedir);
        std::vector<std::string> names;
        for (;;) {
            errno = 0;
            auto p = readdir(stream);
            if (!p) {
                require(!errno);
                break;
            }
            std::string next = p->d_name;
            if (next != "." && next != "..") {
                require(names.size() + records.size() < 100000);
                names.push_back(std::move(next));
            }
        }
        std::sort(names.begin(), names.end());
        for (const auto &entry : names)
            visit(dir, entry, index, depth + 1);
    }
    void check(size_t i, const Fd &fd) {
        auto &item = manifest.entries.at(i);
        auto &r = records.at(i);
        auto st = fd.status();
        require(st.st_dev == r.dev && st.st_ino == r.ino &&
                (item.directory ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode)));
        require(st.st_mtimespec.tv_sec == r.modified.tv_sec &&
                st.st_mtimespec.tv_nsec == r.modified.tv_nsec &&
                (item.directory || uint64_t(st.st_size) == item.size));
    }

  public:
    Manifest manifest;
    SourceObjects objects;
    explicit DiskSource(const std::string &path) {
        auto end = path.rfind('/');
        require(end != path.npos && end + 1 < path.size() && path.find('\0') == path.npos);
        parent = Fd::directory(path.substr(0, std::max<size_t>(1, end)));
        visit(parent, path.substr(end + 1), -1, 1);
    }
    void open(size_t i, const Entry &entry) override {
        require(!entry.directory);
        std::vector<size_t> chain;
        for (int n = entry.parent; n >= 0; n = manifest.entries.at(n).parent)
            chain.push_back(n);
        Fd directory(dup(parent.get()));
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            directory = directory.child(records.at(*it).name, O_RDONLY | O_DIRECTORY);
            check(*it, directory);
        }
        auto next = directory.child(records.at(i).name, O_RDONLY);
        check(i, next);
        current = i;
        file = std::move(next);
    }
    void read(std::span<unsigned char> data) override {
        while (!data.empty()) {
            auto n = ::read(file.get(), data.data(), data.size());
            if (n < 0 && errno == EINTR)
                continue;
            require(n > 0);
            data = data.subspan(n);
        }
    }
    void verify() override {
        auto completed = std::move(file);
        check(current, completed);
    }
};
class DiskSink : public Sink {
    Fd root, stage, file, journal;
    Receipts receipts;
    bool batchMode = false;
    uint32_t collision = 0;
    std::string batch, partial;
    struct Node {
        int parent;
        std::string name;
        dev_t dev;
        ino_t ino;
    };
    std::vector<Node> directories;
    Entry active{};
    uint64_t bytes = 0;
    Fd parent(int index) {
        std::vector<int> chain;
        for (int i = index; i >= 0; i = directories.at(i).parent)
            chain.push_back(i);
        Fd fd(dup(root.get()));
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            auto &n = directories.at(*it);
            fd = fd.child(n.name, O_RDONLY | O_DIRECTORY);
            auto st = fd.status();
            require(st.st_dev == n.dev && st.st_ino == n.ino);
        }
        return fd;
    }
    template <class Fn> std::string unique(const Entry &e, Fn create) {
        for (collision = 0; collision <= 100000; collision++) {
            auto out = utf8(publishedName(e, collision));
            if (create(out.c_str()) == 0)
                return out;
            if (errno != EEXIST)
                throw Interrupted("destination unavailable");
        }
        throw Interrupted("name conflicts");
    }
    void record(size_t index, ino_t node, const Digest &digest) {
        if (!batchMode)
            return;
        auto bytes = receipts.encode(index, {collision, uint64_t(node), digest});
        journal.writeAll(bytes);
        require(fsync(journal.get()) == 0);
    }
    uint64_t restore(const Manifest &m, Checkpoint &cp) {
        journal = stage.child("receipt-v1", O_RDWR | O_CREAT | O_APPEND);
        auto st = journal.status();
        require(S_ISREG(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 077) && st.st_nlink == 1 &&
                st.st_size >= 0 && uint64_t(st.st_size) <= m.entries.size() * Receipts::recordSize &&
                st.st_size % Receipts::recordSize == 0);
        cp.index = size_t(st.st_size) / Receipts::recordSize;
        uint64_t done = 0;
        for (size_t i = 0; i < cp.index; i++) {
            std::array<uint8_t, Receipts::recordSize> bytes{};
            require(pread(journal.get(), bytes.data(), bytes.size(), off_t(i * bytes.size())) ==
                    ssize_t(bytes.size()));
            auto r = receipts.decode(i, bytes);
            auto &e = m.entries[i];
            auto fd = parent(e.parent);
            auto name = utf8(publishedName(e, r.ordinal));
            auto existing = fd.child(name, O_RDONLY | (e.directory ? O_DIRECTORY : 0));
            auto meta = existing.status();
            require(meta.st_ino == r.inode && meta.st_dev == root.status().st_dev && meta.st_uid == getuid());
            if (e.directory) {
                require(S_ISDIR(meta.st_mode));
                directories.push_back({e.parent, name, meta.st_dev, meta.st_ino});
            } else {
                require(S_ISREG(meta.st_mode) && meta.st_nlink == 1 && uint64_t(meta.st_size) == e.size &&
                        existing.hash(e.size).value() == r.hash);
                done += e.size;
                directories.push_back({-1, "", 0, 0});
            }
        }
        return done;
    }
    void checkStage() {
        auto st = stage.status();
        require(st.st_uid == getuid() && (st.st_mode & 077) == 0 && S_ISDIR(st.st_mode));
    }
    uint64_t freeBytes() {
        struct statvfs st{};
        require(!fstatvfs(root.get(), &st));
        return uint64_t(st.f_bavail) * st.f_frsize;
    }

  public:
    // Checkpoint keys are local hashes over peer, job and manifest; no remote
    // component ever selects the staging directory or an existing final file.
    DiskSink(const std::string &path, std::string_view local, std::string_view peer, const Approval &a,
             const BatchKey &master)
        : root(Fd::directory(path)) {
        Sha256 k;
        for (auto &s : {std::string(local), std::string(peer), utf8(a.id), a.hash})
            k.add({reinterpret_cast<const uint8_t *>(s.data()), s.size()});
        batch = ".ankidesk-" + hex(k.value());
        auto st = root.status();
        receipts.bind(master, batch, st.st_dev, st.st_ino);
    }
    bool hasPartial() const {
        struct stat st{};
        if (fstatat(root.get(), batch.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
            require(errno == ENOENT);
            return false;
        }
        require(S_ISDIR(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 077));
        auto dir = root.child(batch, O_RDONLY | O_DIRECTORY);
        for (auto name : {"receipt-v1", "0.part"}) {
            if (!fstatat(dir.get(), name, &st, AT_SYMLINK_NOFOLLOW)) {
                require(S_ISREG(st.st_mode) && st.st_uid == getuid() && st.st_nlink == 1 &&
                        !(st.st_mode & 077));
                if (st.st_size > 0)
                    return true;
            } else
                require(errno == ENOENT);
        }
        return false;
    }
    void requireEmptyInbox() const {
        int fd = openat(root.get(), ".", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
        require(fd >= 0);
        auto stream = fdopendir(fd);
        if (!stream) {
            ::close(fd);
            throw Interrupted("read inbox");
        }
        std::unique_ptr<DIR, decltype(&closedir)> owner(stream, closedir);
        for (;;) {
            errno = 0;
            auto e = readdir(stream);
            if (!e) {
                require(!errno);
                return;
            }
            std::string_view name(e->d_name);
            require(name == "." || name == "..");
        }
    }
    std::string folderIdentity() const {
        char path[PATH_MAX]{};
        require(!fcntl(root.get(), F_GETPATH, path) && inboxLocation(path));
        auto st = root.status();
        require(S_ISDIR(st.st_mode) && st.st_uid == getuid() && !(st.st_mode & 0022) && st.st_ino &&
                st.st_birthtimespec.tv_sec > 0);
        return std::to_string(uint64_t(st.st_dev)) + ":" + std::to_string(uint64_t(st.st_ino)) + ":" +
               std::to_string(st.st_birthtimespec.tv_sec) + ":" + std::to_string(st.st_birthtimespec.tv_nsec);
    }
    Checkpoint prepare(const Manifest &m) override {
        require(!m.entries.empty());
        if (mkdirat(root.get(), batch.c_str(), 0700) != 0)
            require(errno == EEXIST);
        stage = root.child(batch, O_RDONLY | O_DIRECTORY);
        checkStage();
        Checkpoint cp;
        batchMode = m.entries.size() > 1 || m.entries.front().directory;
        uint64_t done = batchMode ? restore(m, cp) : 0;
        if (cp.index < m.entries.size() && !m.entries[cp.index].directory) {
            auto partName = std::to_string(cp.index) + ".part";
            struct stat st{};
            if (!fstatat(stage.get(), partName.c_str(), &st, AT_SYMLINK_NOFOLLOW)) {
                auto part = stage.child(partName, O_RDONLY);
                auto opened = part.status();
                require(S_ISREG(opened.st_mode) && opened.st_uid == getuid() && opened.st_nlink == 1 &&
                        uint64_t(opened.st_size) <= m.entries[cp.index].size);
                cp.offset = opened.st_size;
                cp.prefix = part.hash(cp.offset);
            } else
                require(errno == ENOENT);
        }
        requireStorageSpace(freeBytes(), m.total - done - cp.offset);
        return cp;
    }
    void directory(size_t index, const Entry &e) override {
        require(index == directories.size());
        auto fd = parent(e.parent);
        auto name = unique(e, [&](const char *s) { return mkdirat(fd.get(), s, 0700); });
        auto opened = fd.child(name, O_RDONLY | O_DIRECTORY);
        auto st = opened.status();
        record(index, st.st_ino, {});
        directories.push_back({e.parent, name, st.st_dev, st.st_ino});
    }
    void open(size_t index, const Entry &e, uint64_t offset) override {
        require(index == directories.size());
        active = e;
        partial = std::to_string(index) + ".part";
        file = stage.child(partial, O_RDWR | O_CREAT);
        auto st = file.status();
        require(S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_uid == getuid() && !(st.st_mode & 077));
        if (!offset)
            require(!ftruncate(file.get(), 0));
        else
            require(uint64_t(st.st_size) == offset);
        require(lseek(file.get(), 0, SEEK_END) == off_t(offset));
        bytes = offset;
    }
    void write(View data) override {
        if (bytes / (4 * 1024 * 1024) != (bytes + data.size()) / (4 * 1024 * 1024))
            requireStorageSpace(freeBytes(), data.size());
        file.writeAll(data);
        bytes += data.size();
    }
    void publish(const Digest &expected) override {
        require(bytes == active.size && !fsync(file.get()) && file.hash(bytes).value() == expected);
        auto fd = parent(active.parent);
        auto st = file.status();
        struct stat path{};
        require(!fstatat(stage.get(), partial.c_str(), &path, AT_SYMLINK_NOFOLLOW) &&
                st.st_ino == path.st_ino && st.st_dev == path.st_dev && st.st_nlink == 1 &&
                uint64_t(st.st_size) == bytes);
        unique(active, [&](const char *s) {
            return renameatx_np(stage.get(), partial.c_str(), fd.get(), s, RENAME_EXCL);
        });
        record(directories.size(), st.st_ino, expected);
        file = Fd{};
        directories.push_back({-1, "", 0, 0});
    }
    void complete() {
        if (batchMode) {
            journal = Fd{};
            require(!unlinkat(stage.get(), "receipt-v1", 0));
        }
        require(!unlinkat(root.get(), batch.c_str(), AT_REMOVEDIR));
    }
};
} // namespace ad::transfer
