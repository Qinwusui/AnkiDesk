#pragma once
#include "batch.hpp"
#include "source_objects.hpp"
#include "inbox_directory.hpp"
#include "storage_space.hpp"
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <aclapi.h>
#include <filesystem>
#include <utility>
#include <memory>
namespace ad::transfer {
namespace fs = std::filesystem;
inline std::u16string utf16(std::string_view s) {
    require(!s.empty() && s.size() < 65536 && s.find('\0') == s.npos);
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    require(count > 0);
    std::u16string value(count, 0);
    require(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()),
                                (wchar_t *)value.data(), count) == count);
    return value;
}
inline std::string utf8(std::u16string_view s) {
    require(!s.empty() && s.size() < 65536 && s.find(u'\0') == s.npos);
    int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, (const wchar_t *)s.data(), int(s.size()),
                                    nullptr, 0, nullptr, nullptr);
    require(count > 0);
    std::string value(count, 0);
    require(WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, (const wchar_t *)s.data(), int(s.size()),
                                value.data(), count, nullptr, nullptr) == count);
    return value;
}
inline fs::path drivePath(const std::string &s) {
    auto text = utf16(s);
    require(text.size() > 2 &&
            ((text[0] >= u'A' && text[0] <= u'Z') || (text[0] >= u'a' && text[0] <= u'z')) &&
            text[1] == u':' && (text[2] == u'/' || text[2] == u'\\') && text.find(u':', 2) == text.npos);
    auto path = fs::path(text).make_preferred();
    require(path.is_absolute() && GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED);
    for (const auto &part : path.relative_path())
        require(part != L"." && part != L"..");
    return path;
}
struct WinFile {
    HANDLE h = INVALID_HANDLE_VALUE;
    WinFile() = default;
    WinFile(const WinFile &) = delete;
    WinFile(WinFile &&other) noexcept : h(std::exchange(other.h, INVALID_HANDLE_VALUE)) {}
    WinFile &operator=(WinFile &&other) noexcept {
        std::swap(h, other.h);
        return *this;
    }
    ~WinFile() {
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
    WinFile(const fs::path &path, bool folder, bool write = false, DWORD create = OPEN_EXISTING,
            DWORD access = 0) {
        h = CreateFileW(
            path.c_str(),
            (folder ? FILE_READ_ATTRIBUTES : GENERIC_READ) | access | (write ? (GENERIC_WRITE | DELETE) : 0),
            FILE_SHARE_READ, nullptr, create,
            FILE_FLAG_OPEN_REPARSE_POINT | (folder ? FILE_FLAG_BACKUP_SEMANTICS : FILE_ATTRIBUTE_NORMAL),
            nullptr);
        require(h != INVALID_HANDLE_VALUE);
        try {
            auto st = info();
            require(GetFileType(h) == FILE_TYPE_DISK &&
                    !(st.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                    bool(st.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == folder &&
                    (!write || st.nNumberOfLinks == 1));
        } catch (...) {
            CloseHandle(h);
            h = INVALID_HANDLE_VALUE;
            throw;
        }
    }
    BY_HANDLE_FILE_INFORMATION info() const {
        BY_HANDLE_FILE_INFORMATION st{};
        require(GetFileInformationByHandle(h, &st));
        return st;
    }
    static uint64_t pair(DWORD a, DWORD b) { return (uint64_t(a) << 32) | b; }
    uint64_t size() const {
        auto st = info();
        return pair(st.nFileSizeHigh, st.nFileSizeLow);
    }
    uint64_t modified() const {
        auto st = info();
        return pair(st.ftLastWriteTime.dwHighDateTime, st.ftLastWriteTime.dwLowDateTime);
    }
    uint64_t inode() const {
        auto st = info();
        return pair(st.nFileIndexHigh, st.nFileIndexLow);
    }
    void read(std::span<unsigned char> bytes) {
        DWORD n = 0;
        require(ReadFile(h, bytes.data(), DWORD(bytes.size()), &n, nullptr) && n == bytes.size());
    }
    Sha256 hash() {
        LARGE_INTEGER zero{};
        require(SetFilePointerEx(h, zero, nullptr, FILE_BEGIN));
        Sha256 result;
        std::array<unsigned char, 131072> data{};
        for (uint64_t left = size(); left;) {
            auto chunk = std::span(data).first(std::min<uint64_t>(data.size(), left));
            read(chunk);
            result.add(chunk);
            left -= chunk.size();
        }
        return result;
    }
};
// Hold each component without FILE_SHARE_DELETE while resolving a child. Never
// traverse junctions, network shares, symlinks, device names or data streams.
inline std::vector<WinFile> pin(const fs::path &path) {
    std::vector<WinFile> chain;
    auto prefix = path.root_path();
    for (const auto &name : path.relative_path())
        if (!name.empty()) {
            prefix /= name;
            chain.emplace_back(prefix, true);
        }
    return chain;
}
class DiskSource : public Source {
    struct Record {
        fs::path path;
        uint64_t volume, id, born, modified;
    };
    std::vector<Record> items;
    WinFile current;
    size_t index = 0;
    void visit(const fs::path &path, int parent, unsigned depth) {
        require(depth <= 64 && items.size() < 100000);
        auto locks = pin(path.parent_path());
        auto attributes = GetFileAttributesW(path.c_str());
        require(attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT));
        bool dir = attributes & FILE_ATTRIBUTE_DIRECTORY;
        WinFile file(path, dir);
        int i = int(items.size());
        const auto st = file.info();
        const auto id = WinFile::pair(st.nFileIndexHigh, st.nFileIndexLow);
        const auto born = WinFile::pair(st.ftCreationTime.dwHighDateTime, st.ftCreationTime.dwLowDateTime);
        const auto date = WinFile::pair(st.ftLastWriteTime.dwHighDateTime, st.ftLastWriteTime.dwLowDateTime);
        manifest.add({parent, path.filename().u16string(), dir, dir ? 0 : file.size(),
                      date / 10000 - 11644473600000ULL});
        objects.add(st.dwVolumeSerialNumber, id, born, 0, date, 0);
        items.push_back({path, st.dwVolumeSerialNumber, id, born, date});
        if (dir) {
            std::vector<fs::path> names;
            for (auto &entry : fs::directory_iterator(path)) {
                require(names.size() + items.size() < 100000);
                names.push_back(entry.path());
            }
            std::sort(names.begin(), names.end());
            for (auto &child : names)
                visit(child, i, depth + 1);
        }
    }
    void check(size_t i, const WinFile &file) const {
        const auto &r = items.at(i);
        const auto &entry = manifest.entries.at(i);
        const auto st = file.info();
        require(st.dwVolumeSerialNumber == r.volume && WinFile::pair(st.nFileIndexHigh, st.nFileIndexLow) == r.id &&
                WinFile::pair(st.ftCreationTime.dwHighDateTime, st.ftCreationTime.dwLowDateTime) == r.born &&
                WinFile::pair(st.ftLastWriteTime.dwHighDateTime, st.ftLastWriteTime.dwLowDateTime) == r.modified &&
                (entry.directory || WinFile::pair(st.nFileSizeHigh, st.nFileSizeLow) == entry.size));
    }

  public:
    Manifest manifest;
    SourceObjects objects;
    explicit DiskSource(const std::string &path) { visit(drivePath(path), -1, 1); }
    void open(size_t i, const Entry &) override {
        const auto &entry = manifest.entries.at(i);
        require(!entry.directory);
        const auto &path = items.at(i).path;
        auto locks = pin(path.parent_path());
        // Walk the selected ancestors, not just the last path component. An
        // existing file moved under a replacement directory must not pass.
        size_t end = locks.size();
        for (int parent = entry.parent; parent >= 0; parent = manifest.entries.at(parent).parent) {
            require(end > 0);
            check(size_t(parent), locks[--end]);
        }
        // Keep a failed open local. Otherwise FILE_SHARE_READ would continue
        // to block deletion of a rejected replacement until worker shutdown.
        WinFile next(path, false);
        check(i, next);
        index = i;
        current = std::move(next);
    }
    void read(std::span<unsigned char> data) override { current.read(data); }
    void verify() override {
        WinFile completed = std::move(current);
        check(index, completed);
    }
};
class DiskSink : public Sink {
    fs::path root, stage;
    std::vector<WinFile> rootLocks;
    WinFile stageLock, file, journal;
    Receipts receipts;
    bool batchMode = false;
    uint32_t collision = 0;
    struct Dir {
        fs::path path;
        uint64_t id;
    };
    std::vector<Dir> folders;
    Entry current{};
    uint64_t bytes = 0;
    fs::path parent(int i) const { return i < 0 ? root : folders.at(i).path; }
    uint64_t space() {
        ULARGE_INTEGER free{};
        require(GetDiskFreeSpaceExW(root.c_str(), &free, nullptr, nullptr));
        return free.QuadPart;
    }
    template <class Fn> fs::path publishName(const Entry &e, Fn create) {
        auto base = parent(e.parent);
        auto locks = pin(base);
        if (e.parent >= 0)
            require(!locks.empty() && locks.back().inode() == folders.at(e.parent).id);
        for (collision = 0; collision <= 100000; collision++) {
            auto path = base / fs::path(publishedName(e, collision));
            if (create(path))
                return path;
            auto error = GetLastError();
            require(error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS);
        }
        throw Interrupted("name conflicts");
    }

    void record(size_t index, uint64_t node, const Digest &digest) {
        if (!batchMode)
            return;
        auto bytes = receipts.encode(index, {collision, node, digest});
        DWORD n = 0;
        require(WriteFile(journal.h, bytes.data(), DWORD(bytes.size()), &n, nullptr) && n == bytes.size() &&
                FlushFileBuffers(journal.h));
    }
    uint64_t restore(const Manifest &m, Checkpoint &cp) {
        journal = WinFile(stage / L"receipt-v1", false, true, OPEN_ALWAYS);
        auto length = journal.size();
        require(length <= m.entries.size() * Receipts::recordSize && length % Receipts::recordSize == 0);
        cp.index = size_t(length / Receipts::recordSize);
        uint64_t done = 0;
        for (size_t i = 0; i < cp.index; i++) {
            std::array<uint8_t, Receipts::recordSize> bytes{};
            journal.read(bytes);
            auto r = receipts.decode(i, bytes);
            auto &e = m.entries.at(i);
            auto base = parent(e.parent);
            auto locks = pin(base);
            if (e.parent >= 0)
                require(!locks.empty() && locks.back().inode() == folders.at(e.parent).id);
            auto path = base / fs::path(publishedName(e, r.ordinal));
            WinFile existing(path, e.directory);
            require(existing.inode() == r.inode);
            if (e.directory)
                folders.push_back({path, r.inode});
            else {
                require(existing.info().nNumberOfLinks == 1 && existing.size() == e.size &&
                        existing.hash().value() == r.hash);
                done += e.size;
                folders.push_back({{}, 0});
            }
        }
        return done;
    }

  public:
    DiskSink(const std::string &path, std::string_view local, std::string_view peer, const Approval &a,
             const BatchKey &master)
        : root(drivePath(path)), rootLocks(pin(root)) {
        Sha256 hash;
        for (auto &s : {std::string(local), std::string(peer), utf8(a.id), a.hash})
            hash.add({reinterpret_cast<const uint8_t *>(s.data()), s.size()});
        auto name = ".ankidesk-" + hex(hash.value());
        stage = root / name;
        WinFile dir(root, true);
        receipts.bind(master, name, dir.info().dwVolumeSerialNumber, dir.inode());
    }
    bool hasPartial() const {
        if (GetFileAttributesW(stage.c_str()) == INVALID_FILE_ATTRIBUTES) {
            require(GetLastError() == ERROR_FILE_NOT_FOUND);
            return false;
        }
        WinFile dir(stage, true);
        for (auto name : {L"receipt-v1", L"0.part"}) {
            auto path = stage / name;
            if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
                require(GetLastError() == ERROR_FILE_NOT_FOUND);
                continue;
            }
            WinFile part(path, false);
            require(part.info().nNumberOfLinks == 1);
            if (part.size())
                return true;
        }
        return false;
    }
    void requireEmptyInbox() const { require(fs::is_empty(root)); }
    std::string folderIdentity() const {
        require(!rootLocks.empty());
        auto &dir = rootLocks.back();
        auto info = dir.info();
        require(!(info.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)));
        // Use the normalized handle path, not a user-supplied spelling or 8.3 alias.
        std::wstring path(32768, L'\0');
        auto n = GetFinalPathNameByHandleW(dir.h, path.data(), DWORD(path.size()),
                                           FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        require(n > 4 && n < path.size() && path.starts_with(L"\\\\?\\"));
        path.resize(n);
        require(inboxLocation(utf8(fs::path(path.substr(4)).u16string())));
        WinFile ownerHandle(root, true, false, OPEN_EXISTING, READ_CONTROL);
        PSID owner = nullptr;
        PSECURITY_DESCRIPTOR desc = nullptr;
        require(GetSecurityInfo(ownerHandle.h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr,
                                nullptr, nullptr, &desc) == ERROR_SUCCESS);
        std::unique_ptr<void, decltype(&LocalFree)> freeDesc(desc, LocalFree);
        HANDLE token = nullptr;
        require(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token));
        std::unique_ptr<void, decltype(&CloseHandle)> closeToken(token, CloseHandle);
        alignas(TOKEN_USER) unsigned char data[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
        DWORD bytes = 0;
        require(owner && GetTokenInformation(token, TokenUser, data, sizeof(data), &bytes) &&
                EqualSid(owner, reinterpret_cast<TOKEN_USER *>(data)->User.Sid));
        auto created = WinFile::pair(info.ftCreationTime.dwHighDateTime, info.ftCreationTime.dwLowDateTime);
        require(dir.inode() && created);
        return std::to_string(info.dwVolumeSerialNumber) + ":" + std::to_string(dir.inode()) + ":" +
               std::to_string(created);
    }
    Checkpoint prepare(const Manifest &m) override {
        require(!m.entries.empty());
        if (!CreateDirectoryW(stage.c_str(), nullptr))
            require(GetLastError() == ERROR_ALREADY_EXISTS);
        stageLock = WinFile(stage, true);
        Checkpoint cp;
        batchMode = m.entries.size() > 1 || m.entries.front().directory;
        uint64_t done = batchMode ? restore(m, cp) : 0;
        if (cp.index < m.entries.size() && !m.entries[cp.index].directory) {
            auto path = stage / (std::to_string(cp.index) + ".part");
            if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
                WinFile f(path, false, true);
                cp.offset = f.size();
                require(cp.offset <= m.entries[cp.index].size);
                cp.prefix = f.hash();
            } else
                require(GetLastError() == ERROR_FILE_NOT_FOUND);
        }
        requireStorageSpace(space(), m.total - done - cp.offset);
        return cp;
    }
    void directory(size_t i, const Entry &e) override {
        require(i == folders.size());
        auto p = publishName(e, [](const fs::path &path) { return CreateDirectoryW(path.c_str(), nullptr); });
        auto inode = WinFile(p, true).inode();
        record(i, inode, {});
        folders.push_back({p, inode});
    }
    void open(size_t i, const Entry &e, uint64_t offset) override {
        require(i == folders.size());
        current = e;
        file = WinFile(stage / (std::to_string(i) + ".part"), false, true, OPEN_ALWAYS);
        LARGE_INTEGER pos{};
        pos.QuadPart = offset;
        require((!offset || file.size() == offset) && SetFilePointerEx(file.h, pos, nullptr, FILE_BEGIN));
        if (!offset)
            require(SetEndOfFile(file.h));
        bytes = offset;
    }
    void write(View data) override {
        if (bytes / (4 * 1024 * 1024) != (bytes + data.size()) / (4 * 1024 * 1024))
            requireStorageSpace(space(), data.size());
        DWORD n = 0;
        require(WriteFile(file.h, data.data(), DWORD(data.size()), &n, nullptr) && n == data.size());
        bytes += n;
    }
    void publish(const Digest &expected) override {
        require(bytes == current.size && FlushFileBuffers(file.h) && file.size() == bytes &&
                file.hash().value() == expected && file.info().nNumberOfLinks == 1);
        publishName(current, [&](const fs::path &path) {
            auto text = path.native();
            size_t length = text.size() * sizeof(wchar_t);
            std::vector<unsigned char> buf(sizeof(FILE_RENAME_INFO) + length);
            auto info = reinterpret_cast<FILE_RENAME_INFO *>(buf.data());
            info->ReplaceIfExists = FALSE;
            info->FileNameLength = DWORD(length);
            memcpy(info->FileName, text.data(), length);
            return SetFileInformationByHandle(file.h, FileRenameInfo, info, DWORD(buf.size()));
        });
        record(folders.size(), file.inode(), expected);
        file = WinFile{};
        folders.push_back({{}, 0});
    }
    void complete() {
        if (batchMode) {
            FILE_DISPOSITION_INFO remove{TRUE};
            require(SetFileInformationByHandle(journal.h, FileDispositionInfo, &remove, sizeof(remove)));
            journal = WinFile{};
        }
        stageLock = WinFile{};
        require(RemoveDirectoryW(stage.c_str()));
    }
};
} // namespace ad::transfer
