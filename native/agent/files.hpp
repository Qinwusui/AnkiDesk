#pragma once
#include "child.hpp"
#include "../transfer/video_budget.hpp"
#include "identity.hpp"
#include "continuity.hpp"
#include <nlohmann/json.hpp>
#include <deque>
#include <optional>
#include <mutex>
namespace ad {
class Frontend;
class FileSession {
    friend class FileSessions;
    using Json = nlohmann::json;
    struct Attempt {
        LeaseProof lease;
        std::string sid, peer, path, job, manifest, sourceId, connectCode, peerName;
        bool crossAccount = false;
        // Reserve the next attempt ID for local cancellation only. No grant,
        // claim, transport message or credential is associated with it yet.
        std::string queuedSid;
        const std::string &localSid() const { return queuedSid.empty() ? sid : queuedSid; }
        bool incomingProbe() const { return !sender && !connected && !offered; }
        std::vector<std::string> additional;
        bool sender = false, described = false, localDescription = false, connected = false,
             authenticated = false, offered = false, approved = false;
        bool paste = false, confirmed = false;
        bool mobileSender = false, remoteEnded = false;
        Clock::time_point releaseBy{}, drainBy{};
        std::string destinationNonce;
        std::string inboxCheck, inboxToken, inboxPath;
        uint64_t inboxQuota = 0;
        bool automatic = false;
        InboxPolicy::Batch batch() const { return {job, manifest, status.at("total").get<uint64_t>()}; }
        unsigned route = 1, candidates = 0;
        uint64_t rate = 0, budget = 0, generation = 0, priority = 0;
        Clock::time_point deadline, lastProgress{}, nextSave{};
        uint64_t previousBytes = 0;
        std::unique_ptr<Child> child;
        std::deque<Json> queue;
        Json status = Json::object();
    };
    Frontend &ui;
    SessionLink &socket;
    std::string local;
    std::string remote;
    std::optional<RetryFile> paused;
    struct Inspection {
        RetryFile candidate;
        bool resume;
        std::unique_ptr<Child> worker;
        Clock::time_point deadline;
    };
    std::optional<Inspection> inspection;
    std::string sourceNonce;
    bool progressUnsaved = false;
    void showPaused(const char *result, bool renew = true);
    void inspect(const Json &);
    void inspectLocal(RetryFile candidate, bool resume);
    bool pollInspection();
    Identity &identity;
    Vault *vault;
    void checkpoint(std::optional<RetryFile>);
    std::optional<Attempt> task;
    Clock::time_point retry{};
    void pause(bool persist = true);
    void rememberProgress(bool force);
    void request();
    void start(wire::View grant);
    void handle(const Json &event);
    void command(const Json &msg);
    void show(const char *phase);
    void complete();
    void manualOffer(const char *reason);
    void checkInbox(const std::string &path, const InboxPolicy::Grant *grant, uint64_t quota = 0);
    void confirmInbox(const Json &reply);
    void beginReceipt(Json approval);
    void finish(const char *phase, bool notify = true, bool persist = true);
    void failure(bool retryIce);

  public:
    FileSession(Frontend &, SessionLink &, Identity &, Vault *, std::string peer);
    ~FileSession();
    bool tick();
    bool signal(const wire::Field &);
};
class FileSessions {
    Frontend &ui;
    SessionLink &socket;
    Identity &identity;
    Vault *vault;
    std::vector<std::unique_ptr<FileSession>> slots;
    transfer::VideoBudget budget;
    uint64_t inboxDay = 0;
    Clock::time_point retryRevocation{}, retryFileSave{};
    unsigned fileSaveDelay = 2;
    void updateFileStorage();
    void saveRevocation();
    void publishLimits();
    void revokeInbox(const nlohmann::json &);
    const char *setLimits(const nlohmann::json &);
    void allocateRates();
    void collect();
    void command(const nlohmann::json &);
    FileSession *find(const std::string &peer);

  public:
    FileSessions(Frontend &, SessionLink &, Identity &, Vault *);
    ~FileSessions();
    bool detach();
    void claims(Claims &) const;
    void revalidate(const std::set<std::string> &keep);
    void closeAll();
    bool tick();
    bool signal(const wire::Field &);
};
} // namespace ad
