#include "identity.hpp"
#include "proxy.hpp"
#include "transport.hpp"
#include "../session/cpace.hpp"
#include <nlohmann/json.hpp>
#include <sodium.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#else
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#endif
namespace ad {
namespace fs = std::filesystem;
using Json = nlohmann::json;
using Bytes = std::vector<unsigned char>;
namespace {
constexpr auto record = "device.sealed";
constexpr auto lockName = "device.lock";
struct Wipe {
    Bytes &v;
    ~Wipe() { sodium_memzero(v.data(), v.size()); }
};
void require(bool ok) {
    if (!ok)
        throw Denied("protected profile unavailable");
}
std::string localTag(const Identity &id, const std::string &message) {
    unsigned char tag[16];
    char hex[33];
    require(crypto_generichash(tag, sizeof tag, reinterpret_cast<const unsigned char *>(message.data()),
                               message.size(), id.seed.data(), id.seed.size()) == 0);
    sodium_bin2hex(hex, sizeof hex, tag, sizeof tag);
    return hex;
}
// A revocation marker can only remove permission. The filename is an
// opaque keyed tag, not a peer ID, public key, password or account name.
// An empty peer names the entire incoming desktop trust set for this owner.
std::string trustMarker(const Identity &id, std::string_view peer) {
    require(auth::uuid(id.user) && auth::uuid(id.device) &&
            (peer.empty() || (auth::uuid(peer) && peer != id.device)));
    const auto message = "AnkiDesk/local-trust-withdrawal/v1:" + id.user + ":" + id.device + ":" + std::string(peer);
    return "trust-revoked-" + localTag(id, message);
}
// Never encode the path, identity, session or grant in a filename. A sender
// job and a reservation on the opposite side have distinct keys. A marker
// can only retire a checkpoint; it is never proof of delivery or consent.
std::string fileMarker(const Identity &id, std::string_view peer, std::string_view job, std::string_view grant) {
    require(auth::uuid(id.device) && auth::uuid(id.user) && auth::uuid(peer) && peer != id.device &&
            auth::uuid(job) && (grant.empty() || auth::uuid(grant)));
    const auto message = "AnkiDesk/local-file-end/v1:" + id.user + ":" + id.device + ":" + std::string(peer) +
                         ":" + std::string(job) + ":" + std::string(grant);
    return "file-retired-" + localTag(id, message);
}
std::string fingerprint(const Bytes &ciphertext) {
    std::array<unsigned char, crypto_hash_sha256_BYTES> digest{};
    char hex[crypto_hash_sha256_BYTES * 2 + 1];
    require(crypto_hash_sha256(digest.data(), ciphertext.data(), ciphertext.size()) == 0);
    sodium_bin2hex(hex, sizeof hex, digest.data(), digest.size());
    return hex;
}
std::string renewalPath(const std::string &generation) {
    require(generation.size() == 64);
    return "renewal-" + generation + ".sealed";
}
bool validRefresh(std::string_view value) {
    return !value.empty() && value.size() <= 8192 &&
           std::all_of(value.begin(), value.end(), [](unsigned char c) { return c > 32 && c < 127; });
}
bool blocked(const std::string &name) {
    // Never follow a link, or infer permission from an unreadable marker.
    return fs::symlink_status(name).type() != fs::file_type::not_found;
}
void removeEmptyMarker(const std::string &name) noexcept {
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesA(name.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY)
        RemoveDirectoryA(name.c_str());
#else
    rmdir(name.c_str());
#endif
}
Bytes readPrivate(const char *file) {
    require(!fs::is_symlink(file) && fs::is_regular_file(file) && fs::file_size(file) <= 144 * 1024);
#ifndef _WIN32
    struct stat st{};
    require(lstat(file, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == getuid() && (st.st_mode & 077) == 0);
#endif
    Bytes out(fs::file_size(file));
    std::ifstream in(file, std::ios::binary);
    require(!out.empty() && bool(in.read(reinterpret_cast<char *>(out.data()), out.size())));
    return out;
}
void atomicWrite(const Bytes &content, bool createOnly = false, const char *destination = record) {
    const auto tmp = std::string(destination) + "." + std::to_string(randombytes_random());
#ifdef _WIN32
    auto handle =
        CreateFileA(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(handle != INVALID_HANDLE_VALUE);
    DWORD written = 0;
    bool ok = WriteFile(handle, content.data(), DWORD(content.size()), &written, nullptr) &&
              written == content.size() && FlushFileBuffers(handle);
    CloseHandle(handle);
    if (!ok || !MoveFileExA(tmp.c_str(), destination, (createOnly ? 0 : MOVEFILE_REPLACE_EXISTING) |
                                                   MOVEFILE_WRITE_THROUGH)) {
        DeleteFileA(tmp.c_str());
        require(false);
    }
#else
    int fd = open(tmp.c_str(), O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW | O_WRONLY, 0600);
    require(fd >= 0);
    bool ok = write(fd, content.data(), content.size()) == ssize_t(content.size()) && fsync(fd) == 0;
    if (close(fd) != 0 || !ok ||
        (createOnly ? renamex_np(tmp.c_str(), destination, RENAME_EXCL) : rename(tmp.c_str(), destination)) != 0) {
        unlink(tmp.c_str());
        require(false);
    }
#endif
}
#ifdef _WIN32
Bytes protect(const Bytes &src, const std::string &scope, bool encrypt) {
    DATA_BLOB in{DWORD(src.size()), const_cast<BYTE *>(src.data())},
        entropy{DWORD(scope.size()), (BYTE *)scope.data()}, out{};
    BOOL ok = encrypt ? CryptProtectData(&in, L"AnkiDesk Device", &entropy, nullptr, nullptr,
                                         CRYPTPROTECT_UI_FORBIDDEN, &out)
                      : CryptUnprotectData(&in, nullptr, &entropy, nullptr, nullptr,
                                           CRYPTPROTECT_UI_FORBIDDEN, &out);
    require(ok);
    Bytes b(out.pbData, out.pbData + out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return b;
}
#endif
} // namespace
Identity::~Identity() {
    sodium_memzero(seed.data(), seed.size());
    sodium_memzero(refresh.data(), refresh.size());
    access.permanent.clear();
    for (auto &[peer, secret] : savedPasswords)
        secret.clear();
}
Vault::Vault(std::string_view origin, std::string_view email, std::string_view source) {
    auto input = std::string("ankidesk-native/v1\n") + std::string(origin) + "\n" + std::string(email);
    std::array<unsigned char, 32> h{};
    crypto_generichash(h.data(), h.size(), reinterpret_cast<const unsigned char *>(input.data()),
                       input.size(), nullptr, 0);
    char hex[65];
    sodium_bin2hex(hex, sizeof(hex), h.data(), h.size());
    scope = hex;
#ifdef _WIN32
#ifdef AD_TEST_ORIGIN
    if (source == "test-ephemeral") {
        testKey = true;
        randombytes_buf(key.data(), key.size());
    } else
#endif
        require(source == "system");
    lock = CreateFileA(lockName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                       nullptr);
    require(lock != INVALID_HANDLE_VALUE);
#else
    struct stat st{};
    require(stat(".", &st) == 0 && st.st_uid == getuid() && !(st.st_mode & 077));
    lock = open(lockName, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB) != 0) {
        if (lock >= 0)
            close(lock);
        throw Denied("busy profile");
    }
    try {
#ifdef AD_TEST_ORIGIN
        if (source == "test-fd") {
            // Test harness passes an independent random secret through an inherited
            // anonymous pipe. It is never saved beside the profile or in argv.
            size_t got = 0;
            while (got < key.size()) {
                auto count = read(STDIN_FILENO, key.data() + got, key.size() - got);
                require(count > 0);
                got += size_t(count);
            }
        } else
#endif
        {
            require(source == "system");
            // Hold the profile lock while access is unavailable. Only load()
            // or an authenticated enrollment may actually contact Keychain.
            keyPending = true;
        }
    } catch (...) {
        sodium_memzero(key.data(), key.size());
        close(lock);
        throw;
    }
#endif
}
Vault::~Vault() {
    sodium_memzero(key.data(), key.size());
#ifdef _WIN32
    CloseHandle(lock);
#else
    close(lock);
#endif
}
// A marker can only invalidate an existing, authenticated revision. If a full
// profile rewrite fails or the Agent exits between cancellation and save,
// don't revive that grant on restart. No account, path or peer goes on disk.
void Vault::markInboxRevoked(const std::string &revision) {
    require(auth::uuid(revision));
    const auto marker = "inbox-revoked-" + revision;
    std::error_code ec;
    if (fs::create_directory(marker, ec))
        revokedInboxes.insert(revision);
}
void Vault::markTrustRevoked(const Identity &id, std::string_view peer) {
    auto name = trustMarker(id, peer);
    revokedTrust.insert(name);
    std::error_code ec;
    fs::create_directory(name, ec);
}
bool Vault::protectTrustRevocations() const {
    bool complete = true;
    for (const auto &name : revokedTrust) {
        std::error_code ec;
        if (!fs::create_directory(name, ec) && fs::symlink_status(name, ec).type() != fs::file_type::directory)
            complete = false;
    }
    return complete;
}
bool Vault::canRemember(const Identity &id, std::string_view peer) const {
    return revokedTrust.empty() && !blocked(trustMarker(id, {})) && !blocked(trustMarker(id, peer));
}
#ifndef _WIN32
void Vault::prepareKey(bool create) {
    bool authorized = false;
    while (keyPending) {
        const auto result = macKey(scope, create && !authorized, key, authorized);
        if (result == KeyResult::ready) {
            keyPending = false;
            return;
        }
        sodium_memzero(key.data(), key.size());
        const auto choice = recoverKey ? recoverKey(result) : KeyChoice::stop;
        require(choice != KeyChoice::stop);
        authorized = choice == KeyChoice::authorize && result == KeyResult::access;
    }
}
void Vault::prepareEnrollment() {
    const auto empty = [] { return fs::symlink_status(record).type() == fs::file_type::not_found; };
    const bool fresh = empty();
    require(fresh || signedOut());
    prepareKey(true);
    require(fresh ? empty() : signedOut());
}
#endif
void Vault::retireFile(const Identity &id, std::string_view peer, std::string_view job, std::string_view grant) {
    retiredFiles.insert(fileMarker(id, peer, job, grant));
}
bool Vault::retired(const Identity &id, std::string_view peer, std::string_view job, std::string_view grant) {
    const auto name = fileMarker(id, peer, job, grant);
    if (!retiredFiles.contains(name) && !blocked(name))
        return false;
    retiredFiles.insert(name);
    fileCommit = FileCommit::pending;
    return true;
}
void Vault::saveFileState(const Identity &id) {
    // Only the terminal transition can use this best-effort write. Required
    // grants, quota reservations and the first sender checkpoint remain strict.
    bool guarded = true;
    for (const auto &name : retiredFiles) {
        std::error_code ec;
        if (!fs::create_directory(name, ec) && fs::symlink_status(name, ec).type() != fs::file_type::directory)
            guarded = false;
    }
    try {
        save(id);
    } catch (const std::exception &) {
        fileCommit = guarded ? FileCommit::pending : FileCommit::unguarded;
    }
}
Bytes Vault::seal(const Bytes &plain, const std::string &context) const {
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
    return protect(plain, context, true);
#else
#ifdef _WIN32
    if (!testKey)
        return protect(plain, context, true);
#endif
    constexpr auto offset = crypto_aead_xchacha20poly1305_ietf_NPUBBYTES;
    Bytes dest(offset + plain.size() + crypto_aead_xchacha20poly1305_ietf_ABYTES);
    randombytes_buf(dest.data(), offset);
    require(crypto_aead_xchacha20poly1305_ietf_encrypt(dest.data() + offset, nullptr, plain.data(), plain.size(),
                                                       reinterpret_cast<const unsigned char *>(context.data()),
                                                       context.size(), nullptr, dest.data(), key.data()) == 0);
    return dest;
#endif
}
Bytes Vault::unseal(const Bytes &saved, const std::string &context) const {
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
    return protect(saved, context, false);
#else
#ifdef _WIN32
    if (!testKey)
        return protect(saved, context, false);
#endif
    constexpr auto offset = crypto_aead_xchacha20poly1305_ietf_NPUBBYTES;
    require(saved.size() > offset + crypto_aead_xchacha20poly1305_ietf_ABYTES);
    Bytes plain(saved.size());
    unsigned long long n = 0;
    require(crypto_aead_xchacha20poly1305_ietf_decrypt(plain.data(), &n, nullptr, saved.data() + offset,
                                                       saved.size() - offset,
                                                       reinterpret_cast<const unsigned char *>(context.data()),
                                                       context.size(), saved.data(), key.data()) == 0);
    plain.resize(n);
    return plain;
#endif
}
void Vault::restoreRenewal(Identity &id) {
    const auto path = renewalPath(generation);
    if (!blocked(path))
        return;
    // No fallback to a possibly spent single-use token if a pending record
    // exists but fails authentication. This is not a fresh profile either.
    const auto saved = readPrivate(path.c_str());
    auto plain = unseal(saved, scope + "/renewal/v1/" + generation);
    Wipe wipe{plain};
    require(!plain.empty());
    const std::string_view token(reinterpret_cast<const char *>(plain.data()), plain.size());
    require(validRefresh(token));
    sodium_memzero(id.refresh.data(), id.refresh.size());
    id.refresh.assign(token);
    journalHash = fingerprint(saved);
    renewal = RenewalCommit::journal;
}
void Vault::retireJournal() noexcept {
    // Only remove the exact file we wrote or authenticated. A stale file
    // left by a crash is inert as soon as the base ciphertext changes.
    if (!journalHash.empty()) {
        try {
            const auto path = renewalPath(generation);
            if (fingerprint(readPrivate(path.c_str())) == journalHash)
                fs::remove(path);
        } catch (const std::exception &) {
            // The new base record is already committed.
        }
    }
    journalHash.clear();
    renewal = RenewalCommit::clean;
}
void Vault::saveRenewal(const Identity &id) {
    // The server already rotated the token. Never send the old one again
    // just because replacing a file locally failed.
    const bool staged = renewal == RenewalCommit::journal;
    renewal = RenewalCommit::memory;
    try {
        save(id);
        return;
    } catch (const std::exception &) {
        // A held file can block replacement even on a writable volume.
    }
    try {
        const auto path = renewalPath(generation);
        require(validRefresh(id.refresh));
        if (!journalHash.empty()) {
            const auto saved = readPrivate(path.c_str());
            require(fingerprint(saved) == journalHash);
            if (staged) {
                auto prior = unseal(saved, scope + "/renewal/v1/" + generation);
                Wipe wipe{prior};
                if (prior.size() == id.refresh.size() && sodium_memcmp(prior.data(), id.refresh.data(), prior.size()) == 0) {
                    renewal = RenewalCommit::journal;
                    return;
                }
            }
        }
        Bytes plain(id.refresh.begin(), id.refresh.end());
        Wipe wipe{plain};
        const auto encrypted = seal(plain, scope + "/renewal/v1/" + generation);
        auto next = fingerprint(encrypted);
        atomicWrite(encrypted, journalHash.empty(), path.c_str());
        journalHash.swap(next);
        renewal = RenewalCommit::journal;
    } catch (const std::exception &) {
        // Keep only the newly issued in-memory grant and warn the user.
    }
}
bool Vault::load(Identity &id, bool interactive) {
    if (fs::symlink_status(record).type() == fs::file_type::not_found)
        return false;
    auto saved = readPrivate(record);
    if (interactive && saved == Bytes{0})
        return false;
#ifndef _WIN32
    require(saved.size() > crypto_aead_xchacha20poly1305_ietf_NPUBBYTES + crypto_aead_xchacha20poly1305_ietf_ABYTES);
    if (keyPending) {
        prepareKey(false);
        // Never use a stale identity if the sealed record changed while
        // waiting for an explicit local decision.
        require(saved == readPrivate(record));
    }
#endif
    auto plain = unseal(saved, scope);
    Wipe wipe{plain};
    auto obj = Json::from_cbor(plain);
    require(obj.at("version") == 1 && obj.at("scope") == scope);
    const auto &secret = obj.at("seed").get_binary();
    require(secret.size() == id.seed.size());
    std::copy(secret.begin(), secret.end(), id.seed.begin());
    id.device = obj.at("device");
    id.user = obj.at("user");
    id.refresh = obj.at("refresh");
    id.adopted = obj.value("adopted", false);
    if (obj.contains("desktopAccess")) {
        auto &setting = obj.at("desktopAccess");
        auto &value = setting.at("permanent").get_ref<std::string &>();
        require((value.empty() || AccessSecret::valid(value, true)) && setting.at("owner") == id.device &&
                setting.at("user") == id.user);
        id.access.configure(value, setting.at("force").get<bool>());
        sodium_memzero(value.data(), value.size());
    }
    id.defaultDownloadDir = obj.value("defaultDownloadDir", std::string{});
    require(id.defaultDownloadDir.size() < 4096 &&
            id.defaultDownloadDir.find('\0') == id.defaultDownloadDir.npos);
    id.autoClipboard = obj.value("autoClipboard", true);
    id.savedPasswords.clear();
    if (obj.contains("savedPasswords")) {
        auto &saved = obj.at("savedPasswords");
        require(saved.is_object() && saved.size() <= 64);
        for (auto &[peer, entry] : saved.items()) {
            require(auth::uuid(peer) && peer != id.device && entry.is_string());
            auto &val = entry.get_ref<std::string &>();
            require(AccessSecret::valid(val, false));
            id.savedPasswords[peer].set(val);
            sodium_memzero(val.data(), val.size());
        }
    }
    id.history.restore(obj.value("history", Json::array()));
    auto inboxes = obj.value("inboxGrants", Json::array());
    id.inbox.restore(inboxes, id.user, id.device);
    for (const auto &row : inboxes) {
        const auto revision = row.at("token").get<std::string>();
        const auto marker = "inbox-revoked-" + revision;
        auto type = fs::symlink_status(marker).type();
        if (type != fs::file_type::not_found) {
            id.inbox.revoke(row.at("peer"), revision);
            if (type == fs::file_type::directory)
                revokedInboxes.insert(revision);
        } else if (row.contains("pending")) {
            const auto peer = row.at("peer").get<std::string>();
            const auto *grant = id.inbox.find(peer);
            require(grant && grant->unfinished);
            const auto batch = *grant->unfinished;
            if (retired(id, peer, batch.job, revision))
                require(id.inbox.settle(peer, batch)); // retain quota already charged
        }
    }
    if (obj.contains("fileLimits")) {
        const auto &limits = obj.at("fileLimits");
        require(limits.at("upload").is_number_unsigned() && limits.at("download").is_number_unsigned());
        id.fileLimits = {limits.at("upload").get<uint64_t>(), limits.at("download").get<uint64_t>()};
        require(transfer::FileLimits::valid(id.fileLimits.upload) &&
                transfer::FileLimits::valid(id.fileLimits.download));
    }
    id.displayModes.clear();
    if (obj.contains("displayModes")) {
        const auto &modes = obj.at("displayModes");
        require(modes.is_object() && modes.size() <= 64);
        for (auto &[peer, mode] : modes.items()) {
            require(auth::uuid(peer) && peer != id.device && mode.is_number_unsigned() && mode <= 2);
            id.displayModes[peer] = mode.get<unsigned>();
        }
    }
    if (obj.contains("viewBudget")) {
        const auto &budget = obj.at("viewBudget");
        id.budget = {budget.at("mib").get<unsigned>(), budget.at("limit").get<unsigned>()};
        if (!id.budget.valid())
            id.budget = {};
    }
    if (obj.contains("video")) {
        const auto &profile = obj.at("video");
        id.quality = {profile.at("height").get<unsigned>(), profile.at("fps").get<unsigned>(),
                      profile.value("mode", 0u)};
        auto preference = profile.value("codec", uint64_t{});
        require(preference <= control::video::av1);
        id.preferredCodec = unsigned(preference);
        id.softwareVideo = profile.value("softwareOnly", false);
        require(!id.softwareVideo || !preference ||
                (control::video::bit(unsigned(preference)) & control::video::software));
        if (!id.quality.valid())
            id.quality = control::VideoProfile::preset(control::VideoProfile::smart);
    }
    id.trusted.clear();
    auto grants = obj.value("desktopTrust", Json::array());
    require(grants.is_array() && grants.size() <= 64);
    const auto all = trustMarker(id, {});
    const bool skipAll = blocked(all);
    if (skipAll)
        revokedTrust.insert(all);
    std::set<std::string> checkedTrust;
    for (const auto &entry : grants) {
        auto peer = entry.at("peer").get<std::string>();
        auto &raw = entry.at("key").get_binary();
        trust::Grant grant;
        require(auth::uuid(peer) && peer != id.device && raw.size() == grant.key.size() &&
                entry.at("owner") == id.device && entry.at("user") == id.user);
        std::copy(raw.begin(), raw.end(), grant.key.begin());
        require(crypto_core_ed25519_is_valid_point(grant.key.data()) == 1);
        grant.control = entry.at("control").get<bool>();
        require(checkedTrust.insert(peer).second);
        const auto marker = trustMarker(id, peer);
        if (blocked(marker))
            revokedTrust.insert(marker);
        else if (!skipAll)
            require(id.trusted.emplace(peer, grant).second);
    }
    Json pending = obj.value("files", Json::array());
    if (obj.contains("file"))
        pending.push_back(obj.at("file"));
    require(pending.is_array() && pending.size() <= 5);
    for (auto &f : pending) {
        RetryFile resume{id.device, f.at("peer"), f.at("job"), f.at("path"), f.at("manifest"), f.at("rate")};
        require(auth::uuid(resume.job) && auth::uuid(resume.peer) && id.device != resume.peer &&
                resume.path.size() < 4096 && resume.path.find('\0') == resume.path.npos &&
                !resume.path.empty() && resume.manifest.size() == 64 &&
                resume.manifest.find_first_not_of("0123456789abcdef") == resume.manifest.npos);
        resume.paste = f.value("paste", false);
        if (f.contains("sourceId")) {
            resume.sourceId = f.at("sourceId").get<std::string>();
            require(RetryFile::bound(resume.sourceId));
        }
        resume.additional = f.value("additional", std::vector<std::string>{});
        require(resume.additional.size() < 64);
        size_t total = resume.path.size();
        for (auto &path : resume.additional) {
            require(!path.empty() && path.size() < 4096 && path.find('\0') == path.npos);
            total += path.size();
        }
        require(total <= 10000);
        if (f.contains("count") || f.contains("total") || f.contains("acknowledged")) {
            require(f.at("count").is_number_unsigned() && f.at("count") >= 1 && f.at("count") <= 100000 &&
                    f.at("total").is_number_unsigned() && f.at("acknowledged").is_number_unsigned());
            resume.count = f.at("count").get<uint32_t>();
            resume.total = f.at("total").get<uint64_t>();
            resume.acknowledged = f.at("acknowledged").get<uint64_t>();
            require(resume.validSummary());
        }
        require(transfer::FileLimits::valid(resume.rate));
        if (retired(id, resume.peer, resume.job, {}))
            continue;
        for (auto &entry : id.paused)
            require(entry.second.job != resume.job);
        auto peer = resume.peer;
        require(id.paused.emplace(peer, std::move(resume)).second);
    }
    require(id.device.size() == 36 && id.user.size() == 36 && validRefresh(id.refresh));
    generation = fingerprint(saved);
    restoreRenewal(id);
    return true;
}
// Encode a proposed change without modifying the live session. In particular
// a later refresh or progress checkpoint must never commit a failed edit.
struct Vault::Changes {
    const DesktopAccess *access = nullptr;
    const control::VideoProfile *quality = nullptr;
    ViewBudget budget{};
    unsigned codec = 0;
    bool software = false;
    const transfer::FileLimits *limits = nullptr;
    const RetryFile *sender = nullptr;
    uint64_t rate = 0;
    const FileHistory *history = nullptr;
    const std::string *downloadDir = nullptr;
    std::optional<bool> autoClipboard;
    bool hasPeerPassword = false;
    std::string_view peerPasswordKey{}, peerPasswordValue{};
};
void Vault::save(const Identity &id, bool createOnly) {
    writeProfile(id, createOnly, {});
}
void Vault::saveVideo(Identity &id, const control::VideoProfile &next, ViewBudget budget, unsigned codec,
                      bool software) {
    require(next.valid() && budget.valid());
    Changes changes;
    changes.quality = &next;
    changes.budget = budget;
    changes.codec = codec;
    changes.software = software;
    writeProfile(id, false, changes);
    id.quality = next;
    id.budget = budget;
    id.preferredCodec = codec;
    id.softwareVideo = software;
}
void Vault::saveLimits(Identity &id, transfer::FileLimits limits, RetryFile *sender, uint64_t rate) {
    using Limits = transfer::FileLimits;
    require(Limits::valid(limits.upload) && Limits::valid(limits.download) && Limits::valid(rate));
    if (sender)
        require(id.paused.contains(sender->peer) && &id.paused.at(sender->peer) == sender);
    Changes changes;
    changes.limits = &limits;
    changes.sender = sender;
    changes.rate = rate;
    writeProfile(id, false, changes);
    id.fileLimits = limits;
    if (sender)
        sender->rate = rate;
}
void Vault::saveHistory(Identity &id, FileHistory next) {
    Changes changes;
    changes.history = &next;
    writeProfile(id, false, changes);
    id.history = std::move(next);
}
void Vault::saveAccess(Identity &id, std::string_view password, bool required, bool keepExisting) {
    // Do not expose a replacement password or drop old settings in memory
    // until its sealed record (with no remembered grants) has been committed.
    DesktopAccess next;
    std::array<unsigned char, 512> existing{};
    std::string_view effective = password;
    // The verification toggle is independent of explicitly clearing the saved password.
    if (keepExisting && password.empty() && id.access.permanent.present()) {
        std::copy_n(id.access.permanent.bytes.data.begin(), id.access.permanent.size, existing.begin());
        effective = {reinterpret_cast<const char *>(existing.data()), id.access.permanent.size};
    }
    next.configure(effective, required);
    sodium_memzero(existing.data(), existing.size());
    Changes changes;
    changes.access = &next;
    writeProfile(id, false, changes);
    auto committed = next.permanent.get();
    id.access.configure({reinterpret_cast<const char *>(committed.data()), committed.size()}, required);
    id.trusted.clear();
}
void Vault::savePeerPassword(Identity &id, const std::string &peer, std::string_view password) {
    require(auth::uuid(peer) && peer != id.device);
    require(password.empty() || AccessSecret::valid(password, false));
    require(password.empty() || id.savedPasswords.contains(peer) || id.savedPasswords.size() < 64);
    Changes changes;
    changes.hasPeerPassword = true;
    changes.peerPasswordKey = peer;
    changes.peerPasswordValue = password;
    writeProfile(id, false, changes);
    if (password.empty()) {
        if (auto it = id.savedPasswords.find(peer); it != id.savedPasswords.end()) {
            it->second.clear();
            id.savedPasswords.erase(it);
        }
    } else {
        id.savedPasswords[peer].set(password);
    }
}
void Vault::saveDownloadDir(Identity &id, const std::string &dir) {
    require(dir.size() < 4096 && dir.find('\0') == dir.npos);
    Changes changes;
    changes.downloadDir = &dir;
    writeProfile(id, false, changes);
    id.defaultDownloadDir = dir;
}
void Vault::saveAutoClipboard(Identity &id, bool enabled) {
    Changes changes;
    changes.autoClipboard = enabled;
    writeProfile(id, false, changes);
    id.autoClipboard = enabled;
}
void Vault::writeProfile(const Identity &id, bool createOnly, const Changes &changes) {
    require(id.device.size() == 36 && id.user.size() == 36 && !id.refresh.empty());
    Json obj{{"scope", scope},        {"version", 1},
             {"user", id.user},       {"device", id.device},
             {"refresh", id.refresh}, {"seed", Json::binary(Bytes(id.seed.begin(), id.seed.end()))}};
    if (id.adopted)
        obj["adopted"] = true;
    require(id.trusted.size() <= 64);
    if (!changes.access) {
        for (const auto &[peer, grant] : id.trusted) {
            if (!revokedTrust.empty())
                require(!revokedTrust.contains(trustMarker(id, {})) && !revokedTrust.contains(trustMarker(id, peer)));
            require(auth::uuid(peer) && peer != id.device && trust::present(grant.key));
            obj["desktopTrust"].push_back({{"user", id.user},
                                           {"owner", id.device},
                                           {"peer", peer},
                                           {"key", Json::binary(Bytes(grant.key.begin(), grant.key.end()))},
                                           {"control", grant.control}});
        }
    }
    require(id.paused.size() <= 5);
    for (const auto &[peer, p] : id.paused) {
        require(p.local == id.device && p.peer == peer && p.validSummary());
        require(retiredFiles.empty() || !retiredFiles.contains(fileMarker(id, peer, p.job, {})));
        obj["files"].push_back({{"job", p.job},
                                {"path", p.path},
                                {"additional", p.additional},
                                {"paste", p.paste},
                                {"peer", p.peer},
                                {"manifest", p.manifest},
                                {"rate", changes.sender == &p ? changes.rate : p.rate}});
        if (!p.sourceId.empty()) {
            require(RetryFile::bound(p.sourceId));
            obj["files"].back()["sourceId"] = p.sourceId;
        }
        if (p.count)
            obj["files"].back().update({{"total", p.total}, {"acknowledged", p.acknowledged}, {"count", p.count}});
    }
    obj["history"] = (changes.history ? *changes.history : id.history).entries();
    obj["inboxGrants"] = id.inbox.encode(id.user, id.device);
    for (const auto &grant : obj.at("inboxGrants")) {
        const auto token = grant.at("token").get<std::string>();
        require(!revokedInboxes.contains(token));
        if (!retiredFiles.empty() && grant.contains("pending"))
            require(!retiredFiles.contains(fileMarker(id, grant.at("peer").get<std::string>(),
                                                      grant.at("pending").at("job").get<std::string>(), token)));
    }
    const auto &limits = changes.limits ? *changes.limits : id.fileLimits;
    obj["fileLimits"] = {{"upload", limits.upload}, {"download", limits.download}};
    require(id.displayModes.size() <= 64);
    obj["displayModes"] = Json::object();
    for (auto &[peer, mode] : id.displayModes) {
        require(auth::uuid(peer) && peer != id.device && mode <= 2);
        obj["displayModes"][peer] = mode;
    }
    const auto &quality = changes.quality ? *changes.quality : id.quality;
    const auto &budget = changes.quality ? changes.budget : id.budget;
    obj["viewBudget"] = {{"mib", budget.mib}, {"limit", budget.limit}};
    obj["video"] = {{"height", quality.height},
                    {"fps", quality.fps},
                    {"mode", quality.mode},
                    {"codec", changes.quality ? changes.codec : id.preferredCodec},
                    {"softwareOnly", changes.quality ? changes.software : id.softwareVideo}};
    const auto &access = changes.access ? *changes.access : id.access;
    auto permanent = access.permanent.get();
    obj["desktopAccess"] = {{"user", id.user},
                            {"owner", id.device},
                            {"force", access.force},
                            {"control", true},
                            {"remember", false}};
    auto &item = obj["desktopAccess"]["permanent"];
    item = std::string(reinterpret_cast<const char *>(permanent.data()), permanent.size());
    const auto &downloadDir = changes.downloadDir ? *changes.downloadDir : id.defaultDownloadDir;
    if (!downloadDir.empty())
        obj["defaultDownloadDir"] = downloadDir;
    obj["autoClipboard"] = changes.autoClipboard.value_or(id.autoClipboard);
    Json savedMap = Json::object();
    for (const auto &[peer, entry] : id.savedPasswords) {
        if (changes.hasPeerPassword && peer == changes.peerPasswordKey)
            continue;
        auto raw = entry.get();
        savedMap[peer] = std::string(reinterpret_cast<const char *>(raw.data()), raw.size());
    }
    if (changes.hasPeerPassword && !changes.peerPasswordValue.empty())
        savedMap[std::string(changes.peerPasswordKey)] = std::string(changes.peerPasswordValue);
    if (!savedMap.empty())
        obj["savedPasswords"] = std::move(savedMap);
    auto plain = Json::to_cbor(obj);
    auto &secret = item.get_ref<std::string &>();
    sodium_memzero(secret.data(), secret.size());
    if (obj.contains("savedPasswords"))
        for (auto &[peer, entry] : obj["savedPasswords"].items()) {
            auto &s = entry.get_ref<std::string &>();
            sodium_memzero(s.data(), s.size());
        }
    require(plain.size() < 136 * 1024);
    Wipe wipe{plain};
#ifndef _WIN32
    if (keyPending)
        prepareEnrollment();
#endif
    const auto dest = seal(plain, scope);
    auto next = fingerprint(dest);
    // A delayed write may never overwrite a logout or another identity.
    if (renewal != RenewalCommit::clean)
        require(fingerprint(readPrivate(record)) == generation);
    atomicWrite(dest, createOnly);
    retireJournal();
    generation.swap(next);
    // Only remove markers after the atomic replacement. A leftover marker
    // remains subtractive and may never authorize a later grant.
    for (const auto &name : retiredFiles)
        removeEmptyMarker(name);
    retiredFiles.clear();
    fileCommit = FileCommit::clean;
    for (const auto &name : revokedTrust)
        removeEmptyMarker(name);
    revokedTrust.clear();
    for (const auto &revision : revokedInboxes)
        removeEmptyMarker("inbox-revoked-" + revision);
    revokedInboxes.clear();
}
// A stale bootstrap password must never re-enrol a revoked device. Invalidate
// the sealed record atomically; the next start requires a fresh lab profile.
bool Vault::signedOut() const {
    return fs::is_regular_file(record) && fs::file_size(record) == 1 && readPrivate(record) == Bytes{0};
}
void Vault::clear() {
    atomicWrite(Bytes{0});
    retireJournal();
    generation.clear();
}
#ifdef _WIN32
namespace {
constexpr char handoffEntropy[] = "AnkiDesk/service-migration/v1";
void secureRemoveFile(const fs::path &path) noexcept {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || fs::is_symlink(path, ec)) {
        fs::remove(path, ec);
        return;
    }
    auto size = fs::file_size(path, ec);
    if (!ec && size > 0 && size <= 512 * 1024) {
        Bytes zeros(size_t(size), 0);
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(h, zeros.data(), DWORD(zeros.size()), &written, nullptr);
            FlushFileBuffers(h);
            CloseHandle(h);
        }
    }
    fs::remove(path, ec);
}
} // namespace
bool exportServiceHandoff(const Identity &id, const proxy::Config &proxyCfg, const fs::path &destFile) {
    try {
        if (!auth::uuid(id.user) || !auth::uuid(id.device) || id.refresh.empty())
            return false;
        Json obj{{"version", 1},
                 {"user", id.user},
                 {"device", id.device},
                 {"refresh", id.refresh},
                 {"seed", Json::binary(Bytes(id.seed.begin(), id.seed.end()))},
                 {"defaultDownloadDir", id.defaultDownloadDir},
                 {"autoClipboard", id.autoClipboard},
                 {"video",
                  {{"height", id.quality.height},
                   {"fps", id.quality.fps},
                   {"mode", id.quality.mode},
                   {"codec", id.preferredCodec},
                   {"softwareOnly", id.softwareVideo}}},
                 {"viewBudget", {{"mib", id.budget.mib}, {"limit", id.budget.limit}}},
                 {"fileLimits", {{"upload", id.fileLimits.upload}, {"download", id.fileLimits.download}}}};
        auto permanent = id.access.permanent.get();
        obj["desktopAccess"] = {{"force", id.access.force},
                                {"permanent", std::string(reinterpret_cast<const char *>(permanent.data()),
                                                          permanent.size())}};
        Json savedMap = Json::object();
        for (const auto &[peer, entry] : id.savedPasswords) {
            auto raw = entry.get();
            savedMap[peer] = std::string(reinterpret_cast<const char *>(raw.data()), raw.size());
        }
        obj["savedPasswords"] = std::move(savedMap);
        obj["proxy"] = {{"mode", proxy::modeName(proxyCfg.mode)},
                        {"host", proxyCfg.host},
                        {"port", proxyCfg.port},
                        {"username", proxyCfg.username},
                        {"password", proxyCfg.password}};
        auto plain = Json::to_cbor(obj);
        auto &permStr = obj["desktopAccess"]["permanent"].get_ref<std::string &>();
        sodium_memzero(permStr.data(), permStr.size());
        for (auto &[k, v] : obj["savedPasswords"].items()) {
            (void)k;
            auto &s = v.get_ref<std::string &>();
            sodium_memzero(s.data(), s.size());
        }
        auto &pxPass = obj["proxy"]["password"].get_ref<std::string &>();
        sodium_memzero(pxPass.data(), pxPass.size());
        Wipe wipePlain{plain};

        DATA_BLOB in{DWORD(plain.size()), plain.data()},
            entropy{DWORD(sizeof(handoffEntropy) - 1),
                    reinterpret_cast<BYTE *>(const_cast<char *>(handoffEntropy))},
            out{};
        if (!CryptProtectData(&in, L"AnkiDesk Service Migration", &entropy, nullptr, nullptr,
                              CRYPTPROTECT_LOCAL_MACHINE | CRYPTPROTECT_UI_FORBIDDEN, &out))
            return false;
        Bytes sealed(out.pbData, out.pbData + out.cbData);
        SecureZeroMemory(out.pbData, out.cbData);
        LocalFree(out.pbData);

        const auto tmp = destFile.wstring() + L"." + std::to_wstring(randombytes_random());
        HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                               nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return false;
        DWORD written = 0;
        bool ok = WriteFile(h, sealed.data(), DWORD(sealed.size()), &written, nullptr) &&
                  written == sealed.size() && FlushFileBuffers(h);
        CloseHandle(h);
        if (!ok || !MoveFileExW(tmp.c_str(), destFile.c_str(),
                                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(tmp.c_str());
            return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}
bool importServiceHandoff(Vault &vault, Identity &id, const fs::path &handoffFile,
                          const fs::path &proxyDir) {
    struct Cleanup {
        const fs::path &p;
        ~Cleanup() { secureRemoveFile(p); }
    } cleanup{handoffFile};
    try {
        std::error_code ec;
        if (fs::is_symlink(handoffFile, ec) || !fs::is_regular_file(handoffFile, ec))
            return false;
        if (GetFileAttributesW(handoffFile.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)
            return false;
        auto sz = fs::file_size(handoffFile, ec);
        if (ec || sz == 0 || sz > 256 * 1024)
            return false;
        Bytes sealed(static_cast<size_t>(sz));
        std::ifstream inFile(handoffFile, std::ios::binary);
        if (!inFile.read(reinterpret_cast<char *>(sealed.data()), sealed.size()))
            return false;

        DATA_BLOB in{DWORD(sealed.size()), sealed.data()},
            entropy{DWORD(sizeof(handoffEntropy) - 1),
                    reinterpret_cast<BYTE *>(const_cast<char *>(handoffEntropy))},
            out{};
        if (!CryptUnprotectData(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
            return false;
        Bytes plain(out.pbData, out.pbData + out.cbData);
        SecureZeroMemory(out.pbData, out.cbData);
        LocalFree(out.pbData);
        Wipe wipePlain{plain};

        auto obj = Json::from_cbor(plain);
        if (obj.value("version", 0) != 1)
            return false;
        const auto &seedBin = obj.at("seed").get_binary();
        if (seedBin.size() != id.seed.size())
            return false;
        std::string user = obj.at("user").get<std::string>();
        std::string device = obj.at("device").get<std::string>();
        std::string refresh = obj.at("refresh").get<std::string>();
        if (!auth::uuid(user) || !auth::uuid(device) || !validRefresh(refresh))
            return false;
        std::copy(seedBin.begin(), seedBin.end(), id.seed.begin());
        id.user = std::move(user);
        id.device = std::move(device);
        id.refresh = std::move(refresh);
        id.defaultDownloadDir = obj.value("defaultDownloadDir", std::string{});
        id.autoClipboard = obj.value("autoClipboard", true);
        if (obj.contains("video")) {
            const auto &v = obj.at("video");
            control::VideoProfile next{v.value("height", 1080u), v.value("fps", 30u), v.value("mode", 1u)};
            if (next.valid())
                id.quality = next;
        }
        if (obj.contains("viewBudget")) {
            const auto &b = obj.at("viewBudget");
            ViewBudget vb{b.value("mib", 1024u), b.value("limit", 0u)};
            if (vb.valid())
                id.budget = vb;
        }
        if (obj.contains("fileLimits")) {
            const auto &l = obj.at("fileLimits");
            uint64_t up = l.value("upload", uint64_t{0}), down = l.value("download", uint64_t{0});
            if (transfer::FileLimits::valid(up) && transfer::FileLimits::valid(down))
                id.fileLimits = {up, down};
        }
        if (obj.contains("desktopAccess")) {
            auto &da = obj.at("desktopAccess");
            auto &pw = da.at("permanent").get_ref<std::string &>();
            bool force = da.value("force", false);
            if (pw.empty() || AccessSecret::valid(pw, true))
                id.access.configure(pw, force);
            sodium_memzero(pw.data(), pw.size());
        }
        id.savedPasswords.clear();
        if (obj.contains("savedPasswords") && obj.at("savedPasswords").is_object()) {
            for (auto &[peer, entry] : obj.at("savedPasswords").items()) {
                if (auth::uuid(peer) && peer != id.device && entry.is_string() &&
                    id.savedPasswords.size() < 64) {
                    auto &val = entry.get_ref<std::string &>();
                    if (AccessSecret::valid(val, false))
                        id.savedPasswords[peer].set(val);
                    sodium_memzero(val.data(), val.size());
                }
            }
        }
        vault.save(id);
        if (obj.contains("proxy") && obj.at("proxy").is_object()) {
            auto &p = obj.at("proxy");
            proxy::Config cfg;
            cfg.mode = proxy::parseMode(p.value("mode", "direct"));
            cfg.host = p.value("host", std::string{});
            cfg.port = uint16_t(std::clamp(p.value("port", 0), 0, 65535));
            cfg.username = p.value("username", std::string{});
            auto &pw = p["password"].get_ref<std::string &>();
            cfg.password = pw;
            cfg.hasPassword = !pw.empty();
            sodium_memzero(pw.data(), pw.size());
            proxy::saveConfig(proxyDir, cfg, false);
        }
        return true;
    } catch (...) {
        return false;
    }
}
#endif
} // namespace ad
