#pragma once
#include "child.hpp"
#include "identity.hpp"
#include "../session/control.hpp"
#include "../session/video_profile.hpp"
#include "continuity.hpp"
#include "relay_budget.hpp"
#include "../session/ice_restart.hpp"
#include <deque>
#include <vector>
#include <nlohmann/json.hpp>
namespace ad {
class Frontend;
// A single route. Decisions and worker output never cross a session boundary.
class DesktopSession {
    friend class DesktopSessions;
    using Json = nlohmann::json;
    enum class Stage { idle, lease, negotiating, selecting, viewing, closing };
    Stage stage = Stage::idle;
    Frontend &ui;
    SessionLink &socket;
    Identity &identity;
    Vault *vault;
    const std::string local;
    trust::Key remoteKey{};
    std::string challenge, mine, theirs;
    control::VideoProfile profile;
    unsigned negotiatedCodec = 0, commonCodecs = 0, previousCodec = 0, codecRevision = 0;
    bool macVideo = false, softwareVideo = false, codecSwitching = false;
    unsigned preferredCodec = 0;
    auth::Secret<32> accountSecret;
    bool bindAccountSdp = false;
    AccessSecret supplied, passwordToRemember, retryPassword;
    bool password = false, completedProof = false;
    bool rememberPassword = false, usedSavedPassword = false, savedPasswordCleared = false;
    bool crossAccount = false, peerMobile = false, peerDesktop = false, peerMac = false;
    std::string connectCode, peerName, peerPlatform;
    std::string permissionDeniedKind;
    unsigned credential = 0;
    std::unique_ptr<control::Handshake> proof;
    void prove(const Json &);
    void accept();
    bool verifiedOffer = false;
    Json deferred;
    void launch(Json &init);
    void clearDeferred();
    bool peerAllowed() const;
    void updatePeerKind();
    std::string sid, peer;
    relayBudget::Lease budget;
    bool preferRelay = false, relayRetried = false, canRequestRelay = false;
    bool relayRequestPending = false, relayRenewPending = false;
    Clock::time_point relayRequestAt{};
    bool retryRelay();
    void request();
    void relayUpdate(wire::View);
    void clearOutput();
    bool host = false, localDescription = false, remoteDescription = false, relay = false;
#ifdef AD_TEST_ORIGIN
    bool inputProbe = false, forceTls = false, tamperProof = false;
#endif
    bool allowControl = false, canControl = false, clipboardSelected = true;
    bool paused = false, pausePending = false, resumePending = false, canPause = false;
    unsigned candidates = 0, backgroundFps = 10;
    bool manualBackground = false;
    bool demandSupported = false, holding = false;
    Clock::time_point deadline{}, lastInvite{};
    std::unique_ptr<Child> worker;
    std::deque<Json> output;
    Json clipboard, metrics;
    LeaseProof lease;
    control::ice::Restart path;
    void show(const char *phase);
    void finish(const char *phase, bool notify = true);
    void workerFailed();
    void command(const Json &);
    void start(wire::View grant);
    void handle(const Json &);

  public:
    DesktopSession(Frontend &, SessionLink &, Identity &, Vault *);
    ~DesktopSession();
    bool signal(const wire::Field &);
    bool tick();
};
// Strict single-role & no multi-control: either one local Host OR one or more
// outgoing Viewers (never both). Incoming connections while busy return HOST_BUSY.
class DesktopSessions {
    Frontend &ui;
    SessionLink &socket;
    Identity &identity;
    Vault *vault;
    std::string local, lastIncomingPeer;
    std::vector<std::unique_ptr<DesktopSession>> sessions;
    Clock::time_point lastIncoming{};
    const char *setVideo(const nlohmann::json &);
    void accessAction(const nlohmann::json &);
    Clock::time_point nextSample{};
    unsigned refusedHeight = 0, refusedScreens = 1;
    bool pressure = false;
    bool sampleUsage(unsigned requestedHeight = 0, unsigned screens = 1);
    void collect();
    void command(const nlohmann::json &);

  public:
    DesktopSessions(Frontend &ui, SessionLink &socket, Identity &id, Vault *v);
    bool signal(const wire::Field &envelope);
    bool detach();
    void claims(Claims &) const;
    void revalidate(const std::set<std::string> &keep);
    void closeAll();
    bool tick();
};
} // namespace ad
