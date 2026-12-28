#pragma once
#include "platform.hpp"
#include "account.hpp"
#include "../transfer/video_budget.hpp"
#include "transfer_retry.hpp"
#include "transport.hpp"
#include <filesystem>
#include <mutex>
#include <nlohmann/json.hpp>
#include <set>
#include <deque>
#include <thread>

namespace ad {
// Separate from the signaling loop: a failed window, stalled device list or
// blocked renderer must not interfere with signed presence and heartbeats.
class Frontend {
    State &state;
    Endpoint endpoint;
    std::filesystem::path bin;
    std::mutex guard;
    std::string token, device, remarkScope;
    std::string connectCode, connectCodeNotice;
    bool allowCodeConnect = true;
    std::string defaultDownloadDir;
    bool autoClipboard = true;
    std::vector<std::string> savedPasswordPeers;
    std::set<std::string> accountPeers, activePeers, mobilePeers, desktopPeers, macPeers;
    std::deque<nlohmann::json> commands, desktopCommands;
    nlohmann::json takeover, access, video, resources;
    std::string accessResponse, codeRequest, trustNotice, saveRequest, saveStatus;
    // Local, subtractive requests survive a transient signaling disconnect,
    // not logout. Empty peer means revoke the entire incoming trust set.
    std::set<std::string> trustWithdrawals;
    void queueWithdrawalLocked(const std::string &peer);
    // An eight-digit code may be returned once to the exact requesting UI.
    std::string revealed;
    void clearCodeLocked();
    void clearCommandsLocked();
    nlohmann::json permissions = nlohmann::json::object();
    std::string pasteRequest, hostTransfers;
    Clock::time_point pasteUntil{};
    nlohmann::json desktop, desktops = nlohmann::json::array();
    nlohmann::json fileLimits, fileHistory, inboxGrants;
    std::string inboxNotice, fileSaveNotice;
    nlohmann::json videoSave, limitSave, downloadDirSave;
    bool historyOpen = false, historySaveFailed = false;
    nlohmann::json transfer, transfers = nlohmann::json::array(), cachedDevices;
    std::atomic_bool listChanged{true};
    // Only the foreground IPC thread owns the short-lived revocation dialog.
    std::string cachedOwner, revokeTarget, revokeOwner, revokeNonce, revokeNotice;
    Clock::time_point revokeUntil{};
    void resetRevoke();
    void deviceAction(const nlohmann::json &);
    void connectCodeAction(const nlohmann::json &);
    bool filesEnabled = false;
    std::unique_ptr<SignIn> pending;
    // Volatile only; opening a new UI in the same Agent must show the same
    // locked verification address without keeping a password or code.
    std::string verificationEmail;
    struct UpgradeReview {
        std::string nonce, id;
        Clock::time_point until;
        unsigned window;
        bool decided = false, approved = false;
    };
    std::optional<UpgradeReview> upgradeReview;
    unsigned windowGeneration = 0, upgradeWindow = 0;
    bool windowLive = false, adopted = false;
    void closeWindow();
    SignInIssue accountIssue = SignInIssue::none;
    Clock::time_point retryAfter{};
    Clock::time_point registerCooldownUntil{};
    unsigned accountSequence = 0;
    std::atomic_bool done{false}, dirty{true};
    std::thread worker;
    std::thread proxyWorker;
    std::thread captchaWorker;
#ifdef _WIN32
    std::thread serviceWorker;
    bool servicePending = false;
    std::string serviceError;
    void handleServiceAction(const nlohmann::json &obj, void *serverPtr);
#endif
    bool captchaLoading = false;
    unsigned captchaSeq = 0, captchaVerifiedSeq = 0;
    std::string captchaId, captchaBgPng, captchaPiecePng, captchaError, verifiedCaptchaToken;
    int captchaWidth = 300, captchaHeight = 150, captchaPieceSize = 48, captchaY = 0;
    void startCaptchaChallenge(std::string keepError = {});
    void startCaptchaVerify(const nlohmann::json &obj);
    void clearCaptchaLocked();
    nlohmann::json captchaSnapshotLocked() const;
    void handleCaptchaCommand(const nlohmann::json &obj);
    bool proxyTesting = false;
    unsigned proxyTestSeq = 0;
    proxy::TestResult proxyTestResult;
    std::string proxyTestKey, proxySaveNotice;
    void runProxyTest(proxy::Config draft, bool keepSaved, std::string key, bool isRetry);
    nlohmann::json proxySnapshotLocked() const;
    void handleProxyCommand(const nlohmann::json &obj);
    void run();
    std::string snapshot(unsigned serial);

