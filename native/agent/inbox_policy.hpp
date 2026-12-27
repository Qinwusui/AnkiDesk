#pragma once
#include "session_signal.hpp"
#include <chrono>
#include <map>
#include <optional>

namespace ad {
// File grants are deliberately independent of desktop trust. The authenticated
// service owns the immutable user/device/key association; file CPace proves
// this particular session, peer pair and both transport fingerprints.
class InboxPolicy {
    using Json = nlohmann::json;

  public:
    static constexpr uint64_t gib = 1ULL << 30;
    static constexpr uint64_t maxQuota = 1000000ULL * gib;
    static constexpr size_t maxPeers = 32;
    static uint64_t today() {
        auto n =
            std::chrono::duration_cast<std::chrono::days>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        return n > 0 ? uint64_t(n) : 0;
    }
    struct Batch {
        std::string job, manifest;
        uint64_t bytes = 0;
        bool operator==(const Batch &) const = default;
        bool valid() const {
            return auth::uuid(job) && manifest.size() == 64 &&
                   manifest.find_first_not_of("0123456789abcdef") == manifest.npos && bytes <= INT64_MAX;
        }
    };
    struct Grant {
        std::string token, directory, folderId;
        uint64_t quota = 0, day = 0, used = 0;
        // The sender supports a single outstanding paused transfer per pair.
        std::optional<Batch> unfinished;
    };
    enum class Decision { manual, limit, automatic, resume };

  private:
    std::map<std::string, Grant> entries;
    static bool validGrant(const Grant &g) {
        return auth::uuid(g.token) && !g.directory.empty() && g.directory.size() < 4096 &&
               g.directory.find('\0') == g.directory.npos && !g.folderId.empty() &&
               g.folderId.size() <= 100 && g.folderId.find_first_not_of("0123456789:") == g.folderId.npos &&
               g.quota >= gib && g.quota <= maxQuota && g.day && g.used <= maxQuota &&
               (!g.unfinished || g.unfinished->valid());
    }

  public:
    const Grant *find(const std::string &peer) const {
        auto it = entries.find(peer);
        return it == entries.end() ? nullptr : &it->second;
    }
    void allow(const std::string &peer, const std::string &directory, const std::string &folderId,
               uint64_t quota, uint64_t day) {
        auto old = find(peer);
        auth::require(auth::uuid(peer) && (old || entries.size() < maxPeers) && (!old || day >= old->day));
        Grant g{sessionSignal::newId(),
                directory,
                folderId,
                quota,
                day,
                old && old->day == day ? old->used : 0,
                {}};
        auth::require(validGrant(g));
        entries.insert_or_assign(peer, std::move(g));
    }
    bool revoke(const std::string &peer, const std::string &token) {
        auto g = find(peer);
        return g && g->token == token && entries.erase(peer) == 1;
    }
    Decision decide(const std::string &peer, const Batch &batch, uint64_t day) const {
        auto g = find(peer);
        if (!g || !batch.valid() || day < g->day)
            return Decision::manual;
        if (g->unfinished && g->unfinished->job == batch.job)
            return *g->unfinished == batch ? Decision::resume : Decision::manual;
        const auto used = day == g->day ? g->used : 0;
        return used > g->quota || batch.bytes > g->quota - used ? Decision::limit : Decision::automatic;
    }
    // Called only after a worker has opened the approved directory without
    // writing. Persist the reservation before sending the worker its final OK.
    bool reserve(const std::string &peer, const std::string &token, const Batch &batch, uint64_t day) {
        auto action = decide(peer, batch, day);
        if (action == Decision::manual || action == Decision::limit)
            return false;
        auto &g = entries.at(peer);
        if (g.token != token)
            return false;
        if (day > g.day) {
            g.day = day;
            g.used = 0;
        }
        if (action == Decision::automatic)
            g.used += batch.bytes;
        g.unfinished = batch;
        return true;
    }
    bool settle(const std::string &peer, const Batch &batch) {
        auto it = entries.find(peer);
        if (it == entries.end() || it->second.unfinished != batch)
            return false;
        it->second.unfinished.reset();
        return true;
    }
    Json summary(uint64_t day) const {
        Json rows = Json::array();
        for (auto &[peer, g] : entries) {
            auto pos = g.directory.find_last_of("/\\");
            auto leaf = g.directory.substr(pos == std::string::npos ? 0 : pos + 1);
            rows.push_back({{"peer", peer},
                            {"revision", g.token},
                            {"folder", leaf.size() <= 240 ? leaf : "…"},
                            {"used", day > g.day ? 0 : g.used},
                            {"quota", g.quota},
                            {"clockBlocked", day < g.day}});
        }
        return rows;
    }
    Json encode(const std::string &user, const std::string &owner) const {
        Json rows = Json::array();
        for (auto &[peer, g] : entries) {
            auth::require(validGrant(g) && peer != owner && auth::uuid(peer));
            Json row{{"peer", peer},     {"user", user},        {"owner", owner},
                     {"token", g.token}, {"path", g.directory}, {"folder", g.folderId},
                     {"day", g.day},     {"used", g.used},      {"quota", g.quota}};
            if (g.unfinished)
                row["pending"] = {{"job", g.unfinished->job},
                                  {"manifest", g.unfinished->manifest},
                                  {"bytes", g.unfinished->bytes}};
            rows.push_back(std::move(row));
        }
        // Bound both encrypted profile growth and the cost of one account snapshot.
        auth::require(Json::to_cbor(rows).size() <= 32 * 1024);
        return rows;
    }
    void restore(const Json &rows, const std::string &user, const std::string &owner) {
        auth::require(rows.is_array() && rows.size() <= maxPeers);
        InboxPolicy next;
        for (const auto &row : rows) {
            auto peer = row.at("peer").get<std::string>();
            auth::require(row.at("owner") == owner && row.at("user") == user && peer != owner &&
                          auth::uuid(peer));
            for (auto field : {"day", "quota", "used"})
                auth::require(row.at(field).is_number_unsigned());
            Grant g{row.at("token"),
                    row.at("path"),
                    row.at("folder"),
                    row.at("quota"),
                    row.at("day"),
                    row.at("used"),
                    {}};
            if (row.contains("pending")) {
                const auto &b = row.at("pending");
                auth::require(b.at("bytes").is_number_unsigned());
                g.unfinished = Batch{b.at("job"), b.at("manifest"), b.at("bytes")};
            }
            auth::require(validGrant(g) && next.entries.emplace(peer, std::move(g)).second);
        }
        auth::require(next.encode(user, owner) == rows);
        entries.swap(next.entries);
    }
};
} // namespace ad
