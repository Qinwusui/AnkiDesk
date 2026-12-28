#pragma once
#include <map>
#include <vector>
#include "renewal.hpp"
#ifndef _WIN32
#include "key_access.hpp"
#include <functional>
#endif
#include <set>
#include "transfer_retry.hpp"
#include "file_history.hpp"
#include "inbox_policy.hpp"
#include "../transfer/file_limits.hpp"
#include "device_trust.hpp"
#include "access_policy.hpp"
#include "profile.hpp"
#include "view_budget.hpp"
#include "../session/video_profile.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ad {
// A profile is bound to one verified account and TLS origin. Never silently
// replace a damaged/unreadable profile with a newly registered identity.
struct Identity {
    std::array<unsigned char, 32> seed{};
    std::string user, device, refresh;
    bool adopted = false;
    std::map<std::string, RetryFile> paused;
    // Incoming permissions only; never confer access in the other direction.
    std::map<std::string, trust::Grant> trusted;
    DesktopAccess access;
    std::string defaultDownloadDir;
    bool autoClipboard = true;
    std::map<std::string, AccessSecret> savedPasswords;
    std::string effectiveDownloadDir() const {
        return defaultDownloadDir.empty() ? defaultDownloadDirectory() : defaultDownloadDir;
    }
    control::VideoProfile quality = control::VideoProfile::preset(control::VideoProfile::smart);
    ViewBudget budget;
    unsigned preferredCodec = 0;
    bool softwareVideo = false;
    // Viewer-only layout preference, not a device trust or consent. Never
    // stores native display identifiers or a list of authorized sources.
    std::map<std::string, unsigned> displayModes;
    transfer::FileLimits fileLimits;
    FileHistory history;
    InboxPolicy inbox;
    Identity() = default;
    ~Identity();
    Identity(const Identity &) = delete;
    Identity &operator=(const Identity &) = delete;
};
enum class FileCommit { clean, pending, unguarded };
class Vault {
    std::string scope;
    // The journal is usable only with this exact, authenticated base record.
    // It never contains device keys, trust changes, grants or login passwords.
    std::string generation, journalHash;
    RenewalCommit renewal = RenewalCommit::clean;
    void restoreRenewal(Identity &);
    void retireJournal() noexcept;
    std::vector<unsigned char> seal(const std::vector<unsigned char> &, const std::string &) const;
    std::vector<unsigned char> unseal(const std::vector<unsigned char> &, const std::string &) const;
    std::set<std::string> retiredFiles;
    FileCommit fileCommit = FileCommit::clean;
    bool retired(const Identity &, std::string_view peer, std::string_view job, std::string_view grant);
    std::set<std::string> revokedInboxes;
    std::set<std::string> revokedTrust;
    struct Changes;
    void writeProfile(const Identity &, bool createOnly, const Changes &);
    std::array<unsigned char, 32> key{};
#ifdef _WIN32
    void *lock = nullptr;
#ifdef AD_TEST_ORIGIN
    bool testKey = false;
#endif
#else
    int lock = -1;
    bool keyPending = false;
    void prepareKey(bool create);
#endif
  public:
    Vault(std::string_view origin, std::string_view email, std::string_view keySource);
    ~Vault();
    Vault(const Vault &) = delete;
    bool load(Identity &identity, bool interactive = false);
#ifndef _WIN32
    std::function<KeyChoice(KeyResult)> recoverKey;
    void prepareEnrollment();
#endif
    void markTrustRevoked(const Identity &, std::string_view peer);
    bool protectTrustRevocations() const;
    bool trustPending() const { return !revokedTrust.empty(); }
    bool canRemember(const Identity &, std::string_view peer) const;
    void saveVideo(Identity &, const control::VideoProfile &, ViewBudget, unsigned codec, bool software);
    void saveLimits(Identity &, transfer::FileLimits, RetryFile *sender, uint64_t rate);
    void saveHistory(Identity &, FileHistory next);
    void retireFile(const Identity &, std::string_view peer, std::string_view job, std::string_view grant);
    void saveFileState(const Identity &);
    FileCommit fileState() const { return fileCommit; }
    void saveAccess(Identity &, std::string_view password, bool required, bool keepExisting = false);
    void savePeerPassword(Identity &, const std::string &peer, std::string_view password);
    void saveDownloadDir(Identity &, const std::string &dir);
    void saveAutoClipboard(Identity &, bool enabled);
    void markInboxRevoked(const std::string &revision);
    void save(const Identity &identity, bool createOnly = false);
    bool signedOut() const;
    void saveRenewal(const Identity &);
    RenewalCommit renewalState() const { return renewal; }
    void clear();
};
#ifndef _WIN32
// Interactive reads are restricted to a single explicit local menu decision.
KeyResult macKey(const std::string &scope, bool create, std::array<unsigned char, 32> &key, bool authorized);
#else
namespace proxy {
struct Config;
}
bool exportServiceHandoff(const Identity &id, const proxy::Config &proxyCfg,
                          const std::filesystem::path &destFile);
bool importServiceHandoff(Vault &vault, Identity &id, const std::filesystem::path &handoffFile,
                          const std::filesystem::path &proxyDir);
#endif
} // namespace ad