  public:
    Frontend(State &, Endpoint, std::filesystem::path);
    ~Frontend();
    bool proxyActive() const;
    proxy::WireProxy resolveProxy(std::string_view targetUrl) const;
    bool serviceMode() const { return state.serviceMode; }
    uint32_t uiSessionId() const { return state.uiSessionId.load(); }
    std::function<bool(const std::filesystem::path &)> exportHandoff;
    std::unique_ptr<SignIn> takeSignIn();
    void signInResult(SignInIssue issue, std::string_view email = {}, unsigned retry = 0);
    void bindIdentity(const std::string &id, const std::string &user, bool migrated = false);
    bool reviewUpgrade(const std::string &id, Clock::time_point expiry);
    std::optional<bool> upgradeDecision();
    void online(const std::string &access, const std::string &id);
#ifdef AD_TEST_ORIGIN
    const std::string &fileFixtureOrigin() const { return endpoint.origin; }
#endif
    bool lanTest() const { return endpoint.origin.starts_with("https://192.0.2."); }
    bool canHost() const { return state.canHost; }
    bool canView() const { return state.desktop; }
    bool stopRequested() { return state.stopSharing.exchange(false); }
    transfer::VideoPressure videoPressure();
    bool selectedDesktop(const std::string &sid);
    void requestHostTransfers(const std::string &sid);
    void requestPaste(const std::string &sid);
    void enqueueDirectFileSend(const std::string &owner, const std::string &peer,
                               const std::vector<std::string> &paths);
    void selectDesktop(const std::string &sid);
    void takeoverStatus(nlohmann::json);
    void accessResult(std::string result, std::string request = {}, std::string_view digits = {});
    void resourceStatus(nlohmann::json);
    void videoStatus(nlohmann::json);
    void accessStatus(nlohmann::json);
    void trustStatus(nlohmann::json grants);
    void trustStorage(std::string notice);
    void desktopStatus(nlohmann::json status);
    void retireDesktop(const std::string &sid);
    std::optional<nlohmann::json> takeDesktopCommand();
    bool canTransfer() const { return filesEnabled; }
    bool listed(const std::string &peer);
    bool inAccount(const std::string &peer);
    bool isCurrentHost(const std::string &sid, const std::string &peer);
    bool isActiveDesktopPeer(const std::string &peer);
    bool isDesktop(const std::string &peer);
    bool mobile(const std::string &peer);
    bool mac(const std::string &peer);
    void preferencesStatus(std::string downloadDir, bool autoClip);
    void savedPasswordsStatus(std::vector<std::string> peers);
    void settingsResult(const nlohmann::json &command, const char *status);
    void historyStatus(nlohmann::json, bool saveFailed = false);
    void fileLimitsStatus(nlohmann::json);
    void fileStorage(const char *notice);
    void inboxStatus(nlohmann::json, const std::string &notice = {});
    bool sharing() const { return state.sharing; }
    void fileStatus(nlohmann::json status);
    void requestAttention() { state.windowRequests.request(); }
    std::optional<nlohmann::json> takeFileCommand();
    void discardCommands();
    void selectFile(const std::string &peer);
    void invalidate() {
        listChanged = true;
        dirty = true;
    }
    void forgetAccount();
};
} // namespace ad
