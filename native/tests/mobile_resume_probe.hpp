#pragma once
// Isolated Android -> Windows receiver. No path or approval is supplied by
// the network. Test only the prescribed files under the fixture's own inbox.
struct MobileResumeProbe {
    enum class Stage { seed, automatic, pause, resume, revoke, manual, approved, done };
    Stage stage = Stage::seed;
    std::string revision, seed, first, second, last, job;
    static constexpr uint64_t size = 8 * 1024 * 1024 + 7;
    uint64_t paused = 0;
    static uint64_t partial(const fs::path &inbox) {
        uint64_t result = 0;
        for (const auto &entry : fs::directory_iterator(inbox)) {
            if (entry.is_symlink())
                return 0;
            if (!entry.is_directory() || !entry.path().filename().string().starts_with(".ankidesk-"))
                continue;
            auto file = entry.path() / "0.part";
            if (!fs::exists(file))
                continue;
            if (result || fs::is_symlink(file) || !fs::is_regular_file(file))
                return 0;
            result = fs::file_size(file);
            if (!result || result >= size)
                return 0;
        }
        return result;
    }
    bool tick(const fs::path &root, const Json &s, const std::string &owner, const std::string &peer,
              bool withdraw, auto send) {
        const auto &t = s.at("transfer"), &grants = s.at("inboxGrants");
        if (owner.size() != 36 || peer.size() != 36 || t.at("sender") != false || t.at("peer") != peer)
            return false;
        const auto inbox = root / "inbox";
        if (fs::is_symlink(inbox) || !fs::is_directory(inbox))
            return false;
        const auto id = t.at("sid").get<std::string>(), phase = t.at("phase").get<std::string>();
        const auto bytes = t.value("bytes", 0ULL);
        auto event = [&](const char *label, uint64_t n = 0) {
            std::ofstream(root / "progress.txt", std::ios::app) << label << ' ' << n << '\n';
        };
        if (stage == Stage::seed) {
            if (phase != "complete" || t.value("automatic", true) || t.at("name") != "from-android.bin" ||
                grants.size() != 1 || grants[0].at("peer") != peer || grants[0].at("used") != 0 ||
                fs::file_size(inbox / "from-android.bin") != 1048587)
                return false;
            seed = id;
            revision = grants[0].at("revision");
            stage = Stage::automatic;
            event("seed-complete");
            return true;
        }
        if (id == seed || stage == Stage::done)
            return true;
        if (phase != "receiving" && phase != "offer" && phase != "interrupted" && phase != "cancelled" &&
            phase != "complete")
            return phase != "failed" && phase != "auth-failed" && phase != "declined";
        if (t.at("name") != "checkpoint.bin" || t.at("total") != size || t.at("count") != 1 ||
            id.size() != 36)
            return false;
        const auto current = t.at("job").get<std::string>();
        if (current.size() != 36 || (!job.empty() && current != job))
            return false;
        const bool charged = grants.size() == 1 && grants[0].at("peer") == peer &&
                             grants[0].at("revision") == revision && grants[0].at("used") == size;
        if (stage == Stage::automatic) {
            if (phase != "receiving" || !charged || t.at("automatic") != true)
                return false;
            first = id;
            job = current;
            stage = Stage::pause;
            event("charged", size);
        } else if (stage == Stage::pause) {
            if (id != first || !charged || !t.value("automatic", false))
                return false;
            if (phase == "receiving")
                return true;
            if (phase != "interrupted" || !t.value("peerPaused", false) ||
                fs::exists(inbox / "checkpoint.bin"))
                return false;
            paused = partial(inbox);
            if (!paused)
                return false;
            stage = Stage::resume;
            event("paused", paused);
        } else if (stage == Stage::resume) {
            if (id == first)
                return phase == "interrupted";
            if (!charged || !t.value("automatic", false) || (!second.empty() && second != id))
                return false;
            second = id;
            if (phase == "receiving") {
                if (bytes < paused + 300000 || !last.empty())
                    return true;
                if (bytes >= size)
                    return false;
                event("resumed", bytes);
                last = second;
                if (withdraw) {
                    stage = Stage::revoke;
                    send({{"op", "revoke-inbox"},
                          {"owner", owner},
                          {"peer", peer},
                          {"confirmed", true},
                          {"revision", revision}});
                }
            } else if (!withdraw && phase == "complete" && !last.empty() && bytes == size &&
                       fs::file_size(inbox / "checkpoint.bin") == size) {
                stage = Stage::done;
                event("finished", bytes);
            } else
                return false;
        } else if (stage == Stage::revoke) {
            if (id != second)
                return false;
            if (phase == "receiving")
                return true;
            if (phase != "cancelled" || fs::exists(inbox / "checkpoint.bin"))
                return false;
            if (!grants.empty() || s.value("inboxNotice", "") != "revoked")
                return true;
            auto n = partial(inbox);
            if (n <= paused)
                return false;
            last.clear();
            stage = Stage::manual;
            event("revoked", n);
        } else if (stage == Stage::manual) {
            if (id == second)
                return phase == "cancelled";
            if (id == first || phase != "offer" || !grants.empty() || t.value("automatic", false) ||
                fs::exists(inbox / "checkpoint.bin"))
                return false;
            if (last.empty()) {
                last = id;
                event("manual-offer");
            }
            if (id != last)
                return false;
            if (fs::remove(root / "test-accept")) {
                stage = Stage::approved;
                send({{"op", "accept-file"}, {"sid", id}, {"job", job}, {"directory", inbox.string()}});
            }
        } else if (stage == Stage::approved) {
            if (id != last || !grants.empty() || t.value("automatic", false))
                return false;
            if (phase == "complete") {
                if (bytes != size || fs::file_size(inbox / "checkpoint.bin") != size)
                    return false;
                stage = Stage::done;
                event("finished", bytes);
            } else if (phase != "receiving" && phase != "offer")
                return false;
        }
        return true;
    }
};
