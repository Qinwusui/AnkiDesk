#include "frontend.hpp"
#include "account_error.hpp"
#include "device_pages.hpp"
#include "login_item.hpp"
#include "child.hpp"
#include "session_signal.hpp"
#ifdef _WIN32
#include "service_windows.hpp"
#endif
#include <nlohmann/json.hpp>
#include <sodium.h>
#include <iostream>

using namespace std::chrono_literals;
namespace ad {
namespace fs = std::filesystem;
using Json = nlohmann::json;
static void report(const std::string &s) { std::cout << s << std::endl; }
Frontend::Frontend(State &s, Endpoint ep, fs::path dir)
    : state(s), endpoint(std::move(ep)), bin(std::move(dir)) {
#if defined(__APPLE__)
    filesEnabled = state.frontend && fs::is_regular_file(bin / "AnkiDeskTransfer");
#elif defined(_WIN32)
    filesEnabled = state.frontend && fs::is_regular_file(bin / "transfer" / "AnkiDeskTransfer.exe");
#endif
    if (state.frontend)
        worker = std::thread([this] { run(); });
}
Frontend::~Frontend() {
    done = true;
    state.windowRequests.stop();
    if (worker.joinable())
        worker.join();
    if (proxyWorker.joinable())
        proxyWorker.join();
    if (captchaWorker.joinable())
        captchaWorker.join();
#ifdef _WIN32
    if (serviceWorker.joinable())
        serviceWorker.join();
#endif
    clearCommandsLocked();
    sodium_memzero(token.data(), token.size());
    sodium_memzero(verifiedCaptchaToken.data(), verifiedCaptchaToken.size());
}
bool Frontend::proxyActive() const {
    return endpoint.proxy && endpoint.proxy->resolve("https://turn.cloudflare.com:443").active();
}
proxy::WireProxy Frontend::resolveProxy(std::string_view targetUrl) const {
    if (!endpoint.proxy)
        return {};
    return endpoint.proxy->resolve(targetUrl);
}
static std::string proxyDraftKey(const proxy::Config &cfg, bool keepSaved) {
    std::string passTag = "NONE";
    if (!cfg.password.empty()) {
        unsigned char digest[32];
        char hex[65];
        crypto_generichash(digest, sizeof(digest), reinterpret_cast<const unsigned char *>(cfg.password.data()),
                           cfg.password.size(), nullptr, 0);
        sodium_bin2hex(hex, sizeof(hex), digest, sizeof(digest));
        passTag = hex;
    } else if (keepSaved) {
        passTag = "KEEP";
    }
    return std::string(proxy::modeName(cfg.mode)) + "|" + cfg.host + "|" + std::to_string(cfg.port) + "|" +
           cfg.username + "|" + passTag;
}
nlohmann::json Frontend::proxySnapshotLocked() const {
    Json p;
    if (endpoint.proxy) {
        auto s = endpoint.proxy->snapshot();
        p = {{"mode", proxy::modeName(s.mode)},
             {"host", s.host},
             {"port", s.port},
             {"username", s.username},
             {"hasPassword", s.hasPassword},
             {"activeMode", proxy::modeName(s.activeMode)},
             {"degraded", s.degraded},
             {"degradedReason", s.degradedReason}};
    } else {
        p = {{"mode", "direct"},       {"host", ""},           {"port", 0},
             {"username", ""},         {"hasPassword", false}, {"activeMode", "direct"},
             {"degraded", false},      {"degradedReason", ""}};
    }
    p["testing"] = proxyTesting;
    p["testSeq"] = proxyTestSeq;
    p["saveNotice"] = proxySaveNotice;
    p["testResult"] = {{"controlOk", proxyTestResult.controlOk},
                       {"controlMs", proxyTestResult.controlMs},
                       {"controlError", proxyTestResult.controlError},
                       {"relayOk", proxyTestResult.relayOk},
                       {"relayMs", proxyTestResult.relayMs},
                       {"relayError", proxyTestResult.relayError}};
    return p;
}
void Frontend::runProxyTest(proxy::Config draft, bool keepSaved, std::string key, bool isRetry) {
    if (!endpoint.proxy)
        return;
    {
        std::lock_guard lock(guard);
        if (proxyTesting)
            return;
        if (proxyWorker.joinable())
            proxyWorker.join();
        proxyTesting = true;
        proxySaveNotice.clear();
        dirty = true;
    }
    if (keepSaved && draft.password.empty() && draft.manual()) {
        auto cur = endpoint.proxy->config();
        if (cur.hasPassword && !cur.password.empty()) {
            draft.password = cur.password;
            draft.hasPassword = true;
        }
    }
    proxyWorker = std::thread([this, ep = endpoint, cfg = std::move(draft), key = std::move(key), isRetry]() mutable {
        auto res = proxy::testProxy(ep, cfg);
        proxy::wipeString(cfg.password);
        std::lock_guard lock(guard);
        proxyTesting = false;
        proxyTestResult = res;
        proxyTestKey = isRetry ? "" : key;
        ++proxyTestSeq;
        if (isRetry && res.controlOk && ep.proxy) {
            ep.proxy->recover();
            const auto ph = state.phase.load();
            if (ph == Phase::online || ph == Phase::retrying)
                state.proxyReload = true;
        }
        dirty = true;
    });
}
void Frontend::clearCaptchaLocked() {
    captchaId.clear();
    captchaBgPng.clear();
    captchaPiecePng.clear();
    captchaError.clear();
    captchaY = 0;
    sodium_memzero(verifiedCaptchaToken.data(), verifiedCaptchaToken.size());
    verifiedCaptchaToken.clear();
}
nlohmann::json Frontend::captchaSnapshotLocked() const {
    return {{"loading", captchaLoading},
            {"seq", captchaSeq},
            {"verifiedSeq", captchaVerifiedSeq},
            {"challengeId", captchaId},
            {"width", captchaWidth},
            {"height", captchaHeight},
            {"pieceSize", captchaPieceSize},
            {"y", captchaY},
            {"bgPng", captchaBgPng},
            {"piecePng", captchaPiecePng},
            {"error", captchaError}};
}
void Frontend::startCaptchaChallenge(std::string keepError) {
    {
        std::lock_guard lock(guard);
        if (captchaLoading)
            return;
        if (captchaWorker.joinable())
            captchaWorker.join();
        captchaLoading = true;
        captchaError = std::move(keepError);
        captchaId.clear();
        captchaBgPng.clear();
        captchaPiecePng.clear();
        dirty = true;
    }
    captchaWorker = std::thread([this, ep = endpoint] {
        std::string errMsg;
        Json data;
        bool ok = false;
        try {
            auto raw = post(ep, "/v1/captcha/challenge", R"({"purpose":"register"})");
            data = Json::parse(raw);
            ok = data.is_object() && data.contains("challenge_id") && data.contains("bg_png") &&
                 data.contains("piece_png");
            if (!ok)
                errMsg = "拼图加载失败，请重试。";
        } catch (const SignInRejection &e) {
            errMsg = e.issue == SignInIssue::limited ? "操作过于频繁，请稍后重试。" : "拼图加载失败，请重试。";
        } catch (const std::exception &) {
            errMsg = "拼图加载失败，请检查网络后重试。";
        }
        std::lock_guard lock(guard);
        captchaLoading = false;
        if (ok) {
            captchaId = data.value("challenge_id", "");
            captchaWidth = data.value("width", 300);
            captchaHeight = data.value("height", 150);
            captchaPieceSize = data.value("piece_size", 48);
            captchaY = data.value("y", 0);
            captchaBgPng = data.value("bg_png", "");
            captchaPiecePng = data.value("piece_png", "");
        } else {
            captchaError = errMsg;
        }
        ++captchaSeq;
        dirty = true;
    });
}
void Frontend::startCaptchaVerify(const Json &obj) {
    if (!obj.contains("challenge_id") || !obj.at("challenge_id").is_string() ||
        !obj.contains("x") || !obj.at("x").is_number_integer() ||
        !obj.contains("duration_ms") || !obj.at("duration_ms").is_number_integer() ||
        !obj.contains("trail") || !obj.at("trail").is_array())
        return;
    Json payload{{"challenge_id", obj.at("challenge_id")},
                 {"x", obj.at("x")},
                 {"duration_ms", obj.at("duration_ms")},
                 {"trail", obj.at("trail")}};
    std::string body = payload.dump();
    {
        std::lock_guard lock(guard);
        if (captchaLoading)
            return;
        if (captchaWorker.joinable())
            captchaWorker.join();
        captchaLoading = true;
        captchaError.clear();
        dirty = true;
    }
    captchaWorker = std::thread([this, ep = endpoint, body = std::move(body)] {
        bool passed = false;
        std::string passToken;
        std::string retryErr;
        bool rateLimited = false;
        try {
            auto raw = post(ep, "/v1/captcha/verify", body);
            auto res = Json::parse(raw);
            if (res.is_object() && res.contains("captcha_token") && res.at("captcha_token").is_string()) {
                passToken = res.at("captcha_token").get<std::string>();
                passed = !passToken.empty();
            }
            if (!passed)
                retryErr = "拼图未对齐，请重试。";
        } catch (const SignInRejection &e) {
            if (e.issue == SignInIssue::limited) {
                rateLimited = true;
                retryErr = "验证过于频繁，请稍后重试。";
            } else {
                retryErr = "拼图未对齐，请重试。";
            }
        } catch (const std::exception &) {
            retryErr = "拼图未对齐，请重试。";
        }
        if (passed) {
            std::lock_guard lock(guard);
            captchaLoading = false;
            captchaId.clear();
            captchaBgPng.clear();
            captchaPiecePng.clear();
            captchaError.clear();
            sodium_memzero(verifiedCaptchaToken.data(), verifiedCaptchaToken.size());
            verifiedCaptchaToken = std::move(passToken);
            ++captchaVerifiedSeq;
            dirty = true;
            return;
        }
        if (rateLimited) {
            std::lock_guard lock(guard);
            captchaLoading = false;
            captchaError = retryErr;
            ++captchaSeq;
            dirty = true;
            return;
        }
        // Auto-refresh challenge on verification failure.
        std::string nextId, nextBg, nextPiece;
        int nextW = 300, nextH = 150, nextP = 48, nextY = 0;
        bool refreshed = false;
        try {
            auto raw = post(ep, "/v1/captcha/challenge", R"({"purpose":"register"})");
            auto data = Json::parse(raw);
            if (data.is_object() && data.contains("challenge_id") && data.contains("bg_png") &&
                data.contains("piece_png")) {
                nextId = data.value("challenge_id", "");
                nextW = data.value("width", 300);
                nextH = data.value("height", 150);
                nextP = data.value("piece_size", 48);
                nextY = data.value("y", 0);
                nextBg = data.value("bg_png", "");
                nextPiece = data.value("piece_png", "");
                refreshed = true;
            }
        } catch (const std::exception &) {
        }
        std::lock_guard lock(guard);
        captchaLoading = false;
        captchaError = retryErr;
        if (refreshed) {
            captchaId = std::move(nextId);
            captchaWidth = nextW;
            captchaHeight = nextH;
            captchaPieceSize = nextP;
            captchaY = nextY;
            captchaBgPng = std::move(nextBg);
            captchaPiecePng = std::move(nextPiece);
        } else {
            captchaId.clear();
            captchaBgPng.clear();
            captchaPiecePng.clear();
        }
        ++captchaSeq;
        dirty = true;
    });
}
void Frontend::handleCaptchaCommand(const Json &obj) {
    const auto op = obj.at("op").get<std::string>();
    if (op == "captcha-challenge") {
        startCaptchaChallenge();
    } else if (op == "captcha-verify") {
        startCaptchaVerify(obj);
    } else if (op == "captcha-dismiss") {
        std::lock_guard lock(guard);
        clearCaptchaLocked();
        dirty = true;
    }
}
void Frontend::handleProxyCommand(const Json &obj) {
    if (!endpoint.proxy)
        return;
    const auto op = obj.at("op").get<std::string>();
    if (op == "proxy-retry") {
        auto cur = endpoint.proxy->config();
        if (cur.mode != proxy::Mode::Direct)
            runProxyTest(std::move(cur), false, "", true);
        return;
    }
    const auto modeStr = obj.value("mode", "direct");
    if (!proxy::isValidModeName(modeStr))
        return;
    proxy::Config draft;
    draft.mode = proxy::parseMode(modeStr);
    const bool keepSaved = obj.value("keepSavedPassword", false);
    if (draft.manual()) {
        draft.host = obj.value("host", "");
        const int port = obj.value("port", 0);
        draft.username = obj.value("username", "");
        draft.password = obj.value("password", "");
        if (!proxy::validHostChars(draft.host) || port <= 0 || port > 65535 ||
            !proxy::validCredChars(draft.username) || !proxy::validCredChars(draft.password)) {
            proxy::wipeString(draft.password);
            std::lock_guard lock(guard);
            proxySaveNotice = "invalid";
            dirty = true;
            return;
        }
        draft.port = uint16_t(port);
        draft.hasPassword = !draft.password.empty() || (keepSaved && endpoint.proxy->config().hasPassword);
    }
    const std::string key = proxyDraftKey(draft, keepSaved);
    if (op == "proxy-test") {
        runProxyTest(std::move(draft), keepSaved, key, false);
        return;
    }
    if (op == "proxy-save") {
        {
            std::lock_guard lock(guard);
            if (draft.manual() && (!proxyTestResult.controlOk || proxyTestKey != key)) {
                proxySaveNotice = "test-required";
                dirty = true;
                proxy::wipeString(draft.password);
                return;
            }
        }
        proxy::Config saved;
        if (!proxy::saveConfig(endpoint.proxy->profileDir(), draft, keepSaved, &saved)) {
            std::lock_guard lock(guard);
            proxySaveNotice = "save-failed";
            dirty = true;
            proxy::wipeString(draft.password);
            return;
        }
        proxy::wipeString(draft.password);
        endpoint.proxy->update(std::move(saved), true);
        {
            std::lock_guard lock(guard);
            proxySaveNotice = "saved";
            proxyTestKey.clear();
            dirty = true;
        }
        const auto ph = state.phase.load();
        if (ph == Phase::online || ph == Phase::retrying)
            state.proxyReload = true;
        invalidate();
    }
}
std::unique_ptr<SignIn> Frontend::takeSignIn() {
    std::lock_guard lock(guard);
    return std::move(pending);
}
void Frontend::closeWindow() {
    std::lock_guard lock(guard);
    windowLive = false;
    auto request = state.loginRequest.load();
    if (request != login::Request::processing)
        state.loginRequest.compare_exchange_strong(request, login::Request::idle);
    if (upgradeReview) {
        upgradeReview->decided = true;
        upgradeReview->approved = false;
    }
}
bool Frontend::reviewUpgrade(const std::string &id, Clock::time_point expiry) {
    std::lock_guard lock(guard);
    if (!state.upgradeAllowed || !windowLive || windowGeneration != upgradeWindow || !device.empty() ||
        state.phase != Phase::authenticating || state.quit || !auth::uuid(id))
        return false;
    upgradeReview = UpgradeReview{sessionSignal::newId(), id, expiry, windowGeneration};
    ++accountSequence;
    accountIssue = SignInIssue::none;
    invalidate();
    return true;
}
std::optional<bool> Frontend::upgradeDecision() {
    std::lock_guard lock(guard);
    if (!upgradeReview)
        return false;
    auto &review = *upgradeReview;
    const bool live = windowLive && review.window == windowGeneration && !state.quit &&
                      Clock::now() < review.until && state.phase == Phase::authenticating;
    if (live && !review.decided)
        return {};
    const bool approved = live && review.approved;
    upgradeReview.reset();
    invalidate();
    return approved;
}
void Frontend::signInResult(SignInIssue issue, std::string_view email, unsigned retry) {
    std::lock_guard lock(guard);
    ++accountSequence;
    accountIssue = issue;
    upgradeReview.reset();
    retryAfter = retry ? Clock::now() + std::chrono::seconds(retry) : Clock::time_point{};
    if (issue == SignInIssue::verification) {
        verificationEmail = email;
        registerCooldownUntil = Clock::now() + std::chrono::seconds(60);
        state.phase = Phase::verify;
    } else if (issue == SignInIssue::none) {
        verificationEmail.clear();
        state.phase = Phase::signIn;
    } else {
        if (issue == SignInIssue::limited && retry > 0) {
            const auto target = Clock::now() + std::chrono::seconds(retry);
            if (target > registerCooldownUntil)
                registerCooldownUntil = target;
        }
        state.phase = issue == SignInIssue::unavailable ? Phase::unavailable : Phase::denied;
    }
    invalidate();
}
// Bind before restoring paused jobs and grants. Waiting until the first WSS
// pong used to clear already-published jobs on an otherwise valid cold start.
void Frontend::bindIdentity(const std::string &id, const std::string &user, bool migrated) {
    if (!state.frontend)
        return;
    std::lock_guard lock(guard);
    if (id.empty() || (!device.empty() && device != id))
        throw Denied("account changed");
    verificationEmail.clear();
    clearCaptchaLocked();
    accountIssue = SignInIssue::none;
    retryAfter = {};
    registerCooldownUntil = {};
    state.upgradeAllowed = false;
    device = id;
    // Keep local labels across sign-ins, without exposing the account or endpoint to Qt.
    const auto scope = endpoint.origin + "\n" + user;
    unsigned char hash[crypto_generichash_BYTES_MIN];
    char encoded[sizeof(hash) * 2 + 1];
    remarkScope.clear();
    if (crypto_generichash(hash, sizeof(hash), reinterpret_cast<const unsigned char *>(scope.data()),
                           scope.size(), nullptr, 0) == 0)
        remarkScope = sodium_bin2hex(encoded, sizeof(encoded), hash, sizeof(hash));
    adopted = migrated;
}
void Frontend::online(const std::string &access, const std::string &id) {
    if (!state.frontend)
        return;
    std::lock_guard lock(guard);
    if (device.empty() || device != id)
        throw Denied("account changed");
    sodium_memzero(token.data(), token.size());
    token = access;
    invalidate();
}
void Frontend::forgetAccount() {
    std::lock_guard lock(guard);
    sodium_memzero(token.data(), token.size());
    token.clear();
    pending.reset();
    upgradeReview.reset();
    adopted = false;
    verificationEmail.clear();
    clearCaptchaLocked();
    accountIssue = SignInIssue::none;
    retryAfter = {};
    registerCooldownUntil = {};
    permissions = Json::object();
    trustNotice.clear();
    trustWithdrawals.clear();
    access = nullptr;
    video = nullptr;
    resources = nullptr;
    fileLimits = nullptr;
    videoSave = limitSave = downloadDirSave = nullptr;
    historySaveFailed = false;
    fileHistory = nullptr;
    inboxGrants = nullptr;
    inboxNotice.clear();
    fileSaveNotice.clear();
    historyOpen = false;
    hostTransfers.clear();
    accessResponse.clear();
    saveRequest.clear();
    saveStatus.clear();
    takeover = nullptr;
    device.clear();
    remarkScope.clear();
    connectCode.clear();
    allowCodeConnect = true;
    connectCodeNotice.clear();
    savedPasswordPeers.clear();
    accountPeers.clear();
    commands.clear();
    clearCommandsLocked();
    activePeers.clear();
    transfers = Json::array();
    transfer = nullptr;
    desktop = nullptr;
    desktops = Json::array();
    state.sharing = false;
    state.controlling = false;
    invalidate();
}
bool Frontend::isDesktop(const std::string &peer) {
    std::lock_guard lock(guard);
    return activePeers.contains(peer) && desktopPeers.contains(peer);
}
bool Frontend::mac(const std::string &peer) {
    std::lock_guard lock(guard);
    return activePeers.contains(peer) && macPeers.contains(peer);
}
bool Frontend::mobile(const std::string &peer) {
    std::lock_guard lock(guard);
    return activePeers.contains(peer) && mobilePeers.contains(peer);
}
bool Frontend::listed(const std::string &peer) {
    std::lock_guard lock(guard);
    return activePeers.contains(peer);
}
bool Frontend::inAccount(const std::string &peer) {
    std::lock_guard lock(guard);
    return accountPeers.contains(peer);
}
bool Frontend::isCurrentHost(const std::string &sid, const std::string &peer) {
    std::lock_guard lock(guard);
    return !sid.empty() && desktop.is_object() && desktop.value("host", false) &&
           desktop.value("phase", "") == "active" && !desktop.value("holding", false) &&
           desktop.value("sid", "") == sid && desktop.value("peer", "") == peer;
}
bool Frontend::isActiveDesktopPeer(const std::string &peer) {
    std::lock_guard lock(guard);
    for (const auto &d : desktops)
        if (d.value("peer", "") == peer && d.value("phase", "") == "active")
            return true;
    return false;
}
void Frontend::preferencesStatus(std::string downloadDir, bool autoClip) {
    std::lock_guard lock(guard);
    defaultDownloadDir = std::move(downloadDir);
    autoClipboard = autoClip;
    dirty = true;
}
void Frontend::savedPasswordsStatus(std::vector<std::string> peers) {
    std::lock_guard lock(guard);
    savedPasswordPeers = std::move(peers);
    dirty = true;
}
transfer::VideoPressure Frontend::videoPressure() {
    std::lock_guard lock(guard);
    transfer::VideoPressure result;
    result.memoryTight = resources.is_object() && resources.value("pressure", false);
    for (const auto &view : desktops) {
        if (view.value("phase", "") != "active")
            continue;
        ++result.streams;
        result.relay |= view.value("relay", false);
        result.interrupted |= view.value("holding", false);
        if (view.contains("metrics") && view.at("metrics").is_object())
            result.worstRtt = std::max(result.worstRtt, view.at("metrics").value("rtt", -1));
    }
    return result;
}
bool Frontend::selectedDesktop(const std::string &sid) {
    std::lock_guard lock(guard);
    return desktop.is_object() && desktop.value("sid", "") == sid;
}
void Frontend::requestHostTransfers(const std::string &sid) {
    std::lock_guard lock(guard);
    hostTransfers = sid;
    dirty = true;
    requestAttention();
}
void Frontend::requestPaste(const std::string &sid) {
    std::lock_guard lock(guard);
    if (!filesEnabled || !desktop.is_object() || desktop.at("sid") != sid || desktop.at("host") ||
        desktop.at("phase") != "active")
        return;
    pasteRequest = sid;
    pasteUntil = Clock::now() + 5s;
    dirty = true;
    state.windowRequests.request();
}
void Frontend::enqueueDirectFileSend(const std::string &owner, const std::string &peer,
                                     const std::vector<std::string> &paths) {
    std::lock_guard lock(guard);
    if (!filesEnabled || owner.empty() || owner != device || peer.empty() || paths.empty() ||
        paths.size() > 64 || commands.size() >= 8)
        return;
    Json additional = Json::array();
    for (size_t i = 1; i < paths.size(); ++i)
        additional.push_back(paths[i]);
    commands.push_back({{"op", "send-file"},
                        {"owner", owner},
                        {"peer", peer},
                        {"path", paths.front()},
                        {"additional", std::move(additional)},
                        {"rate", 0},
                        {"paste", false}});
}
void Frontend::selectDesktop(const std::string &sid) {
    std::lock_guard lock(guard);
    // A focus event from an existing Viewer cannot hide a local role change.
    if (desktop.is_object() && desktop.value("switching", false))
        return;
    for (const auto &s : desktops)
        if (s.at("sid") == sid) {
            if (pasteRequest != sid)
                pasteRequest.clear();
            desktop = s;
            dirty = true;
            break;
        }
}
void Frontend::takeoverStatus(Json request) {
    std::lock_guard lock(guard);
    takeover = std::move(request);
    dirty = true;
    if (takeover.is_object())
        state.windowRequests.request();
}
void Frontend::clearCodeLocked() {
    sodium_memzero(revealed.data(), revealed.size());
    revealed.clear();
    codeRequest.clear();
}
void Frontend::clearCommandsLocked() {
    clearCodeLocked();
    for (auto &msg : desktopCommands)
        if (msg.contains("accessValue") && msg["accessValue"].is_string()) {
            auto &value = msg["accessValue"].get_ref<std::string &>();
            sodium_memzero(value.data(), value.size());
        }
    desktopCommands.clear();
}
void Frontend::accessResult(std::string result, std::string request, std::string_view digits) {
    std::lock_guard lock(guard);
    clearCodeLocked();
    accessResponse = std::move(result);
    if (!request.empty() && digits.empty()) {
        saveRequest = std::move(request);
        saveStatus = accessResponse;
    } else if (!request.empty() && digits.size() == 8) {
        codeRequest = std::move(request);
        revealed.assign(digits);
    }
    dirty = true;
}
void Frontend::resourceStatus(Json status) {
    std::lock_guard lock(guard);
    if (resources != status) {
        resources = std::move(status);
        dirty = true;
    }
}
void Frontend::videoStatus(Json status) {
    std::lock_guard lock(guard);
    video = std::move(status);
    dirty = true;
}
void Frontend::accessStatus(Json status) {
    std::lock_guard lock(guard);
    access = std::move(status);
    dirty = true;
}
void Frontend::trustStorage(std::string notice) {
    std::lock_guard lock(guard);
    trustNotice = std::move(notice);
    dirty = true;
}
void Frontend::trustStatus(Json grants) {
    std::lock_guard lock(guard);
    permissions = std::move(grants);
    dirty = true;
}
void Frontend::desktopStatus(Json status) {
    std::lock_guard lock(guard);
    const auto phase = status.at("phase").get<std::string>();
    const bool active = phase == "prompt" || phase == "requesting" || phase == "negotiating" ||
                        phase == "selecting" || phase == "active";
    auto it = std::find_if(desktops.begin(), desktops.end(),
                           [&](const auto &s) { return s.at("sid") == status.at("sid"); });
    bool current = desktop.is_object() && desktop.at("sid") == status.at("sid");
    if (active) {
        if (it == desktops.end()) {
            desktops.push_back(status);
            current = true;
        } else
            *it = status;
        if (current)
            desktop = status;
    } else {
        if (it != desktops.end())
            desktops.erase(it);
        if (current || desktops.empty())
            desktop = desktops.empty() ? status : desktops.back();
    }
    // Never select a peer merely because it sent an unsolicited offer.
    // Keep the stop action available while a second, unprivileged Host
    // awaits approval. It must stop both the active stream and the preflight.
    auto shared = std::find_if(desktops.begin(), desktops.end(), [](const auto &d) {
        return d.value("host", false) && d.value("phase", "") == "active";
    });
    if (shared != desktops.end() && !state.sharing.exchange(true))
        ++state.sharingEpoch;
    if (shared == desktops.end())
        state.sharing = false;
    if (active && status.value("host", false))
        clearCodeLocked();
    state.controlling = state.sharing && !shared->value("paused", false) && shared->value("control", false);
    dirty = true;
}
void Frontend::retireDesktop(const std::string &sid) {
    std::lock_guard lock(guard);
    for (auto it = desktops.begin(); it != desktops.end();) {
        if (it->value("sid", "") == sid)
            it = desktops.erase(it);
        else
            ++it;
    }
    if (desktop.is_object() && desktop.value("sid", "") == sid)
        desktop = desktops.empty() ? Json(nullptr) : desktops.back();
    dirty = true;
}
std::optional<Json> Frontend::takeDesktopCommand() {
    std::lock_guard lock(guard);
    if (!trustWithdrawals.empty()) {
        auto peer = trustWithdrawals.extract(trustWithdrawals.begin()).value();
        return Json{{"op", peer.empty() ? "forget-all-trust" : "forget-trust"}, {"owner", device}, {"peer", peer}};
    }
    if (desktopCommands.empty())
        return {};
    auto next = std::move(desktopCommands.front());
    desktopCommands.pop_front();
    return next;
}
void Frontend::selectFile(const std::string &peer) {
    std::lock_guard lock(guard);
    for (auto &s : transfers)
        if (s.at("peer") == peer) {
            transfer = s;
            dirty = true;
            return;
        }
}
void Frontend::settingsResult(const Json &command, const char *status) {
    if (!command.contains("request") || !command.at("request").is_string())
        return;
    const auto &id = command.at("request").get_ref<const std::string &>();
    std::lock_guard lock(guard);
    if (!auth::uuid(id) || device.empty() || !command.contains("owner") || command.at("owner") != device)
        return;
    auto &receipt = command.at("op") == "set-video"          ? videoSave
                    : command.at("op") == "set-download-dir" ? downloadDirSave
                                                             : limitSave;
    receipt = {{"request", id}, {"owner", device}, {"status", status}};
    dirty = true;
}
void Frontend::historyStatus(Json status, bool saveFailed) {
    std::lock_guard lock(guard);
    fileHistory = std::move(status);
    historySaveFailed = saveFailed;
    dirty = true;
}
void Frontend::inboxStatus(Json rows, const std::string &notice) {
    std::lock_guard lock(guard);
    inboxGrants = std::move(rows);
    inboxNotice = notice;
    dirty = true;
}
void Frontend::fileStorage(const char *notice) {
    std::lock_guard lock(guard);
    if (fileSaveNotice != notice) {
        fileSaveNotice = notice;
        dirty = true;
    }
}
void Frontend::fileLimitsStatus(Json limits) {
    std::lock_guard lock(guard);
    fileLimits = std::move(limits);
    dirty = true;
}
void Frontend::fileStatus(Json status) {
    std::lock_guard lock(guard);
    const auto peer = status.value("peer", "");
    const auto phase = status.value("phase", "");
    const bool terminal = phase == "declined" || phase == "cancelled" || phase == "failed" ||
                          phase == "complete" || phase == "auth-failed" || phase == "interrupted";
    auto it =
        std::find_if(transfers.begin(), transfers.end(), [&](const auto &s) { return s.at("peer") == peer; });
    bool current = transfer.is_object() && transfer.value("peer", "") == peer;
    if (terminal) {
        if (it != transfers.end())
            transfers.erase(it);
        if (current || transfers.empty())
            transfer = transfers.empty() ? status : transfers.front();
    } else if (!peer.empty()) {
        bool offered = transfer.is_object() && (transfer.value("phase", "") == "offer" ||
                                                transfer.value("phase", "") == "confirming");
        if (it == transfers.end()) {
            transfers.push_back(status);
            current = !offered;
        } else
            *it = status;
        if (current || ((phase == "offer" || phase == "confirming") && !offered))
            transfer = status;
    }
    dirty = true;
}
void Frontend::discardCommands() {
    std::lock_guard lock(guard);
    commands.clear();
    clearCommandsLocked();
    activePeers.clear();
}
std::optional<Json> Frontend::takeFileCommand() {
    std::lock_guard lock(guard);
    if (commands.empty())
        return {};
    auto msg = std::move(commands.front());
    commands.pop_front();
    return msg;
}
void Frontend::resetRevoke() {
    revokeTarget.clear();
    revokeOwner.clear();
    revokeNonce.clear();
    revokeNotice.clear();
    revokeUntil = {};
}
void Frontend::queueWithdrawalLocked(const std::string &peer) {
    if (permissions.contains(peer) && !trustWithdrawals.contains(""))
        trustWithdrawals.insert(peer);
    if (!inboxGrants.is_array())
        return;
    for (const auto &g : inboxGrants) {
        if (g.at("peer") != peer)
            continue;
        // Only invalidate the exact revision listed, never a subsequent grant.
        if (std::none_of(commands.begin(), commands.end(), [&](const auto &m) {
                return m.value("op", "") == "revoke-inbox" && m.contains("removed") && m.at("removed") == true &&
                       m.at("peer") == peer && m.at("revision") == g.at("revision");
            }))
            commands.push_front({{"op", "revoke-inbox"}, {"owner", device}, {"peer", peer},
                                 {"revision", g.at("revision")}, {"removed", true}});
    }
}
void Frontend::deviceAction(const Json &msg) {
    auto op = msg.at("op").get<std::string>();
    dirty = true;
    if (op == "cancel-revoke") {
        resetRevoke();
        return;
    }
    const auto id = msg.value("peer", "");
    const bool begin = op == "prepare-revoke";
    std::string local, bearer;
    {
        std::lock_guard lock(guard);
        local = device;
        if (!begin)
            bearer = token;
    }
    const bool confirmed = !begin && !revokeNonce.empty() && id == revokeTarget && local == revokeOwner &&
                           msg.value("nonce", "") == revokeNonce && Clock::now() < revokeUntil;
    resetRevoke();
    bool known = !state.quit && !state.logout && state.phase == Phase::online && auth::uuid(id) &&
                 id != local && local == cachedOwner && cachedDevices.is_array() &&
                 std::any_of(cachedDevices.begin(), cachedDevices.end(), [&](const Json &d) {
                     return d.value("id", "") == id && !d.value("local", true);
                 });
    if (!known || (!begin && !confirmed))
        revokeNotice = "stale";
    else if (begin) {
        revokeTarget = id;
        revokeOwner = local;
        revokeNonce = sessionSignal::newId();
        revokeUntil = Clock::now() + 30s;
    } else {
        // No automatic retries for destructive operations, including timeouts.
        try {
            revokeDevice(endpoint, bearer, id);
            revokeNotice = "revoked";
            std::lock_guard lock(guard);
            if (device == local) {
                activePeers.erase(id);
                queueWithdrawalLocked(id);
            }
        } catch (const Failure &) {
            revokeNotice = "unknown";
        }
        invalidate();
    }
    sodium_memzero(bearer.data(), bearer.size());
}
void Frontend::connectCodeAction(const Json &msg) {
    const auto op = msg.at("op").get<std::string>();
    dirty = true;
    std::string local, bearer;
    {
        std::lock_guard lock(guard);
        local = device;
        bearer = token;
    }
    if (state.quit || state.logout || state.phase != Phase::online || local.empty() ||
        msg.value("owner", "") != local || bearer.empty()) {
        sodium_memzero(bearer.data(), bearer.size());
        return;
    }
    try {
        std::string raw;
        if (op == "rotate-connect-code") {
            raw = rotateConnectCode(endpoint, bearer, local);
        } else if (op == "set-allow-code-connect") {
            raw = setAllowCodeConnect(endpoint, bearer, local, msg.at("allow").get<bool>());
        } else {
            sodium_memzero(bearer.data(), bearer.size());
            return;
        }
        auto updated = Json::parse(raw);
        std::lock_guard lock(guard);
        if (device == local) {
            if (updated.contains("connect_code") && updated.at("connect_code").is_string()) {
                if (auto norm = wire::normalizeConnectCode(updated.at("connect_code").get<std::string>()))
                    connectCode = *norm;
            }
            if (updated.contains("allow_code_connect") && updated.at("allow_code_connect").is_boolean())
                allowCodeConnect = updated.at("allow_code_connect").get<bool>();
            connectCodeNotice = "updated";
        }
        invalidate();
    } catch (const std::exception &) {
        std::lock_guard lock(guard);
        if (device == local)
            connectCodeNotice = "failed";
    }
    sodium_memzero(bearer.data(), bearer.size());
}
std::string Frontend::snapshot(unsigned serial) {
    Json result{
        {"v", 1}, {"op", "snapshot"}, {"serial", serial}, {"devices", Json::array()}, {"status", "offline"}};
    result["interactive"] = state.interactive;
    {
        std::lock_guard lock(guard);
        result["proxy"] = proxySnapshotLocked();
        result["captcha"] = captchaSnapshotLocked();
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
        result["serviceMode"] = state.serviceMode;
        result["serviceStatus"] =
            state.serviceMode ? "running" : service::statusLabel(state.serviceStatus.load());
        result["servicePending"] = servicePending;
        if (!serviceError.empty())
            result["serviceError"] = serviceError;
#endif
    }
#ifdef AD_TEST_ORIGIN
    // Only the isolated test harness needs to validate its endpoint.
    result["origin"] = endpoint.origin;
    result["lab"] = true;
#endif
    Phase snapshotPhase;
    {
        std::lock_guard lock(guard);
        snapshotPhase = state.phase.load();
        if (state.upgradeAllowed && state.interactive && upgradeReview && !upgradeReview->decided &&
            upgradeReview->window == windowGeneration && Clock::now() < upgradeReview->until) {
            result["status"] = "review-upgrade";
            result["accountSequence"] = accountSequence;
            result["review"] = {{"device", upgradeReview->id}, {"nonce", upgradeReview->nonce}};
            return result.dump();
        }
        if (adopted && state.interactive && (snapshotPhase == Phase::online || snapshotPhase == Phase::retrying))
            result["adopted"] = true;
        if (state.interactive && (snapshotPhase == Phase::signIn || snapshotPhase == Phase::verify ||
                                  snapshotPhase == Phase::denied || snapshotPhase == Phase::unavailable)) {
            result["accountSequence"] = accountSequence;
            if (state.upgradeAllowed && verificationEmail.empty())
                result["canUpgrade"] = true;
            if (accountIssue != SignInIssue::none)
                result["accountIssue"] = issueName(accountIssue);
            if (!verificationEmail.empty())
                result["verificationEmail"] = verificationEmail;
            auto now = Clock::now();
            if (retryAfter > now)
                result["retrySeconds"] = std::chrono::ceil<std::chrono::seconds>(retryAfter - now).count();
            if (registerCooldownUntil > now)
                result["registerCooldownSeconds"] =
                    std::chrono::ceil<std::chrono::seconds>(registerCooldownUntil - now).count();
        }
    }
    const bool isolated = snapshotPhase == Phase::retrying;
    if (const auto storage = state.renewal.load(); storage != RenewalCommit::clean &&
        (snapshotPhase == Phase::online || isolated))
        result["renewalStorage"] = storage == RenewalCommit::journal ? "pending" : "unsaved";
    switch (snapshotPhase) {
    case Phase::retrying:
    case Phase::online:
        break;
    case Phase::signIn:
        result["status"] = "login";
        return result.dump();
    case Phase::verify:
        result["status"] = "verify";
        return result.dump();
    case Phase::denied:
        result["status"] = "denied";
        return result.dump();
    case Phase::unavailable:
        result["status"] = "unavailable";
        return result.dump();
#ifdef __APPLE__
    case Phase::keychain:
        result["keychainBlocked"] = true;
        result["status"] = "pending";
        return result.dump();
#endif
    case Phase::registering:
    case Phase::authenticating:
    case Phase::starting:
        result["status"] = "pending";
        return result.dump();
    default:
        return result.dump();
    }
    std::string bearer, local;
    {
        std::lock_guard lock(guard);
        bearer = token;
        local = device;
        if (state.interactive && !isolated)
            result["remarkScope"] = remarkScope;
        result["connectCode"] = connectCode;
        result["allowCodeConnect"] = allowCodeConnect;
#ifndef AD_TEST_ORIGIN
        if (state.interactive && !isolated) {
            const auto req = state.loginRequest.load();
            result["loginItem"] = state.serviceMode ? "on" : login::label(state.loginStatus);
            result["loginItemPending"] =
                !state.serviceMode && req != login::Request::idle && req != login::Request::refresh;
            result["loginItemBlocked"] = state.serviceMode || !login::available(state);
        }
#endif
        result["defaultDownloadDir"] = defaultDownloadDir;
        result["autoClipboard"] = autoClipboard;
        result["savedPasswordPeers"] = savedPasswordPeers;
        if (!connectCodeNotice.empty())
            result["connectCodeNotice"] = connectCodeNotice;
        if (state.desktop) {
            result["canView"] = true;
            result["desktop"] = desktop;
            result["desktops"] = desktops;
            result["trusted"] = permissions;
            if (!trustNotice.empty())
                result["trustNotice"] = trustNotice;
            if (!isolated && resources.is_object())
                result["resources"] = resources;
            if (!isolated && video.is_object())
                result["video"] = video;
            if (!isolated && !state.sharing && videoSave.is_object())
                result["videoSave"] = videoSave;
            if (!isolated && access.is_object()) {
                result["access"] = access;
                result["access"]["result"] = accessResponse;
                if (!saveRequest.empty()) {
                    result["access"]["saveRequest"] = saveRequest;
                    result["access"]["saveStatus"] = saveStatus;
                }
                if (serial && !revealed.empty() && !state.sharing) {
                    result["access"]["request"] = codeRequest;
                    result["access"]["digits"] = revealed;
                    clearCodeLocked();
                }
            }
            if (!isolated && takeover.is_object())
                result["takeover"] = takeover;
            if (serial && !hostTransfers.empty()) {
                if (desktop.is_object() && desktop.value("host", false) &&
                    desktop.value("phase", "") == "active" && desktop.value("sid", "") == hostTransfers)
                    result["hostTransfers"] = hostTransfers;
                hostTransfers.clear();
            }
            if (serial && !pasteRequest.empty()) {
                if (Clock::now() < pasteUntil && desktop.is_object() &&
                    desktop.value("phase", "") == "active" && desktop.value("sid", "") == pasteRequest &&
                    !desktop.value("host", true))
                    result["pasteRequest"] = pasteRequest;
                pasteRequest.clear();
            }
        }
        if (filesEnabled) {
            result["canTransfer"] = true;
            if (!isolated && !state.sharing && inboxGrants.is_array()) {
                result["inboxGrants"] = inboxGrants;
                if (!inboxNotice.empty())
                    result["inboxNotice"] = inboxNotice;
            }
            if (!state.sharing && !fileSaveNotice.empty())
                result["fileSaveNotice"] = fileSaveNotice;
            if (!isolated && !state.sharing && fileLimits.is_object())
                result["fileLimits"] = fileLimits;
            if (!isolated && !state.sharing && limitSave.is_object())
                result["limitSave"] = limitSave;
            if (!isolated && downloadDirSave.is_object())
                result["downloadDirSave"] = downloadDirSave;
            if (isolated || state.sharing ||
                std::any_of(transfers.begin(), transfers.end(), [](const auto &entry) {
                    return entry.at("phase") == "offer" || entry.at("phase") == "confirming";
                }))
                historyOpen = false;
            if (historyOpen && fileHistory.is_array()) {
                result["fileHistory"] = fileHistory;
                if (historySaveFailed)
                    result["historySaveFailed"] = true;
            }
            result["transfer"] = transfer;
            result["transfers"] = transfers;
        }
    }
    if (isolated) {
        result["status"] = "retrying";
        result["canStop"] = true;
        sodium_memzero(bearer.data(), bearer.size());
        return result.dump();
    }
    if (state.interactive) {
        if (cachedOwner != local)
            resetRevoke();
        if (!revokeNonce.empty() && (revokeOwner != local || Clock::now() >= revokeUntil))
            resetRevoke();
        if (!revokeNonce.empty())
            result["revoke"] = {{"peer", revokeTarget}, {"nonce", revokeNonce}};
        if (!revokeNotice.empty())
            result["deviceNotice"] = revokeNotice;
    }
    // Progress redraws must neither poll the service nor block behind it.
    if (!listChanged.exchange(false) && cachedOwner == local && cachedDevices.is_array()) {
        result["devices"] = cachedDevices;
        result["status"] = "online";
        sodium_memzero(bearer.data(), bearer.size());
        return result.dump();
    }
    try {
        auto list = Json::parse(getDevices(endpoint, bearer)).at("devices");
        if (!list.is_array())
            throw Failure("invalid list");
        Json devices = Json::array();
        std::set<std::string> peers, mobile, computers, macs, members;
        if (list.size() > 16384)
            throw Failure("oversized device list");
        std::string localCode;
        bool localAllowCode = true;
        for (const auto &item : list) {
            auto name = item.at("name").get<std::string>();
            auto platform = item.at("platform").get<std::string>();
            if (name.size() > 256 || platform.size() > 32)
                throw Failure("invalid name");
            // Older registrations keep the original default until the device re-enrolls.
            if ((platform == "windows" || platform == "macos") &&
                (name == "AnkiDesk Native" || name == "AnkiDesk Native Preview" ||
                 name == "AnkiDesk Community Preview" || name == "AnkiDesk Preview"))
                name = "AnkiDesk";
            const bool isLocal = item.at("id") == local;
            Json view{{"name", name},
                      {"platform", platform},
                      {"online", item.at("online").get<bool>()},
                      {"local", isLocal}};
            if (auto code = item.find("connect_code"); code != item.end() && code->is_string()) {
                if (auto norm = wire::normalizeConnectCode(code->get_ref<const std::string &>())) {
                    if (isLocal)
                        localCode = *norm;
                    else
                        view["codeSuffix"] = norm->substr(norm->size() - 4); // Keep full peer codes out of UI snapshots.
                }
            }
            if (isLocal) {
                localAllowCode = item.value("allow_code_connect", true);
                if (!localCode.empty())
                    view["connectCode"] = localCode;
                view["allowCodeConnect"] = localAllowCode;
            }
            if (filesEnabled || state.desktop || state.interactive) {
                auto id = item.at("id").get<std::string>();
                if (!auth::uuid(id) || !members.insert(id).second)
                    throw Failure("invalid device identifier");
                view["id"] = id;
                if (state.interactive && item.contains("last_seen_at")) {
                    auto seen = item.at("last_seen_at").get<std::string>();
                    if (seen.size() <= 64)
                        view["lastSeen"] = seen;
                }
                if (id != local && item.at("online").get<bool>())
                    peers.insert(id);
                if (platform == "macos")
                    macs.insert(id);
                if (platform == "android")
                    mobile.insert(id);
                if (platform == "macos" || platform == "windows")
                    computers.insert(id);
            }
            devices.push_back(std::move(view));
        }
        if ((filesEnabled || state.desktop || state.interactive) && !members.contains(local))
            throw Failure("device list missing owner");
        if (state.phase == Phase::online) {
            {
                std::lock_guard lock(guard);
                if (device != local) {
                    sodium_memzero(bearer.data(), bearer.size());
                    return result.dump();
                }
                // The REST list contains *all* active account records, even
                // offline devices. Only an intact, owner-matching list may
                // withdraw grants; never use presence or an error as removal.
                if (members.contains(local) && !listChanged && state.phase == Phase::online) {
                    std::set<std::string> missing;
                    for (auto &[peer, grant] : permissions.items())
                        if (!members.contains(peer))
                            missing.insert(peer);
                    if (inboxGrants.is_array())
                        for (const auto &grant : inboxGrants) {
                            auto peer = grant.at("peer").get<std::string>();
                            if (!members.contains(peer))
                                missing.insert(peer);
                        }
                    for (const auto &peer : missing)
                        queueWithdrawalLocked(peer);
                }
                accountPeers = std::move(members);
                activePeers = std::move(peers);
                mobilePeers = std::move(mobile);
                desktopPeers = std::move(computers);
                macPeers = std::move(macs);
                if (!localCode.empty())
                    connectCode = localCode;
                allowCodeConnect = localAllowCode;
            }
            result["connectCode"] = localCode.empty() ? connectCode : localCode;
            result["allowCodeConnect"] = localAllowCode;
            cachedOwner = local;
            if (!revokeNonce.empty() && std::none_of(devices.begin(), devices.end(), [&](const Json &d) {
                    return d.value("id", "") == revokeTarget;
                })) {
                resetRevoke();
                result.erase("revoke");
            }
            cachedDevices = devices;
            result["devices"] = std::move(devices);
            result["status"] = "online";
        }
    } catch (const std::exception &) {
        resetRevoke();
        result.erase("revoke");
        cachedDevices = nullptr;
        {
            std::lock_guard lock(guard);
            activePeers.clear();
        }
        listChanged = true;
        result["status"] = "error";
    }
    sodium_memzero(bearer.data(), bearer.size());
    return result.dump();
}
void Frontend::run() {
    std::unique_ptr<Child> child;
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
    std::unique_ptr<service::ServiceUiServer> pipeServer;
    if (state.serviceMode)
        pipeServer = std::make_unique<service::ServiceUiServer>(state);
#endif
    unsigned serial = 0;
    DevicePages pages;
    bool waiting = false, focus = false, loginPage = false;
    Clock::time_point launched{}, deadline{}, refreshAt{};
    auto last = state.phase.load();
    auto lastLogin = state.loginStatus.load();
    auto lastRequest = state.loginRequest.load();
    while (!done && !state.quit) {
        try {
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
            if (pipeServer) {
                pipeServer->pushStatus(state.phase.load(), state.sharing.load(), state.controlling.load());
                if (pipeServer->takeDetachRequest()) {
                    closeWindow();
                    pages.reset();
                    waiting = false;
                    serial = 0;
                }
            }
            const bool serviceActive = pipeServer != nullptr;
#else
            constexpr bool serviceActive = false;
#endif
            bool closed = !serviceActive && child && child->exited();
#ifndef _WIN32
            // EOF stays readable even if the UI is still tearing down. Retire
            // the channel once any complete buffered replies have been read.
            closed = closed || (child && child->uiChannelClosed());
#endif
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
            const bool uiOpen = serviceActive ? pipeServer->uiAttached() : bool(child);
#else
            const bool uiOpen = bool(child);
#endif
            if (!revokeNonce.empty() &&
                (!uiOpen || closed || state.phase != Phase::online || Clock::now() >= revokeUntil)) {
                resetRevoke();
                dirty = true;
            }
            if (closed) {
                closeWindow();
                child.reset();
                pages.reset();
                report("ui-closed");
            }
            auto now = Clock::now();
            auto open = serviceActive ? std::optional<Clock::time_point>{} : state.windowRequests.take();
#ifdef AD_TEST_ORIGIN
            // A marker may be held open by the Windows test writer for one
            // iteration. Retry on the next tick, never tear down a healthy UI.
            auto consume = [](const char *name) {
                std::error_code ec;
                return fs::remove(name, ec);
            };
            if (consume("open-ui") && !open)
                open = now;
            if (consume("refresh-ui"))
                invalidate();
            if (consume("close-ui")) {
                closeWindow();
                child.reset();
                pages.reset();
                report("ui-closed");
            }
#endif
            if (!uiOpen && !open && (filesEnabled || state.desktop) && state.phase == Phase::online &&
                listChanged && now >= refreshAt) {
                // Keep admission current while Qt is closed. A transfer offer
                // from a newly signed-in device should still reach the user.
                snapshot(0);
                refreshAt = Clock::now() + 2s;
            }
            if (!serviceActive && state.interactive && !child && !open && state.phase == Phase::signIn &&
                serial > 0) {
                state.quit = true;
                break;
            }
            if (!serviceActive && open && child)
                focus = true;
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
            if (serviceActive && pipeServer->takeAttachRequest()) {
                {
                    std::lock_guard lock(guard);
                    historyOpen = false;
                    ++windowGeneration;
                    windowLive = true;
                }
                resetRevoke();
                launched = now;
                serial = 0;
                waiting = false;
                dirty = true;
                focus = false;
                refreshAt = now;
            }
#endif
            if (!serviceActive && open && !child) {
                {
                    std::lock_guard lock(guard);
                    historyOpen = false;
                }
                resetRevoke();
                launched = *open;
                child = std::make_unique<Child>(bin);
                {
                    std::lock_guard lock(guard);
                    ++windowGeneration;
                    windowLive = true;
                }
                serial = 0;
                waiting = false;
                dirty = true;
                focus = false;
                refreshAt = now;
                report("ui-launched " + std::to_string(child->id()));
            }
            auto uiWritable = [&] {
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
                if (serviceActive)
                    return pipeServer->writable();
#endif
                return child && child->writable();
            };
            auto uiSend = [&](std::string msg) {
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
                if (serviceActive) {
                    pipeServer->send(std::move(msg));
                    return;
                }
#endif
                if (child)
                    child->send(std::move(msg));
            };
            auto uiPoll = [&]() -> std::string {
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
                if (serviceActive)
                    return pipeServer->poll();
#endif
                return child ? child->poll() : std::string{};
            };
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
            if (serviceActive && !uiOpen)
                pipeServer->poll(); // Accept connects, attach requests, stop-sharing commands.
#endif
            if (uiOpen) {
                auto phase = state.phase.load();
                if (lastLogin != state.loginStatus || lastRequest != state.loginRequest) {
                    lastLogin = state.loginStatus.load();
                    lastRequest = state.loginRequest.load();
                    dirty = true;
                }
                if (last != phase) {
                    invalidate();
                    last = phase;
                }
                if (waiting && now >= deadline) {
                    report("ui-ack-timeout");
                    throw Failure("UI timeout");
                }
                auto msg = uiPoll();
                if (!msg.empty()) {
                    if (msg.front() != '{') {
                        // Do not echo arbitrary child output (including device data).
                        report("ui-invalid-line " + std::to_string((unsigned char)msg.front()) + " " +
                               std::to_string(msg.size()));
                        throw Failure("invalid UI output");
                    }
                    auto obj = Json::parse(msg, nullptr, false);
                    sodium_memzero(msg.data(), msg.size());
                    if (!obj.is_object())
                        throw Failure("invalid UI input");
                    if (obj.at("v") != 1)
                        throw Failure("version");
                    auto op = obj.at("op").get<std::string>();
                    struct ClearAccess {
                        Json &obj;
                        ~ClearAccess() {
                            for (const auto *name : {"accessValue", "secret", "password"})
                                if (obj.is_object() && obj.contains(name) && obj[name].is_string()) {
                                    auto &v = obj[name].get_ref<std::string &>();
                                    sodium_memzero(v.data(), v.size());
                                }
                        }
                    } clear{obj};
                    if (op == "proxy-test" || op == "proxy-save" || op == "proxy-retry") {
                        if (state.interactive)
                            handleProxyCommand(obj);
                        continue;
                    }
                    if (op == "captcha-challenge" || op == "captcha-verify" || op == "captcha-dismiss") {
                        if (state.interactive)
                            handleCaptchaCommand(obj);
                        continue;
                    }
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
                    if (op == "service-action") {
                        if (state.interactive)
                            handleServiceAction(obj, pipeServer.get());
                        continue;
                    }
#endif
                    if (obj.contains("accessValue") &&
                        (op != "view" && op != "request-takeover" && op != "set-access"))
                        continue;
                    if (state.interactive && op == "upgrade-decision") {
                        std::lock_guard lock(guard);
                        if (state.upgradeAllowed && upgradeReview && !upgradeReview->decided &&
                            state.phase == Phase::authenticating) {
                            auto &review = *upgradeReview;
                            review.decided = true;
                            review.approved = windowLive && review.window == windowGeneration &&
                                obj.size() == 5 && obj.contains("nonce") && obj.at("nonce") == review.nonce &&
                                obj.contains("device") && obj.at("device") == review.id &&
                                obj.contains("approve") && obj.at("approve") == true && Clock::now() < review.until;
                            dirty = true;
                        }
                    } else if (state.interactive && op == "cancel-verification" && obj.size() == 3) {
                        std::lock_guard lock(guard);
                        const auto phase = state.phase.load();
                        if (!pending && !verificationEmail.empty() && obj.at("email") == verificationEmail &&
                            (phase == Phase::verify || phase == Phase::denied ||
                             phase == Phase::unavailable)) {
                            verificationEmail.clear();
                            accountIssue = SignInIssue::none;
                            retryAfter = {};
                            ++accountSequence;
                            state.phase = Phase::signIn;
                        }
                        dirty = true;
                    } else if (state.interactive && (op == "login" || op == "register" || op == "verify" ||
                                                      (state.upgradeAllowed && op == "check-upgrade")) &&
                               obj.size() == 4) {
                        auto phase = state.phase.load();
                        if (phase != Phase::signIn && phase != Phase::verify && phase != Phase::denied &&
                            phase != Phase::unavailable)
                            continue;
                        auto kind = op == "check-upgrade" ? SignIn::Kind::upgrade
                                    : op == "verify"     ? SignIn::Kind::verification
                                    : op == "register" ? SignIn::Kind::registration
                                                       : SignIn::Kind::login;
                        auto &value = obj.at("secret").get_ref<std::string &>();
                        auto request = std::make_unique<SignIn>(
                            kind, obj.at("email").get_ref<const std::string &>(), value);
                        sodium_memzero(value.data(), value.size());
                        auto issue = request->validate();
                        std::lock_guard lock(guard);
                        if (!pending && state.phase == phase) {
                            if (kind == SignIn::Kind::registration && !verifiedCaptchaToken.empty()) {
                                request->captchaToken = std::move(verifiedCaptchaToken);
                                verifiedCaptchaToken.clear();
                            }
                            if (kind == SignIn::Kind::verification
                                    ? verificationEmail.empty() || verificationEmail != request->email
                                    : !verificationEmail.empty()) {
                                issue = SignInIssue::denied;
                            }
                            if (issue != SignInIssue::none) {
                                ++accountSequence;
                                accountIssue = issue;
                                retryAfter = {};
                                state.phase = Phase::denied;
                                dirty = true;
                                continue;
                            }
                            state.phase = kind == SignIn::Kind::registration ? Phase::registering
                                                                             : Phase::authenticating;
                            if (kind == SignIn::Kind::upgrade)
                                upgradeWindow = windowGeneration;
                            pending = std::move(request);
                            dirty = true;
                        }
                    } else if (state.phase == Phase::retrying && op != "frame" && op != "applied" &&
                               op != "device-next") {
                        // Offline controls are subtractive only. Stale authorization
                        // clicks are discarded, never held over for reconnect.
                        std::lock_guard lock(guard);
                        if (op == "logout" && obj.size() == 2) {
                            state.logout = true;
                            if (!state.serviceMode)
                                state.quit = true;
                        }
                        if ((op == "end-view" || op == "select-view") && desktopCommands.size() < 8)
                            desktopCommands.push_back(std::move(obj));
                        if ((op == "pause-file" || op == "cancel-file" || op == "select-file") &&
                            commands.size() < 8)
                            commands.push_back(std::move(obj));
                    } else if (op == "login-item-dialog") {
#ifndef AD_TEST_ORIGIN
                        std::lock_guard lock(guard);
                        if (windowLive && !device.empty() && obj.size() == 4 && obj.value("owner", "") == device &&
                            !state.serviceMode)
                            login::request(state, obj.value("shown", ""));
                        dirty = true;
#endif
                    } else if (state.interactive && state.phase == Phase::online &&
                               (op == "prepare-revoke" || op == "confirm-revoke" || op == "cancel-revoke")) {
                        deviceAction(obj);
                    } else if ((state.interactive || state.desktop) && state.phase == Phase::online &&
                               (op == "rotate-connect-code" || op == "set-allow-code-connect")) {
                        connectCodeAction(obj);
                    } else if (state.desktop && state.phase == Phase::online &&
                               (op == "forget-trust" || op == "forget-all-trust")) {
                        std::lock_guard lock(guard);
                        if (!device.empty() && obj.value("owner", "") == device && !permissions.empty()) {
                            if (op == "forget-all-trust") {
                                trustWithdrawals.clear();
                                trustWithdrawals.insert("");
                            } else {
                                auto peer = obj.value("peer", "");
                                if (permissions.contains(peer) && !trustWithdrawals.contains(""))
                                    trustWithdrawals.insert(peer);
                            }
                        }
                    } else if (state.desktop && state.phase == Phase::online &&
                               (op == "background-fps" || op == "set-video" || op == "set-access" ||
                                op == "rotate-code" || op == "clear-code" ||
                                op == "forget-saved-password" || op == "set-auto-clipboard" ||
#ifdef AD_TEST_ORIGIN
                                op == "test-displays" || op == "test-quality-pressure" ||
                                op == "test-window-state" || op == "test-pulse-loss" ||
#endif
                                op == "clipboard-send" || op == "clipboard-accept" ||
                                op == "clipboard-decline" || op == "clipboard-auto" || op == "select-view" ||
                                op == "view" || op == "allow-view" || op == "allow-control" ||
                                op == "deny-view" || op == "takeover-decision" || op == "request-takeover" ||
                                op == "end-view")) {
                        std::lock_guard lock(guard);
                        if (desktopCommands.size() < 8)
                            desktopCommands.push_back(std::move(obj));
                    } else if (filesEnabled && state.phase == Phase::online && op == "show-history") {
                        std::lock_guard lock(guard);
                        historySaveFailed = false;
                        historyOpen = !state.sharing && obj.contains("owner") && obj["owner"] == device &&
                                      obj.contains("open") && obj["open"] == true;
                        dirty = true;
                    } else if (filesEnabled && state.phase == Phase::online &&
                               (op == "remove-history" || op == "clear-history" || op == "relink-file" ||
                                op == "set-file-limits" || op == "set-download-dir" || op == "select-file" ||
                                op == "send-file" || op == "accept-file" || op == "revoke-inbox" ||
                                op == "cancel-file" || op == "decline-file" || op == "pause-file" ||
                                op == "resume-file" || op == "confirm-path" || op == "discard-file")) {
                        std::lock_guard lock(guard);
                        obj.erase("removed");
                        if (commands.size() < 8) {
                            if (op == "revoke-inbox")
                                commands.push_front(std::move(obj));
                            else
                                commands.push_back(std::move(obj));
                        }
                    } else if (op == "logout" && obj.size() == 2 && state.phase == Phase::online) {
                        state.logout = true;
                        if (!state.serviceMode)
                            state.quit = true;
                    } else if (op == "refresh" && obj.size() == 2)
                        invalidate();
                    else if (op == "device-next" && waiting && obj.size() == 4 &&
                             obj.at("serial") == serial && obj.at("index").is_number_unsigned() &&
                             uiWritable()) {
                        auto index = obj.at("index").get<uint64_t>();
                        if (!index || index > 32805 ||
                            (state.phase != Phase::online && state.phase != Phase::retrying))
                            throw Failure("invalid page credit");
                        uiSend(pages.take(serial, unsigned(index)));
                    } else if ((op == "frame" || (op == "applied" && serial > 1)) && waiting &&
                               obj.size() == 4 && pages.matchesReceipt(obj.at("serial"), obj.at("count"))) {
                        waiting = false;
                        auto ms =
                            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - launched)
                                .count();
                        report("ui-" + op + " " + std::to_string(serial) + " " + std::to_string(ms) + " " +
                               obj.at("count").dump());
                        // A pending screen and a usable login form both have zero devices.
                        // Only report the frame for the login model we actually sent.
                        if (loginPage && op == "frame")
                            report("ui-login-frame " + std::to_string(serial) + " " + std::to_string(ms));
                    } else
                        throw Failure("invalid UI operation");
                }
                if (!waiting && (focus || (now >= refreshAt && dirty.exchange(false)))) {
                    auto payload = Json::parse(snapshot(++serial));
                    loginPage = state.interactive && payload.at("status") == "login";
                    const bool starting = serial == 1 && payload.at("status") == "pending";
                    payload["focus"] = focus;
                    focus = false;
                    uiSend(pages.begin(std::move(payload)));
                    waiting = true;
                    deadline = Clock::now() + 40s;
                    // Do not throttle the first transition out of the startup placeholder.
                    refreshAt = Clock::now() + (starting ? 0ms : 500ms);
                }
            }
        } catch (const std::exception &e) {
            if (dynamic_cast<const Json::exception *>(&e))
                report("ui-invalid-json");
            else if (dynamic_cast<const Failure *>(&e))
                report("ui-invalid-response");
            else
                report("ui-process-error");
            closeWindow();
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
            if (pipeServer)
                pipeServer->resetUi();
#endif
            child.reset();
            pages.reset();
            waiting = false;
            report("ui-unavailable");
        }
#ifndef _WIN32
        if (child && waiting) {
            child->waitForUiReply();
            continue;
        }
#elif !defined(AD_TEST_ORIGIN)
        if (pipeServer) {
            pipeServer->wait(waiting ? 10 : 50);
            continue;
        }
#endif
        // Keep the existing deadlines for IPC and background device-list
        // checks. A local open, focus request or invitation wakes us sooner.
        state.windowRequests.wait(child && waiting ? 10ms : 100ms);
    }
}
#ifdef _WIN32
void Frontend::handleServiceAction(const Json &obj, void *serverPtr) {
#ifdef AD_TEST_ORIGIN
    (void)obj;
    (void)serverPtr;
#else
    const auto action = obj.value("action", "");
    if (action == "refresh") {
        std::lock_guard lock(guard);
        if (!state.serviceMode)
            state.serviceStatus = service::queryStatus(bin);
        else
            state.serviceStatus = ServiceStatus::running;
        serviceError.clear();
        dirty = true;
        return;
    }
    if (action == "uninstall" || action == "update") {
        if (state.serviceMode && serverPtr) {
            auto *srv = static_cast<service::ServiceUiServer *>(serverPtr);
            srv->sendElevate(action);
        }
        return;
    }
    if (action == "install" && !state.serviceMode) {
        {
            std::lock_guard lock(guard);
            if (servicePending)
                return;
            if (serviceWorker.joinable())
                serviceWorker.join();
            servicePending = true;
            serviceError.clear();
            dirty = true;
        }
        serviceWorker = std::thread([this] {
            const auto handoffPath = fs::current_path() / L"migrate.handoff";
            bool hasHandoff = false;
            const auto ph = state.phase.load();
            if (ph == Phase::online || ph == Phase::retrying) {
                state.serviceExportState = 1;
                state.servicePauseSignaling = true;
                for (int i = 0; i < 60 && state.serviceExportState.load() == 1 && !done && !state.quit; ++i)
                    std::this_thread::sleep_for(50ms);
                hasHandoff = (state.serviceExportState.load() == 2);
            }
            std::wstring args = L"--install-service";
            if (hasHandoff)
                args += L" --migrate \"" + handoffPath.wstring() + L"\"";
            unsigned long exitCode = 1;
            const bool ok = service::launchElevated(bin / L"AnkiDesk.exe", args, exitCode);
            if (ok) {
                state.serviceStatus = ServiceStatus::running;
                state.serviceHandoffRequested = true;
                state.quit = true;
                std::lock_guard lock(guard);
                servicePending = false;
                dirty = true;
                return;
            }
            std::error_code ec;
            fs::remove(handoffPath, ec);
            state.serviceExportState = 0;
            state.servicePauseSignaling = false;
            std::lock_guard lock(guard);
            servicePending = false;
            state.serviceStatus = service::queryStatus(bin);
            serviceError = "未能启用系统服务，请确认已授予管理员权限后重试。";
            dirty = true;
        });
    }
#endif
}
#endif
} // namespace ad
