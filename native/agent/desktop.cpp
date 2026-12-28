#include "desktop.hpp"
#include "description_binding.hpp"
#include "proxy_json.hpp"
#include "../session/codec_recovery.hpp"
#include "../session/demand.hpp"
#include "frontend.hpp"
#include "profile.hpp"
#include "session_signal.hpp"
#include <algorithm>
#include <iostream>
using namespace std::chrono_literals;
namespace ad {
using namespace sessionSignal;
static bool flag(wire::View message, unsigned tag) {
    bool seen = false;
    wire::Reader fields(message);
    while (auto f = fields.next())
        if (f->tag == tag) {
            auth::require(!seen && f->type == 0 && f->value <= 1);
            seen = f->value == 1;
        }
    return seen;
}
static std::string optionalText(wire::View message, unsigned tag, size_t maxLen = 256) {
    std::string value;
    wire::Reader fields(message);
    while (auto f = fields.next())
        if (f->tag == tag) {
            auth::require(value.empty() && f->type == 2 && f->bytes.size() <= maxLen);
            value = f->bytes;
        }
    return value;
}
static uint64_t optionalInteger(wire::View message, unsigned tag) {
    uint64_t value = 0;
    bool seen = false;
    wire::Reader fields(message);
    while (auto f = fields.next())
        if (f->tag == tag) {
            auth::require(!seen && f->type == 0);
            value = f->value;
            seen = true;
        }
    return value;
}
static void publishVideoSettings(Frontend &ui, const Identity &id) {
    Json settings{{"height", id.quality.height}, {"fps", id.quality.fps}, {"mode", id.quality.mode}};
#ifdef __APPLE__
    if (id.preferredCodec)
        settings["codec"] = id.preferredCodec;
    if (id.softwareVideo)
        settings["softwareOnly"] = true;
#endif
    ui.videoStatus(std::move(settings));
}
static void publishSavedPasswords(Frontend &ui, const Identity &id) {
    std::vector<std::string> peers;
    peers.reserve(id.savedPasswords.size());
    for (const auto &[peer, secret] : id.savedPasswords)
        if (secret.present())
            peers.push_back(peer);
    ui.savedPasswordsStatus(std::move(peers));
}
static void publishGrants(Frontend &ui, const Identity &id) {
    ui.trustStatus(Json::object());
    publishVideoSettings(ui, id);
    ui.accessStatus({{"configured", id.access.permanent.present()},
                     {"required", id.access.force},
                     {"input", true}});
    ui.preferencesStatus(id.effectiveDownloadDir(), id.autoClipboard);
    publishSavedPasswords(ui, id);
}
DesktopSessions::DesktopSessions(Frontend &view, SessionLink &link, Identity &id, Vault *v)
    : ui(view), socket(link), identity(id), vault(v), local(id.device) {
    publishGrants(ui, identity);
    sampleUsage();
}
DesktopSession::DesktopSession(Frontend &view, SessionLink &link, Identity &id, Vault *v)
    : ui(view), socket(link), identity(id), vault(v), local(id.device) {}
void DesktopSession::clearDeferred() {
    proxy::wipeWorkerJson(deferred);
    deferred = nullptr;
}
void DesktopSession::clearOutput() {
    for (auto &item : output)
        proxy::wipeWorkerJson(item);
    output.clear();
}
DesktopSession::~DesktopSession() {
    if (budget.active && worker)
        worker->cancel();
    worker.reset();
    supplied.clear();
    passwordToRemember.clear();
    retryPassword.clear();
    accountSecret.clear();
    clearDeferred();
    clearOutput();
    if (stage != Stage::idle)
        show("interrupted");
}
bool DesktopSession::peerAllowed() const {
    return crossAccount || !connectCode.empty() || ui.listed(peer);
}
void DesktopSession::updatePeerKind() {
    if (!peerPlatform.empty()) {
        peerMobile = (peerPlatform == "android" || peerPlatform == "ios");
        peerDesktop = (peerPlatform == "macos" || peerPlatform == "windows");
        peerMac = (peerPlatform == "macos");
    } else if (!peer.empty()) {
        peerMobile = ui.mobile(peer);
        peerDesktop = ui.isDesktop(peer);
        peerMac = ui.mac(peer);
    } else {
        peerMobile = false;
        peerDesktop = false;
        peerMac = false;
    }
}
void DesktopSession::show(const char *phase) {
    Json status{{"phase", phase},
                {"sid", sid},
                {"peer", peer},
                {"peerName", peerName},
                {"connectCode", connectCode},
                {"crossAccount", crossAccount},
                {"savedPasswordCleared", savedPasswordCleared},
                {"autoClipboard", identity.autoClipboard},
                {"host", host},
                {"relay", relay},
                {"budgetRelay", budget.active},
                {"relayPending", preferRelay && !budget.active},
                {"relayRetried", relayRetried},
                {"control", canControl || (allowControl && stage == Stage::selecting)},
                {"canRemember", false},
                {"trusted", false},
                {"passwordMode", password},
                {"manualOnly", false},
                {"takeover", false},
                {"paused", paused || pausePending},
                {"switching", false},
                {"backgroundFps", backgroundFps},
                {"qualityMode", profile.independent() ? profile.screenMode() : profile.mode},
                {"requestedCodec", profile.codecs ? control::video::Request::unpack(profile.codecs).prefer : 0},
                {"selectedCodec", negotiatedCodec},
                {"previousCodec", previousCodec},
                {"codecRevision", codecRevision},
                {"codecSwitching", codecSwitching},
                {"displayCount", profile.displays},
                {"holding", holding},
                {"videoDemand", demandSupported},
                {"metrics", stage == Stage::viewing && !holding && !paused ? metrics : Json(nullptr)},
                {"clipboard", clipboard}};
    if (!permissionDeniedKind.empty())
        status["permissionDeniedKind"] = permissionDeniedKind;
    ui.desktopStatus(std::move(status));
}
void DesktopSession::finish(const char *phase, bool notify) {
    if (stage == Stage::idle)
        return;
    // Closing IPC first lets the Host release remotely-owned keys/buttons.
    // The child supervisor bounds shutdown and reaps an unresponsive child.
    // Budget STOP/expiry is a hard media stop, not a graceful IPC drain.
    if (budget.active && worker)
        worker->cancel();
    worker.reset();
    proof.reset();
    supplied.clear();
    passwordToRemember.clear();
    retryPassword.clear();
    accountSecret.clear();
    bindAccountSdp = false;
    clearDeferred();
    stage = Stage::idle;
    clearOutput();
    clipboard = nullptr;
    holding = codecSwitching = false;
    lease.clear();
    path.envelope.key.clear();
    candidates = 0;
    localDescription = remoteDescription = allowControl = canControl = false;
    rememberPassword = usedSavedPassword = false;
    show(phase);
    budget = {};
    std::string id;
    id.swap(sid);
    peer.clear();
    connectCode.clear();
    peerName.clear();
    peerPlatform.clear();
    crossAccount = false;
    savedPasswordCleared = false;
    permissionDeniedKind.clear();
    if (notify)
        socket.send(wire::data(7, wire::data(1, id)));
}
void DesktopSession::workerFailed() {
    if (retryRelay())
        return;
    if ((stage != Stage::selecting && stage != Stage::viewing) || !completedProof || !socket.online()) {
        finish("failed");
        return;
    }
    worker.reset();
    clearOutput();
    stage = Stage::closing;
    deadline = Clock::now() + 750ms;
}
void DesktopSession::command(const Json &msg) {
    auto op = msg.at("op").get<std::string>();
    if (op == "view") {
        if (stage != Stage::idle)
            return;
        if (msg.contains("connectCode") && msg.at("connectCode").is_string()) {
            auto norm = wire::normalizeConnectCode(msg.at("connectCode").get<std::string>());
            if (!norm)
                return;
            connectCode = *norm;
            peer.clear();
        } else {
            auto id = msg.value("peer", "");
            if (!auth::uuid(id) || id == local || !ui.listed(id))
                return;
            peer = id;
            connectCode.clear();
        }
        host = false;
        crossAccount = false;
        savedPasswordCleared = false;
        permissionDeniedKind.clear();
        updatePeerKind();
        if (!peerMobile) {
            profile = identity.quality;
            bool explicitDisplays = false;
            bool explicitLabSize = false;
#ifdef AD_TEST_ORIGIN
            if (msg.contains("height") || msg.contains("fps")) {
                profile = {msg.value("height", 1080u), msg.value("fps", 30u)};
                explicitLabSize = true;
            }
#endif
            if (msg.contains("displays")) {
                profile = {1080,
                           30,
                           control::VideoProfile::fixed,
                           msg.at("displays").get<unsigned>(),
                           0,
                           profile.mode + 1};
                explicitDisplays = true;
            }
            if (!explicitDisplays && !explicitLabSize && profile.displays == 1)
                profile.autoDisplays = true;
            if (!profile.valid())
                return;
        }
        if (msg.contains("accessValue") && msg.at("accessValue").is_string()) {
            const auto &value = msg.at("accessValue").get_ref<const std::string &>();
            if (!value.empty()) {
                if (!AccessSecret::valid(value))
                    return;
                credential = 0;
                supplied.set(value);
                retryPassword.set(value);
                password = true;
                if (msg.value("rememberPassword", false)) {
                    passwordToRemember.set(value);
                    rememberPassword = true;
                }
            }
        }
        sid = newId();
        stage = Stage::lease;
        deadline = Clock::now() + 36s;
#ifdef AD_TEST_ORIGIN
        inputProbe = msg.value("inputProbe", false);
        tamperProof = msg.value("testWrongProof", false);
        forceTls = msg.value("forceTls", false);
        relay = forceTls || msg.value("relay", false);
#else
        relay = false;
#endif
        preferRelay = ui.proxyActive();
        request();
        show("requesting");
        return;
    }
    if (stage == Stage::idle || msg.value("sid", "") != sid ||
        (!peer.empty() && msg.contains("peer") && msg.value("peer", "") != peer))
        return;
    if (op == "end-view" || op == "deny-view") {
        finish("ended");
        return;
    }
    if (stage == Stage::closing)
        return;
#ifdef AD_TEST_ORIGIN
    if (op == "test-displays" && stage == Stage::viewing && worker && !host && profile.displays > 1 &&
        !holding && output.size() < 8) {
        auto mask = msg.at("mask").get<unsigned>();
        if (mask == 512 || mask == 256 || mask < (1u << profile.displays))
            output.push_back({{"op", op}, {"mask", mask}});
        return;
    }
    if (op == "test-quality-pressure" && stage == Stage::viewing && !host && demandSupported &&
        (profile.mode || profile.screenMode()) && worker && output.size() < 8) {
        const auto slot = msg.value("slot", 0u);
        if (slot < profile.displays)
            output.push_back({{"op", op}, {"pressure", msg.at("pressure").get<bool>()}, {"slot", slot}});
        return;
    }
    if (op == "test-pulse-loss" && stage == Stage::viewing && worker && output.size() < 8) {
        output.push_back({{"op", op}, {"loss", msg.at("loss").get<bool>()}});
        return;
    }
#endif
    if (stage == Stage::viewing && worker && !host && demandSupported && output.size() < 8) {
        if (op == "background-fps" && ui.selectedDesktop(sid)) {
            auto fps = msg.at("fps").get<uint64_t>();
            if (control::backgroundRate(fps)) {
                manualBackground = true;
                backgroundFps = unsigned(fps);
                output.push_back({{"op", op}, {"fps", backgroundFps}});
                show("active");
            }
            return;
        }
#ifdef AD_TEST_ORIGIN
        if (op == "test-window-state") {
            auto mode = msg.at("mode").get<std::string>();
            const auto slot = msg.value("slot", 0u);
            if (slot < profile.displays && (mode == "active" || mode == "inactive" || mode == "minimized"))
                output.push_back({{"op", op}, {"mode", mode}, {"slot", slot}});
            return;
        }
#endif
    }
    if (!holding && !paused && !pausePending && !codecSwitching && stage == Stage::viewing && worker &&
        output.size() < 8) {
        if (op == "clipboard-auto" && msg.contains("enabled") && msg.at("enabled").is_boolean()) {
            output.push_back({{"op", "clipboard-auto"}, {"enabled", msg.at("enabled").get<bool>()}});
            return;
        }
        if (ui.selectedDesktop(sid) && clipboard.is_object() && clipboard.value("ready", false)) {
            auto id = msg.value("id", 0u);
            if (op == "clipboard-send" && !clipboard.value("busy", false) && !clipboard.value("id", 0u)) {
                output.push_back({{"op", op}, {"mobile", peerMobile}});
                return;
            }
            if ((op == "clipboard-accept" || op == "clipboard-decline") && id &&
                clipboard.value("id", 0u) == id) {
                output.push_back({{"op", op}, {"id", id}});
                return;
            }
        }
    }
}
void DesktopSession::request() {
    auto target = !connectCode.empty() ? wire::data(6, connectCode) : wire::data(2, peer);
    socket.send(wire::data(3, wire::data(1, sid) + target + wire::number(3, !password) +
                              wire::number(4, 1) + wire::number(7, preferRelay)));
}
bool DesktopSession::retryRelay() {
    if (host || stage != Stage::negotiating || completedProof || proof || relay || preferRelay || relayRetried ||
        !canRequestRelay || !socket.online())
        return false;
    // Carry only the user's authentication choice to a NEW server lease.
    // Account secrets, challenges and handshake transcripts belong to the old ID.
    if (password && !retryPassword.present())
        return false;
    socket.send(wire::data(7, wire::data(1, sid)));
    worker.reset();
    proof.reset();
    clearOutput();
    clearDeferred();
    accountSecret.clear();
    lease.clear();
    path.envelope.key.clear();
    challenge.clear();
    mine.clear();
    theirs.clear();
    bindAccountSdp = verifiedOffer = localDescription = remoteDescription = false;
    candidates = 0;
    if (password) {
        auto raw = retryPassword.get();
        supplied.set({reinterpret_cast<const char *>(raw.data()), raw.size()});
    }
    ui.retireDesktop(sid);
    sid = newId();
    relayRetried = preferRelay = true;
    canRequestRelay = false;
    budget = {};
    stage = Stage::lease;
    deadline = Clock::now() + 36s;
    // Let the old host worker close and the incoming-invite debounce elapse.
    relayRequestPending = true;
    relayRequestAt = Clock::now() + 1100ms;
    show("requesting");
    return true;
}
void DesktopSession::accept() {
    if (password && identity.access.locked(Clock::now())) {
        socket.send(wire::decline(sid));
        finish("locked", false);
        return;
    }
#ifdef AD_TEST_ORIGIN
    inputProbe = true;
#endif
    allowControl = true;
    challenge = (!crossAccount && trust::present(remoteKey)) ? trust::challenge() : std::string{};
    stage = Stage::lease;
    deadline = Clock::now() + 10s;
    auto approval = wire::data(1, sid) + wire::number(2, 1) + wire::number(4, !password);
    if (!challenge.empty())
        approval += wire::data(5, challenge);
    socket.send(wire::data(4, approval));
    show("negotiating");
}
void DesktopSession::start(wire::View grant) {
    auth::require(stage == Stage::lease && !worker);
    wire::Reader fields(grant);
    wire::View initialRelay;
    while (auto f = fields.next())
        if (f->tag == 4)
            auth::require(f->type == 0 && f->value == 0);
        else if (f->tag == 13) {
            auth::require(f->type == 2 && initialRelay.empty() && !f->bytes.empty());
            initialRelay = f->bytes;
        }
    canRequestRelay = !host && flag(grant, 11);
    if (!initialRelay.empty()) {
        relayBudget::Update u(initialRelay);
        // A direct controller may receive this because the target advertised
        // relay_required. Only SessionReady can establish the initial grant.
        auth::require(u.session == sid);
        if (u.state != 1) {
            finish("relay-denied");
            return;
        }
        auth::require(budget.accept(u, true, !host, relayBudget::continuousMs(), relayBudget::unixMs()));
        relay = true;
    } else if (preferRelay || ui.proxyActive()) {
#ifdef AD_TEST_ORIGIN
        // The isolated TURN lab predates budget grants.
        if (ui.lanTest()) {
#endif
            finish("relay-denied");
            return;
#ifdef AD_TEST_ORIGIN
        }
#endif
    }
    auto peerDeviceId = optionalText(grant, 8, 64);
    auto peerDeviceName = optionalText(grant, 9, 256);
    auto peerPlatformStr = optionalText(grant, 10, 32);
    if (peer.empty()) {
        auth::require(auth::uuid(peerDeviceId) && peerDeviceId != local);
        peer = peerDeviceId;
    }
    if (!peerDeviceName.empty())
        peerName = peerDeviceName;
    if (!peerPlatformStr.empty())
        peerPlatform = peerPlatformStr;
    if (!host && !connectCode.empty())
        crossAccount = !ui.inAccount(peer);
    auth::require(peerAllowed());
    updatePeerKind();
    if (!host && peerMobile)
        profile.autoDisplays = false;

    auto nonce = trust::optionalField(grant, 6, 32);
    if (host)
        auth::require(nonce == challenge);
    else
        challenge = nonce;
    lease.read(grant);
    auto secret = trust::optionalField(grant, 3, 32);
    if (secret.empty() && !host && !password) {
        if (!usedSavedPassword) {
            if (auto it = identity.savedPasswords.find(peer);
                it != identity.savedPasswords.end() && it->second.present()) {
                // Probe ended cleanly; silently retry with the stored password.
                socket.send(wire::data(7, wire::data(1, sid)));
                lease.clear();
                path.envelope.key.clear();
                challenge.clear();
                accountSecret.clear();
                bindAccountSdp = false;
                auto saved = it->second.get();
                supplied.set({reinterpret_cast<const char *>(saved.data()), saved.size()});
                retryPassword.set({reinterpret_cast<const char *>(saved.data()), saved.size()});
                password = true;
                credential = 0;
                usedSavedPassword = true;
                ui.retireDesktop(sid);
                sid = newId();
                stage = Stage::lease;
                deadline = Clock::now() + 36s;
                budget = {};
                relay = false;
                request();
                show("requesting");
                return;
            }
        }
        finish("password-required");
        return;
    }
    if (!password && secret.empty()) {
        auth::require(host);
        password = true;
    }
    auth::require(password == secret.empty());
    if (host && password) {
        const auto now = Clock::now();
        const auto &access = identity.access;
        if (access.locked(now) || !access.permanent.present()) {
            finish(access.locked(now) ? "locked" : "password-required");
            return;
        }
        allowControl = true;
    }
    if (!password) {
        std::copy(secret.begin(), secret.end(), accountSecret.data.begin());
        sodium_memzero(secret.data(), secret.size());
    }
    // Cross-account connections must not mix distinct user IDs in SDP binding.
    bindAccountSdp = !password && challenge.empty() && peerDesktop && !crossAccount;
    bool loopback = false;
#ifdef AD_TEST_ORIGIN
    loopback = !ui.lanTest();
#endif
    Json ice = Json::array();
    proxy::WipeWorkerJson wipeIce{ice};
    const bool useProxy = ui.proxyActive();
    if (budget.active) {
        // Initial relay credentials are scoped to the embedded grant. Never
        // combine them with a previously successful direct session.
        ice = servers(initialRelay, useProxy ? 3 : 2, false, 7);
        if (!useProxy)
            for (auto &entry : servers(initialRelay, 3, false, 7))
                ice.push_back(std::move(entry));
        auth::require(!ice.empty());
    } else {
        ice = servers(grant, 1, false);
#ifdef AD_TEST_ORIGIN
        // Preserve explicit isolated lab routes, without broadening production.
        if (loopback || forceTls || relay || useProxy) {
            ice = Json::array();
            auto tlsIce = servers(grant, 3, loopback);
            proxy::WipeWorkerJson wipeTls{tlsIce};
            if (useProxy && !tlsIce.empty()) {
                relay = true;
                ice.push_back(std::move(tlsIce.front()));
            } else {
                for (auto &entry : servers(grant, 2, loopback))
                    ice.push_back(std::move(entry));
                if (!loopback)
                    for (auto &entry : tlsIce)
                        ice.push_back(std::move(entry));
            }
        }
#endif
    }
#ifdef AD_TEST_ORIGIN
    const bool routeProbe = !relay && !useProxy && peerDesktop && (loopback || (ui.lanTest() && inputProbe)) &&
                            std::filesystem::is_regular_file("route-probe");
    const bool tlsProbe = routeProbe && std::filesystem::is_regular_file("route-probe-tls");
    const bool mixed = loopback && !relay && !useProxy && !routeProbe && peerDesktop &&
                       std::filesystem::is_regular_file("mixed-lab-ice");
    if (mixed) {
        auto secure = servers(grant, 3, true);
        proxy::WipeWorkerJson wipeSecure{secure};
        auth::require(ice.size() == 1 && secure.size() == 1);
        ice.push_back(std::move(secure.front()));
    }
    if (routeProbe && !tlsProbe)
        ice = servers(grant, 2, loopback);
    if (!budget.active && (forceTls || tlsProbe)) {
        ice = servers(grant, 3, loopback);
        auth::require(ice.size() == 1);
    }
#endif
    auth::require(!relay || !ice.empty());
    Json init{{"op", "start-view"}, {"sid", sid},     {"local", local},        {"peer", peer},
              {"host", host},       {"relay", relay}, {"ice", std::move(ice)}, {"loopback", loopback}};
    proxy::WipeWorkerJson wipeInit{init};
#ifdef AD_TEST_ORIGIN
    init["inputProbe"] = inputProbe;
    if (inputProbe && ui.lanTest() && (peerDesktop || peerMobile))
        init["displayFixture"] = true;
    if (routeProbe) {
        auth::require(init.at("ice").size() == 1);
        init["routeProbe"] = true;
    }
    if (mixed)
        init["mixedLabIce"] = true;
    if (!budget.active && (forceTls || tlsProbe || mixed || (useProxy && relay)))
        init["labTurnCA"] = std::filesystem::absolute("ca.pem").string();
#endif
    init["budgetRelay"] = budget.active;
    init["restartIce"] = relayBudget::workerRestart(budget.active, false);
    if (budget.active)
        init["maxTotalVideoBps"] = 5000000;
    init["mobile"] = peerMobile;
    init["peerMac"] = peerMac;
    init["autoClipboard"] = identity.autoClipboard;
    if (!host)
        profile.restartIce = relayBudget::desktopRestart(
            peerDesktop, peerMobile, budget.active || (lease.present() && !challenge.empty()));
#ifdef __APPLE__
    macVideo = peerMac && (host || profile.displays == 1);
#ifdef AD_TEST_ORIGIN
    if (loopback && std::filesystem::is_regular_file("dc-transport-fixture"))
        macVideo = false;
#endif
    init["macVideo"] = macVideo;
    preferredCodec = identity.preferredCodec;
    softwareVideo = identity.softwareVideo;
#endif
    init["requestedDisplays"] = profile.displays;
    if (!host && profile.displays > 1 && identity.displayModes.contains(peer))
        init["displayMode"] = identity.displayModes.at(peer);
    init["maxHeight"] = profile.height;
    init["maxFps"] = profile.fps;
    init["releaseOutbound"] = false;
    init["trustedIncoming"] = false;
    init["accessPrompt"] = false;
    init["allowControl"] = host && allowControl;
#ifdef _WIN32
    if (host)
        init["peerName"] = peerName;
#endif
    // Always defer Host worker launch until the remote offer arrives so probes
    // never spawn a capture process or charge an attempt prematurely.
    if (host)
        deferred = std::move(init);
    else
        launch(init);
    stage = Stage::negotiating;
    deadline = Clock::now() + 28s;
    show("negotiating");
}
void DesktopSession::launch(Json &init) {
    proxy::WipeWorkerJson wipeInit{init};
    auth::require(!worker && peerAllowed());
    auth::require(!budget.expired(relayBudget::continuousMs(), relayBudget::unixMs()));
    if (init.contains("ice") && init["ice"].is_array() && !init["ice"].empty()) {
        const auto &last = init["ice"].back();
        if (last.is_object() && last.contains("url") && last["url"].is_string()) {
            const auto &url = last["url"].get_ref<const std::string &>();
            if (url.starts_with("turns:")) {
                const auto q = url.find('?');
                const std::string target = "https://" + url.substr(6, q == std::string::npos ? std::string::npos : q - 6);
                auto wp = ui.resolveProxy(target);
                if (wp.active())
                    init["proxy"] = proxy::toJson(wp);
            }
        }
    }
#ifdef _WIN32
    if (host && ui.serviceMode())
        init["serviceHost"] = true;
    worker = std::make_unique<Child>(executableDirectory(), host ? ChildKind::host : ChildKind::viewer,
                                     (!host && ui.serviceMode()) ? ui.uiSessionId() : 0xFFFFFFFFu);
#else
    worker = std::make_unique<Child>(executableDirectory(), host ? ChildKind::host : ChildKind::viewer);
#endif
    std::string wire = init.dump();
    worker->send(std::move(wire));
    proxy::wipeString(wire);
    std::cout << (host ? "host-worker " : "viewer-worker ") << worker->id() << std::endl;
}
void DesktopSession::relayUpdate(wire::View body) {
    // Fresh GRANTED frames must never convert an established direct session.
    if (!budget.active)
        return;
    relayBudget::Update u(body);
    auth::require(u.session == sid);
    if (budget.expired(relayBudget::continuousMs(), relayBudget::unixMs())) {
        finish("relay-expired");
        return;
    }
    if (budget.terminal(u)) {
        finish(u.state == 3 ? "relay-stopped" : "relay-denied");
        return;
    }
    if (!budget.accept(u, false, !host, relayBudget::continuousMs(), relayBudget::unixMs()))
        return;
    relayRenewPending = false;
    auto next = servers(body, ui.proxyActive() ? 3 : 2, false, 7);
    proxy::WipeWorkerJson wipeNext{next};
    if (!ui.proxyActive())
        for (auto &entry : servers(body, 3, false, 7))
            next.push_back(std::move(entry));
    bool hasIce = false;
    wire::Reader fields(body);
    while (auto f = fields.next())
        hasIce = hasIce || f->tag == 7;
    auth::require(!hasIce || !next.empty());
    if (next.empty())
        return; // Renewal without rotation keeps current credentials.
    if (deferred.is_object()) {
        proxy::wipeWorkerJson(deferred["ice"]);
        deferred["ice"] = std::move(next);
    } else {
        auth::require(worker && output.size() < 16);
        Json update{{"op", "relay-update"}, {"ice", std::move(next)}};
        proxy::WipeWorkerJson wipeUpdate{update};
        // Superseded rotations must not remain queued with live passwords.
        for (auto it = output.begin(); it != output.end();) {
            if (it->value("op", "") == "relay-update") {
                proxy::wipeWorkerJson(*it);
                it = output.erase(it);
            } else
                ++it;
        }
        output.push_front(std::move(update));
    }
}
void DesktopSession::prove(const Json &msg) {
    auth::require(stage == Stage::negotiating && remoteDescription && localDescription && !completedProof &&
                  socket.online() && peerAllowed() && (!host || challenge.empty() || verifiedOffer));
    auto &access = identity.access;
    std::string packet;
    if (msg.at("op") == "proof") {
        const auto &hex = msg.at("value").get_ref<const std::string &>();
        auth::require(!hex.empty() && hex.size() <= 16384 && hex.size() % 2 == 0);
        packet.resize(hex.size() / 2);
        auth::require(sodium_hex2bin(reinterpret_cast<unsigned char *>(packet.data()), packet.size(),
                                     hex.data(), hex.size(), nullptr, nullptr, nullptr) == 0);
    } else
        auth::require(!host && !proof);
    Json reply{{"op", "proof"}, {"sid", sid}};
    std::string frame;
    if (!proof) {
        auth::require(host != packet.empty());
        auth::Binding binding(auth::Binding::Purpose::desktop, sid, host ? peer : local, host ? local : peer,
                              host ? theirs : mine, host ? mine : theirs);
        auto role = host ? auth::Role::responder : auth::Role::initiator;
        if (password) {
            if (host) {
                auto now = Clock::now();
                auth::require(!access.locked(now));
                credential = control::credentialKind(packet);
                auth::require(credential == 0 && access.permanent.present());
                access.charge(now);
            }
            auto secret = host ? access.permanent.get() : supplied.get();
            proof = std::make_unique<control::Handshake>(role, std::move(binding), secret, 0);
            supplied.clear();
        } else
            proof = std::make_unique<control::Handshake>(role, std::move(binding), accountSecret);
        if (host) {
            auto options = control::associated(control::body(packet, 1));
            if (!peerMobile || !options.empty()) {
                profile = control::VideoProfile::parse(control::raw(options));
                if (peerMobile)
                    auth::require(profile.autoDisplays || (profile.displays > 1 && !profile.independent()));
                else
                    auth::require(profile.displays == 1 || peerDesktop || profile.autoDisplays);
            }
            // Kotlin peers do not negotiate the desktop proof extension.
            // Their budget relay restarts remain inside the media channel.
            profile.restartIce = relayBudget::desktopRestart(peerDesktop, peerMobile, profile.restartIce);
        }
        std::string response;
        if (host) {
            const unsigned hostDisplays = std::clamp<unsigned>(msg.value("hostDisplays", 1u), 1u, 3u);
            if (profile.autoDisplays && hostDisplays >= 2 && hostDisplays <= 3) {
                const unsigned policy = peerMobile ? 0u : (profile.mode + 1);
                profile.displays = hostDisplays;
                profile.displayPolicy = policy;
                profile.height = 1080;
                profile.fps = 30;
                profile.mode = control::VideoProfile::fixed;
                profile.codecs = 0;
                profile.autoDisplays = false;
                commonCodecs = 0;
                negotiatedCodec = 0;
                response = control::VideoProfile::autoDisplayAnswer(profile.displays, profile.displayPolicy);
            } else {
                profile.autoDisplays = false;
                if (profile.independent())
                    response = profile.displayAnswer();
                if (macVideo && profile.displays == 1) {
                    auto caps = control::video::Capabilities::unpack(msg.at("videoCaps").get<uint64_t>())
                                    .restricted(softwareVideo);
                    if (profile.codecs) {
                        auto request = control::video::Request::unpack(profile.codecs);
                        commonCodecs = request.decoder.mask & caps.mask;
                        negotiatedCodec = control::video::select(request, caps);
                        response = control::video::answer(caps);
                    } else
                        auth::require(!softwareVideo);
                } else
                    auth::require(!profile.codecs);
            }
            if (profile.restartIce) {
                auth::require(budget.active || (lease.present() && verifiedOffer && peerDesktop));
                response += wire::number(8, 1);
            }
        } else {
            if (macVideo && profile.displays == 1) {
                auto caps = control::video::Capabilities::unpack(msg.at("videoCaps").get<uint64_t>())
                                .restricted(softwareVideo);
                profile.codecs = control::video::Request{caps, preferredCodec, softwareVideo}.pack();
            } else
                auth::require(!profile.codecs);
        }
        frame = host ? proof->serverHello(packet, response)
                     : proof->clientHello(!peerMobile, profile.encode());
    } else {
        auth::require(!packet.empty());
        if (host) {
            proof->verifyClient(packet);
            if (password)
                access.passed();
        } else {
            frame = proof->clientProof(packet);
            auto answer = control::raw(control::associated(control::body(packet, 2)));
            if (profile.restartIce) {
                const auto echo = wire::number(8, 1);
                auth::require(answer.ends_with(echo));
                answer.remove_suffix(echo.size());
                if (!profile.independent() && !profile.codecs && !profile.autoDisplays)
                    auth::require(answer.empty());
            }
            if (profile.autoDisplays && !answer.empty() &&
                answer.find("AnkiDesk/display-rate/1") != answer.npos) {
                auto [disp, pol] = control::VideoProfile::parseDisplayAnswer(answer);
                profile.displays = disp;
                profile.displayPolicy = pol;
                profile.height = 1080;
                profile.fps = 30;
                profile.mode = control::VideoProfile::fixed;
                profile.codecs = 0;
                profile.autoDisplays = false;
                commonCodecs = 0;
                negotiatedCodec = 0;
            } else {
                profile.autoDisplays = false;
                if (profile.independent())
                    auth::require(answer == profile.displayAnswer());
                if (profile.codecs) {
                    auto caps = control::video::readAnswer(answer);
                    auto request = control::video::Request::unpack(profile.codecs);
                    commonCodecs = request.decoder.mask & caps.mask;
                    negotiatedCodec = control::video::select(request, caps);
                }
            }
            if (rememberPassword && passwordToRemember.present() && vault && auth::uuid(peer)) {
                auto raw = passwordToRemember.get();
                try {
                    vault->savePeerPassword(identity, peer,
                                            {reinterpret_cast<const char *>(raw.data()), raw.size()});
                    publishSavedPasswords(ui, identity);
                } catch (const std::exception &) {
                }
                passwordToRemember.clear();
                rememberPassword = false;
            }
        }
        completedProof = true;
        retryPassword.clear();
        reply["pulse"] = proof->pulseRequested();
        reply["restartIce"] = relayBudget::workerRestart(budget.active, profile.restartIce);
        if (profile.restartIce) {
            proof->takePathKey(path.envelope.key);
        }
        reply["maxHeight"] = profile.height;
        reply["maxFps"] = profile.fps;
        reply["qualityMode"] = profile.mode;
        reply["selectedCodec"] = negotiatedCodec;
        reply["commonCodecs"] = commonCodecs;
        reply["displays"] = profile.displays;
        reply["displayPolicy"] = profile.displayPolicy;
        reply["input"] = host && allowControl;
        proof.reset();
    }
    if (!frame.empty()) {
        std::string hex(frame.size() * 2 + 1, 0);
        sodium_bin2hex(hex.data(), hex.size(), reinterpret_cast<const unsigned char *>(frame.data()),
                       frame.size());
        hex.pop_back();
        reply["value"] = std::move(hex);
    }
    reply["done"] = completedProof;
    output.push_front(std::move(reply));
}
void DesktopSession::handle(const Json &m) {
    auto op = m.at("op").get<std::string>();
    if (op == "sdp") {
        auth::require(stage == Stage::negotiating && !localDescription);
        auto sdp = m.at("value").get<std::string>();
        mine = auth::dataFingerprint(sdp);
        if (bindAccountSdp) {
            description::Binding binding(accountSecret, identity.user, host ? peer : local, host ? local : peer, sid);
            sdp = binding.seal(host ? description::Direction::answer : description::Direction::offer, sdp);
        }
        auto body = wire::data(1, sid) + wire::number(2, host ? 2 : 1) + wire::data(3, sdp);
        if (!host && !challenge.empty()) {
            auto signature = trust::sign(identity.seed,
                                         trust::transcript(identity.user, local, peer, sid, challenge, sdp));
            body += wire::data(4, signature);
#ifdef AD_TEST_ORIGIN
            if (tamperProof)
                body.back() ^= 1;
#endif
        }
        socket.send(wire::data(5, body));
        localDescription = true;
    } else if (op == "proof" || op == "proof-start") {
        prove(m);
    } else if (op == "verified") {
        auth::require(completedProof && stage == Stage::negotiating && remoteDescription && localDescription);
        stage = Stage::selecting;
        deadline = Clock::now() + 55s;
        relay = m.at("relay").get<bool>();
        auth::require(!budget.active || relay);
#ifndef AD_TEST_ORIGIN
        auth::require(relay == budget.active);
#endif
        show("selecting");
        std::cout << "view-verified" << std::endl;
    } else if (op == "active") {
        auth::require(stage == Stage::selecting);
        canControl = m.value("control", false);
        canPause = host && m.value("canPause", false);
        demandSupported = !host && m.value("videoDemand", false);
        auth::require(!host || !canControl || allowControl);
        stage = Stage::viewing;
        deadline = Clock::time_point::max();
        show("active");
        std::cout << "view-active" << std::endl;
    } else if (op == "handoff-paused" || op == "handoff-resumed") {
        auth::require(host && canPause && stage == Stage::viewing);
        if (op == "handoff-paused") {
            auth::require(pausePending && !paused);
            pausePending = false;
            paused = true;
        } else {
            auth::require(resumePending && paused);
            paused = resumePending = false;
        }
        show("active");
        std::cout << op << std::endl;
    } else if (op == "selected-path") {
        auth::require((stage == Stage::selecting || stage == Stage::viewing) && completedProof &&
                      worker && (budget.active || path.envelope.enabled()) && !holding);
        const bool observed = m.at("relay").get<bool>();
        auth::require(!budget.active || observed);
#ifndef AD_TEST_ORIGIN
        auth::require(observed == budget.active);
#endif
        if (relay != observed) {
            relay = observed;
            if (stage == Stage::viewing)
                show("active");
        }
    } else if (op == "ice-description") {
        auth::require(stage == Stage::viewing && completedProof && holding && !codecSwitching &&
                      (budget.active || lease.present()) && path.envelope.enabled() && !pausePending &&
                      !paused && !resumePending);
        const auto &sdp = m.at("value").get_ref<const std::string &>();
        auth::require(auth::scopedFingerprint(sdp, profile.displays) == mine);
        path.publish(sid, host, sdp);
        std::cout << (host ? "ice-offer-ready" : "ice-answer-ready") << std::endl;
    } else if (op == "transport-hold" || op == "transport-back") {
        auth::require(stage == Stage::viewing && holding != (op == "transport-hold"));
        holding = op == "transport-hold";
        path.resetHold(Clock::now());
        std::erase_if(output, [](const Json &cmd) { return cmd.value("op", "") == "restart-ice"; });
        if (m.contains("relay")) {
            auth::require(!holding && (path.envelope.enabled() || (budget.active && peerMobile)));
            relay = m.at("relay").get<bool>();
            auth::require(!budget.active || relay);
            std::cout << "ice-path-confirmed " << (relay ? "relay" : "direct") << std::endl;
        }
        metrics = nullptr;
        if (holding)
            std::erase_if(output, [](const Json &cmd) {
                return cmd.value("op", "").starts_with("clipboard-") &&
                       cmd.value("op", "") != "clipboard-focus" &&
                       cmd.value("op", "") != "clipboard-auto";
            });
        show("active");
        std::cout << op << std::endl;
    } else if (op == "display-mode") {
        auth::require(!host && stage == Stage::viewing && profile.displays > 1 &&
                      m.at("mode").is_number_unsigned() && m.at("mode") <= 2);
        auto mode = m.at("mode").get<unsigned>();
        auto &history = identity.displayModes;
        if (vault && (!history.contains(peer) || history.at(peer) != mode)) {
            auto old = history;
            if (!history.contains(peer) && history.size() >= 64)
                history.erase(history.begin());
            history[peer] = mode;
            try {
                vault->save(identity);
            } catch (...) {
                history = std::move(old);
            }
        }
    } else if (op == "paste-request") {
        auth::require(stage == Stage::viewing && !host);
        if (socket.online() && !holding)
            ui.requestPaste(sid);
    } else if (op == "drop-files") {
        auth::require(stage == Stage::viewing && !host);
        if (socket.online() && !holding && m.contains("paths") && m.at("paths").is_array()) {
            const auto &arr = m.at("paths");
            if (!arr.empty() && arr.size() <= 64) {
                std::vector<std::string> paths;
                size_t total = 0;
                bool ok = true;
                for (const auto &item : arr) {
                    if (!item.is_string()) {
                        ok = false;
                        break;
                    }
                    auto s = item.get<std::string>();
                    if (s.empty() || s.size() >= 4096 || s.find('\0') != s.npos) {
                        ok = false;
                        break;
                    }
                    total += s.size();
                    paths.push_back(std::move(s));
                }
                if (ok && total <= 10000)
                    ui.enqueueDirectFileSend(local, peer, paths);
            }
        }
    } else if (op == "focused") {
        auth::require(stage == Stage::viewing && !host);
        ui.selectDesktop(sid);
#ifdef AD_TEST_ORIGIN
        std::cout << "viewer-focused " << worker->id() << std::endl;
    } else if (op == "test-screen-input") {
        auth::require(host && stage == Stage::viewing && profile.displays > 1 && inputProbe &&
                      m.at("target").get<unsigned>() < profile.displays);
        std::cout << "display-input " << m.at("serial").get<unsigned>() << " "
                  << m.at("target").get<unsigned>() << std::endl;
    } else if (op == "test-displays") {
        auth::require(stage == Stage::viewing && profile.displays > 1);
        if (!host)
            std::cout << "display-windows " << m.at("serial").get<unsigned>() << " "
                      << m.at("windows").get<unsigned>() << " " << m.at("joined").get<bool>() << std::endl;
        if (!host)
            std::cout << "display-clock " << m.at("serial").get<unsigned>() << " "
                      << m.at("micros").get<uint64_t>() << " " << m.at("counts").dump() << std::endl;
#ifdef _WIN32
        if (!host && m.contains("paths")) {
            const auto &paths = m.at("paths");
            auth::require(paths.is_array() && paths.size() == profile.displays);
            for (auto &item : paths)
                auth::require(item.is_number_unsigned() && item <= 3);
            std::cout << "display-paths " << m.at("serial").get<unsigned>() << " " << paths.dump()
                      << std::endl;
        }
#endif
        if (m.contains("sizes"))
            std::cout << "display-sizes " << m.at("serial").get<unsigned>() << " " << m.at("sizes").dump()
                      << std::endl;
        if (m.contains("rates"))
            std::cout << "display-rates " << m.at("serial").get<unsigned>() << " " << m.at("rates").dump()
                      << std::endl;
        std::cout << "display-sample " << m.at("mask").get<unsigned>() << " "
                  << m.at("serial").get<unsigned>() << " " << m.at("counts").dump() << std::endl;
    } else if (op == "quality-step") {
        auth::require(stage == Stage::viewing && host && profile.mode);
        std::cout << "quality-step " << m.at("height").get<unsigned>() << " " << m.at("fps").get<unsigned>()
                  << " " << m.at("kbps").get<unsigned>() << std::endl;
    } else if (op == "host-rate") {
        auth::require(stage == Stage::viewing && host);
        std::cout << "host-rate " << m.at("fps").get<unsigned>() << std::endl;
    } else if (op == "test-dc-unit") {
        auth::require(stage == Stage::viewing && !host && !ui.lanTest());
        std::cout << "dc-unit " << m.at("count").get<unsigned>() << std::endl;
    } else if (op == "input-probe") {
        auth::require(stage == Stage::viewing && host && inputProbe);
        if (auto parts = m.value("commitParts", 0u)) {
            auth::require(ui.lanTest() && peerDesktop && parts == 9);
            std::cout << "view-input-commit 32768 " << parts << std::endl;
        }
        std::cout << "view-input-fixture" << std::endl;
#endif
    } else if (op == "codec-switching" || op == "codec-recovered") {
        auth::require(macVideo && profile.displays == 1 && negotiatedCodec && commonCodecs &&
                      completedProof && (stage == Stage::viewing || stage == Stage::selecting) &&
                      codecRevision < 2 && m.at("revision") == codecRevision + 1 &&
                      m.at("previous") == negotiatedCodec);
        auto next = control::video::alternative(negotiatedCodec, commonCodecs);
        auth::require(next && m.at("selected") == next && codecSwitching == (op == "codec-recovered"));
        codecSwitching = !codecSwitching;
        if (codecSwitching) {
            metrics = clipboard = nullptr;
            std::erase_if(output, [](const Json &cmd) {
                auto name = cmd.value("op", "");
                return name.starts_with("clipboard-") && name != "clipboard-focus" &&
                       name != "clipboard-auto";
            });
            show(stage == Stage::viewing ? "active" : "selecting");
            return;
        }
        previousCodec = negotiatedCodec;
        negotiatedCodec = next;
        ++codecRevision;
        metrics = nullptr;
        if (stage == Stage::viewing)
            show("active");
#ifdef AD_TEST_ORIGIN
        std::cout << "codec-recovered " << codecRevision << " " << previousCodec << " " << next << std::endl;
#endif
    } else if (op == "display-stats") {
        if (stage != Stage::viewing || profile.displays < 2 || holding || paused || pausePending)
            return;
        try {
            auto limit = (1u << profile.displays) - 1;
            auto valid = [](const Json &n, unsigned max) { return n.is_number_unsigned() && n <= max; };
            if (!valid(m.at("mask"), limit) || !valid(m.at("hidden"), limit))
                return;
            auto mask = m.at("mask").get<unsigned>(), hidden = m.at("hidden").get<unsigned>();
            const auto &screens = m.at("screens"), &rtt = m.at("rtt");
            if (!mask || (hidden & ~mask) || (host && hidden) || !screens.is_array() ||
                screens.size() != profile.displays || !rtt.is_number_integer() || rtt < -1 || rtt > 60000)
                return;
            for (unsigned i = 0; i < profile.displays; i++) {
                const auto &s = screens[i];
                if (s.is_null())
                    continue;
                if (!((mask & ~hidden) & (1u << i)) || !s.is_object() || s.size() != 5 ||
                    !valid(s.at("width"), 1920) || !valid(s.at("height"), 1080) || s.at("width") < 2 ||
                    s.at("height") < 2 || !valid(s.at("fps10"), 2400) || !valid(s.at("kbps"), 2000000))
                    return;
                const auto &e = s.at("engine");
                if (e != "WebRTC" && e != "VideoToolbox" && e != "Media Foundation" &&
                    e != "arm64 hardware" && e != "arm64 software" && e != "arm64 openh264" &&
                    e != "hardware" && e != "software")
                    return;
            }
            metrics = {{"screens", screens}, {"mask", mask}, {"hidden", hidden}, {"rtt", rtt}};
            show("active");
        } catch (const Json::exception &) {
        }
    } else if (op == "video-stats") {
        if (stage != Stage::viewing || profile.displays != 1 || paused || holding || codecSwitching)
            return;
        try {
            const auto w = m.at("width").get<int>(), h = m.at("height").get<int>(),
                       fps = m.at("fps10").get<int>(), rate = m.at("kbps").get<int>(),
                       rtt = m.at("rtt").get<int>();
            const auto codec = m.at("codec").get<std::string>(), engine = m.at("engine").get<std::string>();
            if (w < 2 || h < 2 || w > 8192 || h > 8192 || fps < 0 || fps > 2400 || rate < 0 ||
                rate > 2000000 || rtt < -1 || rtt > 60000 ||
                (codec != "H264" && codec != "VP8" && codec != "HEVC" && codec != "AV1") ||
                (engine != "VideoToolbox" && engine != "WebRTC" && engine != "libvpx" &&
                 engine != "Media Foundation" && engine != "arm64 software" && engine != "arm64 hardware" &&
                 engine != "software" && engine != "hardware" && engine != "libaom" && engine != "dav1d"))
                return;
            metrics = {{"width", w}, {"height", h},    {"fps10", fps},    {"kbps", rate},
                       {"rtt", rtt}, {"codec", codec}, {"engine", engine}};
            if (negotiatedCodec) {
                metrics["fallback"] =
                    codecRevision != 0 || (preferredCodec && !host && preferredCodec != negotiatedCodec);
                metrics["codecMatch"] = codec == control::video::name(negotiatedCodec);
            }
            if (m.contains("efficient") && m["efficient"].is_boolean())
                metrics["efficient"] = m["efficient"];
            for (auto name : {"jitterMs", "lossPermille", "codecUs", "availableKbps"}) {
                auto v = m.value(name, 0u);
                if (v <= 2000000)
                    metrics[name] = v;
            }
#ifdef AD_TEST_ORIGIN
            if (profile.height > 1080 && profile.displays == 1)
                std::cout << "uhd-sample " << w << " " << h << " " << fps << " " << rate << " " << rtt << " "
                          << metrics.value("codecUs", 0u) << " " << metrics.value("availableKbps", 0u) << " "
                          << metrics.value("jitterMs", 0u) << " " << metrics.value("lossPermille", 0u)
                          << std::endl;
#endif
            show("active");
        } catch (const Json::exception &) {
        }
    } else if (op == "frame") {
        auth::require(stage == Stage::viewing && !host);
        std::cout << "view-decoded " << m.at("count").get<unsigned>() << std::endl;
#ifdef AD_TEST_ORIGIN
        if (m.contains("full"))
            std::cout << "view-1080 " << m.at("full").get<unsigned>() << std::endl;
        if (m.contains("unique"))
            std::cout << "viewer-stamps " << m.at("micros").get<uint64_t>() << " "
                      << m.at("draws").get<unsigned>() << " " << m.at("valid").get<unsigned>() << " "
                      << m.at("unique").get<unsigned>() << " " << m.at("uhd").get<unsigned>() << std::endl;
        if (m.contains("draws"))
            std::cout << "viewer-draws " << m.at("draws").get<unsigned>() << std::endl;
        std::cout << "viewer-sample " << worker->id() << " " << m.value("full", 0u) << std::endl;
#endif
    } else if (op == "host-transfers") {
        if (host && stage == Stage::viewing && ui.canTransfer() && socket.online() && !holding)
            ui.requestHostTransfers(sid);
    } else if (op == "host-input") {
        auth::require(host && stage == Stage::viewing && allowControl);
        canControl = m.at("enabled").get<bool>();
        show("active");
    } else if (op == "clipboard") {
        auth::require(stage == Stage::viewing && (m.size() == 7 || m.size() == 8) &&
                      m.at("result").get<std::string>().size() < 32);
        auto id = m.at("id").get<uint32_t>();
        if (id && ui.selectedDesktop(sid) && (!clipboard.is_object() || clipboard.value("id", 0u) != id))
            ui.requestAttention();
        clipboard = m;
        show("active");
    } else if (op == "source-cancelled" || op == "source-timeout") {
        auth::require(host && completedProof && stage == Stage::selecting && m.size() == 1);
        finish(op.c_str());
    } else if (op == "permission-denied") {
        auth::require(host && completedProof && stage == Stage::selecting);
        permissionDeniedKind = m.value("kind", std::string{});
        finish("permission-denied");
    } else if (op == "stopped")
        finish("ended");
    else if (op == "failed" || op == "ice-failed")
        workerFailed();
    else
        finish("failed");
}
bool DesktopSession::tick() {
    if (!ui.canView())
        return false;
    try {
        if (stage == Stage::idle)
            return false;
        if (budget.expired(relayBudget::continuousMs(), relayBudget::unixMs())) {
            finish("relay-expired");
            return false;
        }
        if (budget.active && !host && socket.online() && !relayRenewPending &&
            relayBudget::continuousMs() >= budget.renewAt) {
            auth::require(budget.requested < UINT64_MAX);
            relayRenewPending = true;
            socket.send(wire::data(12, wire::data(1, sid) + wire::number(2, ++budget.requested) +
                                      wire::number(3, 2) + wire::data(4, budget.grant)));
            budget.renewAt = relayBudget::continuousMs() + 20000;
        }
        if (relayRequestPending && socket.online() && Clock::now() >= relayRequestAt) {
            relayRequestPending = false;
            request();
        }
        if (Clock::now() >= deadline) {
            if (retryRelay())
                return true;
            finish(stage == Stage::closing ? "failed" : "timeout");
            return false;
        }
        if (worker) {
            if (stage == Stage::viewing && !host) {
                bool selected = socket.online() && ui.selectedDesktop(sid);
                if (selected != clipboardSelected) {
                    clipboardSelected = selected;
                    std::erase_if(output, [](const Json &cmd) {
                        return cmd.value("op", "").starts_with("clipboard-") &&
                               cmd.value("op", "") != "clipboard-auto";
                    });
                    output.push_front({{"op", "clipboard-focus"}, {"selected", selected}});
                }
            }
            if (holding && path.envelope.enabled() && socket.online() && peerAllowed() && !paused &&
                !pausePending && !resumePending && !codecSwitching) {
                const auto now = Clock::now();
                if (host && path.begin(now))
                    output.push_front({{"op", "restart-ice"}});
                auto sealed = path.pending(now);
                if (!sealed.empty())
                    socket.send(wire::data(5, wire::data(1, sid) + wire::number(2, host ? 1 : 2) +
                                                  wire::data(3, sealed)));
            }
            if (worker->writable() && !output.empty() && remoteDescription) {
                worker->send(output.front().dump());
                proxy::wipeWorkerJson(output.front());
                output.pop_front();
            }
            auto line = worker->poll();
            if (!line.empty())
                handle(Json::parse(line));
            else if (worker->exited())
                workerFailed();
        }
    } catch (const Failure &) {
        throw;
    } catch (const std::exception &) {
        if (!host && usedSavedPassword && !completedProof) {
            if (vault && auth::uuid(peer)) {
                try {
                    vault->savePeerPassword(identity, peer, "");
                    publishSavedPasswords(ui, identity);
                } catch (const std::exception &) {
                }
            }
            savedPasswordCleared = true;
            finish("password-required");
        } else {
            finish(password && !completedProof ? "access-failed" : "failed");
        }
    }
    return stage != Stage::idle;
}
bool DesktopSession::signal(const wire::Field &envelope) {
    unsigned tag = envelope.tag;
    if (!ui.canView() || (tag != 16 && (tag < 6 || tag > 10)))
        return false;
    auto body = envelope.bytes;
    try {
        auto id = text(body, 1);
        if (tag == 6) {
            auto device = text(body, 2);
            auto now = Clock::now();
            const bool isCross = flag(body, 8);
            if (!ui.canHost() || stage != Stage::idle || !auth::uuid(id) || !auth::uuid(device) ||
                device == local || (!isCross && !ui.listed(device))) {
                socket.send(wire::decline(id));
                return true;
            }
            remoteKey = trust::publicKey(body);
            lastInvite = now;
            host = true;
            relay = false;
            sid = id;
            peer = device;
            crossAccount = isCross;
            peerName = optionalText(body, 9, 256);
            peerPlatform = optionalText(body, 10, 32);
            updatePeerKind();
            const bool requested = flag(body, 7);
            password = requested || identity.access.force;
            if (password && (identity.access.locked(now) || !identity.access.permanent.present())) {
                stage = Stage::lease;
                socket.send(wire::decline(id));
                finish(identity.access.locked(now) ? "locked" : "password-required", false);
                return true;
            }
            accept();
            return true;
        }
        if (stage == Stage::idle || id != sid)
            return false;
        if (tag == 16) {
            relayUpdate(body);
            return true;
        }
        if (tag == 10) {
            const auto reason = optionalInteger(body, 2);
            if (reason == 8) {
                finish("relay-denied", false);
                return true;
            }
            if ((reason == 4 || (reason == 1 && !proof)) && retryRelay())
                return true;
            if (password && !completedProof && stage == Stage::negotiating) {
                if (usedSavedPassword) {
                    if (vault && auth::uuid(peer)) {
                        try {
                            vault->savePeerPassword(identity, peer, "");
                            publishSavedPasswords(ui, identity);
                        } catch (const std::exception &) {
                        }
                    }
                    savedPasswordCleared = true;
                    finish("password-required", false);
                } else {
                    finish("access-failed", false);
                }
            } else {
                const char *phase = "ended";
                switch (reason) {
                case 2:
                    phase = "declined";
                    break;
                case 3:
                    phase = "offline";
                    break;
                case 5:
                    phase = (!completedProof && !connectCode.empty()) ? "not-found" : "denied";
                    break;
                case 6:
                    phase = "busy";
                    break;
                case 7:
                    phase = "code-disabled";
                    break;
                default:
                    phase = "ended";
                    break;
                }
                finish(phase, false);
            }
        } else if (stage == Stage::closing)
            return true;
        else if (tag == 7)
            start(body);
        else if (tag == 8 && stage == Stage::viewing && path.envelope.enabled()) {
            if (!holding || !socket.online() || !peerAllowed() || pausePending || paused || resumePending ||
                codecSwitching)
                return true;
            auth::require(completedProof && worker && (budget.active || lease.present()) &&
                          integer(body, 2) == (host ? 2 : 1));
            if (auto sdp = path.receive(sid, host, text(body, 3))) {
                auth::require(auth::scopedFingerprint(*sdp, profile.displays) == theirs);
                output.push_front({{"op", "restart-ice"}, {"value", std::move(*sdp)}});
                std::cout << (host ? "ice-answer-verified" : "ice-offer-verified") << std::endl;
            }
        } else if (tag == 8) {
            auth::require(stage == Stage::negotiating && (worker || deferred.is_object()) &&
                          !remoteDescription && integer(body, 2) == (host ? 1 : 2));
            auto sdp = text(body, 3);
            if (bindAccountSdp) {
                auth::require(!password && challenge.empty() && peerDesktop && !crossAccount &&
                              trust::optionalField(body, 4, crypto_sign_BYTES).empty());
                description::Binding binding(accountSecret, identity.user, host ? peer : local,
                                             host ? local : peer, sid);
                sdp = binding.open(host ? description::Direction::offer : description::Direction::answer, sdp);
            }
            theirs = auth::dataFingerprint(sdp);
            if (host && !challenge.empty()) {
                auto proof = trust::optionalField(body, 4, crypto_sign_BYTES);
                trust::verify(remoteKey, trust::transcript(identity.user, peer, local, sid, challenge, sdp),
                              proof);
                verifiedOffer = true;
            }
            if (host && deferred.is_object()) {
                auth::require(!worker && (verifiedOffer || bindAccountSdp || password || crossAccount ||
                                          (peerMobile && challenge.empty())));
                launch(deferred);
                clearDeferred();
            }
            remoteDescription = true;
            output.push_front({{"op", "sdp"}, {"value", sdp}});
        } else if (tag == 9) {
            auth::require((worker || deferred.is_object()) && ++candidates <= 128);
            if (stage == Stage::negotiating)
                output.push_back(ice(body));
        }
    } catch (const Failure &) {
        throw;
    } catch (const std::exception &) {
        if (tag != 6)
            finish("failed");
    }
    return true;
}

bool DesktopSessions::sampleUsage(unsigned requestedHeight, unsigned screens) {
    const auto budget = identity.budget;
    ViewUsage usage(Child::selfBytes());
    for (const auto &s : sessions)
        if (!s->host && s->stage != DesktopSession::Stage::idle)
            usage.add(s->profile.height, s->worker ? s->worker->privateBytes() : 0, s->profile.displays);
    pressure = usage.pressure(budget, pressure);
    const unsigned background = pressure ? 5 : 10;
    for (auto &s : sessions) {
        if (s->stage != DesktopSession::Stage::viewing || s->host || !s->demandSupported ||
            s->manualBackground || s->backgroundFps == background || s->output.size() >= 8 ||
            !socket.online() || s->holding)
            continue;
        s->output.push_back({{"op", "background-fps"}, {"fps", background}});
        s->backgroundFps = background;
        s->show("active");
    }
    nextSample = Clock::now() + 2s;
    if (requestedHeight) {
        refusedHeight = requestedHeight;
        refusedScreens = screens;
    }
    const auto reason = refusedHeight ? usage.denial(budget, refusedHeight, refusedScreens) : "";
    if (!*reason)
        refusedHeight = 0;
    ui.resourceStatus({{"mib", budget.mib},
                       {"limit", budget.limit},
                       {"used", usage.measured},
                       {"reserved", usage.reserved},
                       {"count", usage.count},
                       {"pressure", pressure},
                       {"denied", reason}});
    return !*reason;
}
void DesktopSessions::collect() {
    if (std::erase_if(sessions, [](const auto &s) { return s->stage == DesktopSession::Stage::idle; }))
        sampleUsage();
}
void DesktopSessions::accessAction(const Json &msg) {
    if (!vault || msg.value("owner", "") != local || !socket.online() || !ui.canHost())
        return;
    const auto op = msg.value("op", "");
    const auto saveId = op == "set-access" ? msg.value("request", "") : std::string{};
    if (!saveId.empty() && !auth::uuid(saveId))
        return;
    if (std::any_of(sessions.begin(), sessions.end(), [](auto &s) { return s->host; })) {
        ui.accessResult("busy", saveId);
        return;
    }
    if (op != "set-access" || !msg.value("confirm", false))
        return;
    const auto &value = msg.at("accessValue").get_ref<const std::string &>();
    const bool force = msg.at("required").get<bool>();
    const bool keepExisting = msg.value("keepExisting", false);
    if ((!value.empty() && !AccessSecret::valid(value, true)) ||
        (force && value.empty() && !(keepExisting && identity.access.permanent.present()))) {
        ui.accessResult("invalid", saveId);
        return;
    }
    try {
        vault->saveAccess(identity, value, force, keepExisting);
    } catch (const std::exception &) {
        ui.accessResult("save-failed", saveId);
        return;
    }
    ui.trustStorage("");
    publishGrants(ui, identity);
    ui.accessResult("saved", saveId);
}
const char *DesktopSessions::setVideo(const Json &m) {
    if (!vault || !socket.online() || !m.contains("owner") || m.at("owner") != local ||
        std::any_of(sessions.begin(), sessions.end(), [](auto &s) { return s->host; }))
        return "stale";
    auto bounded = [&](const char *name, unsigned max) {
        return m.contains(name) && m.at(name).is_number_unsigned() && m.at(name) <= max;
    };
    if (!bounded("height", 2160) || !bounded("fps", 60) || (m.contains("mode") && !bounded("mode", 3)))
        return "invalid";
    control::VideoProfile next{m.at("height").get<unsigned>(), m.at("fps").get<unsigned>(), m.value("mode", 0u)};
    auto budget = identity.budget;
    if (m.contains("mib") || m.contains("limit")) {
        if (!bounded("mib", 65536) || !bounded("limit", 99999))
            return "invalid";
        budget = {m.at("mib").get<unsigned>(), m.at("limit").get<unsigned>()};
    }
    if (!next.valid() || !budget.valid() || (m.contains("codec") && !bounded("codec", control::video::av1)) ||
        (m.contains("softwareOnly") && !m.at("softwareOnly").is_boolean()))
        return "invalid";
    const auto codec = m.value("codec", identity.preferredCodec);
    const auto software = m.value("softwareOnly", identity.softwareVideo);
#ifndef __APPLE__
    if (codec || software)
        return "invalid";
#endif
    if (software && codec && !(control::video::bit(codec) & control::video::software))
        return "invalid";
    try {
        vault->saveVideo(identity, next, budget, codec, software);
    } catch (const std::exception &) {
        return "save-failed";
    }
    refusedHeight = 0;
    sampleUsage();
    publishVideoSettings(ui, identity);
    return "saved";
}
void DesktopSessions::command(const Json &m) {
    const auto op = m.value("op", "");
    if (op == "set-video") {
        if (m.contains("request") && (!m.at("request").is_string() || !auth::uuid(m.at("request").get<std::string>())))
            return;
        ui.settingsResult(m, setVideo(m));
        return;
    }
    if (op == "set-access") {
        accessAction(m);
        return;
    }
    if (op == "forget-saved-password") {
        if (!vault || m.value("owner", "") != local)
            return;
        auto target = m.value("peer", "");
        if (!auth::uuid(target))
            return;
        try {
            vault->savePeerPassword(identity, target, "");
            publishSavedPasswords(ui, identity);
        } catch (const std::exception &) {
        }
        return;
    }
    if (op == "set-auto-clipboard") {
        if (!vault || m.value("owner", "") != local || !m.contains("enabled") ||
            !m.at("enabled").is_boolean())
            return;
        const bool enabled = m.at("enabled").get<bool>();
        try {
            vault->saveAutoClipboard(identity, enabled);
        } catch (const std::exception &) {
            return;
        }
        ui.preferencesStatus(identity.effectiveDownloadDir(), identity.autoClipboard);
        for (auto &s : sessions)
            if (s->stage == DesktopSession::Stage::viewing && s->worker && s->output.size() < 8)
                s->output.push_back({{"op", "clipboard-auto"}, {"enabled", enabled}});
        return;
    }
    if (op == "view") {
        if (m.contains("accessValue") && m.value("owner", "") != local)
            return;
        std::string targetPeer = m.value("peer", "");
        std::string targetCode;
        if (m.contains("connectCode") && m.at("connectCode").is_string()) {
            auto norm = wire::normalizeConnectCode(m.at("connectCode").get<std::string>());
            if (!norm)
                return;
            targetCode = *norm;
        } else if (!auth::uuid(targetPeer) || targetPeer == local || !ui.listed(targetPeer)) {
            return;
        }
        for (auto &s : sessions) {
            if (s->host)
                return;
            if ((!targetPeer.empty() && s->peer == targetPeer) ||
                (!targetCode.empty() && s->connectCode == targetCode)) {
                ui.selectDesktop(s->sid);
                if (s->worker && s->stage == DesktopSession::Stage::viewing && s->output.size() < 8) {
                    s->output.push_back({{"op", "focus-view"}});
                    std::cout << "viewer-reused " << s->worker->id() << std::endl;
                }
                return;
            }
        }
        unsigned height = (!targetPeer.empty() && ui.mobile(targetPeer))
                              ? control::VideoProfile{}.height
                              : identity.quality.height;
#ifdef AD_TEST_ORIGIN
        height = m.value("height", height);
#endif
        unsigned screens = 1;
        if (m.contains("displays")) {
            if (m.value("owner", "") != local || targetPeer.empty() || !ui.isDesktop(targetPeer) ||
                !m.at("displays").is_number_unsigned() || (m.at("displays") != 2 && m.at("displays") != 3))
                return;
            screens = m.at("displays").get<unsigned>();
            height = 1080;
        }
        if (!sampleUsage(height, screens))
            return;
        auto s = std::make_unique<DesktopSession>(ui, socket, identity, vault);
        s->command(m);
        if (s->stage != DesktopSession::Stage::idle) {
            sessions.push_back(std::move(s));
            sampleUsage();
        }
        return;
    }
    const auto sid = m.value("sid", "");
    const auto peer = m.value("peer", "");
    for (auto &s : sessions)
        if (s->sid == sid && (peer.empty() || s->peer == peer)) {
            if (op == "select-view")
                ui.selectDesktop(sid);
            else
                s->command(m);
            break;
        }
}
bool DesktopSessions::detach() {
    for (auto &s : sessions) {
        if (s->stage != DesktopSession::Stage::viewing || !s->worker || !s->lease.present() ||
            s->worker->exited()) {
            s->finish("interrupted", false);
        } else {
            std::erase_if(s->output, [](Json &cmd) {
                if (cmd.value("op", "") == "restart-ice")
                    return false;
                proxy::wipeWorkerJson(cmd);
                return true;
            });
            s->clipboardSelected = false;
            s->output.push_back({{"op", "clipboard-focus"}, {"selected", false}});
        }
    }
    collect();
    return !sessions.empty();
}
void DesktopSessions::claims(Claims &claims) const {
    for (const auto &s : sessions)
        claims.add(s->sid, s->lease);
}
void DesktopSessions::revalidate(const std::set<std::string> &keep) {
    for (auto &s : sessions) {
        if (!keep.contains(s->sid))
            s->finish("interrupted", false);
        else {
            // A renewal reply may have been lost with the old socket. Keep
            // the sequence high-water mark and original deadline; the new
            // connection may send a NEW renewal, never replay the lost one.
            if (s->budget.active && !s->host) {
                s->relayRenewPending = false;
                s->budget.renewAt = relayBudget::continuousMs();
            }
            if (s->host) {
                s->output.push_back({{"op", "clipboard-focus"}, {"selected", true}});
                s->clipboardSelected = true;
            }
        }
    }
    collect();
}
void DesktopSessions::closeAll() {
    for (auto &s : sessions)
        s->finish("ended", socket.online());
    collect();
}
bool DesktopSessions::tick() {
    if (!ui.canView())
        return false;
    if (ui.stopRequested())
        for (auto &s : sessions)
            if (s->host)
                s->finish("ended");
    collect();
    if (!sessions.empty() && Clock::now() >= nextSample)
        sampleUsage();
    if (auto cmd = ui.takeDesktopCommand()) {
        struct WipeCommand {
            Json &m;
            ~WipeCommand() {
                if (m.contains("accessValue") && m["accessValue"].is_string()) {
                    auto &value = m["accessValue"].get_ref<std::string &>();
                    sodium_memzero(value.data(), value.size());
                }
            }
        } clear{*cmd};
        try {
            if (socket.online() || cmd->value("op", "") == "end-view" ||
                cmd->value("op", "") == "select-view" || cmd->value("op", "") == "forget-saved-password" ||
                cmd->value("op", "") == "set-auto-clipboard")
                command(*cmd);
        } catch (const Failure &) {
            throw;
        } catch (const Json::exception &) {
        }
    }
    for (auto &s : sessions)
        s->tick();
    collect();
    return !sessions.empty();
}
bool DesktopSessions::signal(const wire::Field &envelope) {
    if (envelope.tag == 14 || envelope.tag == 15)
        return true;
    if (!ui.canView() || (envelope.tag != 16 && (envelope.tag < 6 || envelope.tag > 10)))
        return false;
    const auto id = text(envelope.bytes, 1);
    if (envelope.tag == 6) {
        auto now = Clock::now();
        // Strict single-role & no multi-control: never disrupt active sessions.
        if (!sessions.empty()) {
            socket.send(wire::busy(id));
            return true;
        }
        const auto sender = text(envelope.bytes, 2);
        const bool isRetryWithPassword = flag(envelope.bytes, 7);
        if (!isRetryWithPassword && sender == lastIncomingPeer && now - lastIncoming < 1s) {
            socket.send(wire::decline(id));
            return true;
        }
        auto s = std::make_unique<DesktopSession>(ui, socket, identity, vault);
        s->signal(envelope);
        if (s->stage != DesktopSession::Stage::idle) {
            lastIncoming = now;
            lastIncomingPeer = sender;
            sessions.push_back(std::move(s));
        }
        return true;
    }
    for (auto &s : sessions)
        if (s->sid == id) {
            s->signal(envelope);
            collect();
            return true;
        }
    return false;
}
} // namespace ad
