#include <nlohmann/json.hpp>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
using Json = nlohmann::json;
namespace fs = std::filesystem;
#include "mobile_resume_probe.hpp"

// Replay the receiver driver's expected local snapshots without a Windows
// device. This tests the witness, not actual WebRTC, ACLs or disk publication.
static void run(const fs::path &root, bool withdraw) {
    using Stage = MobileResumeProbe::Stage;
    MobileResumeProbe p;
    const auto size = p.size;
    const auto inbox = root / "inbox", part = inbox / ".ankidesk-b7" / "0.part";
    fs::create_directories(part.parent_path());
    auto populate = [](const auto &f, uint64_t n) {
        std::ofstream(f).close();
        fs::resize_file(f, n);
    };
    populate(inbox / "from-android.bin", 1048587);
    const std::string peer(36, 'a'), owner(36, 'b'), job(36, 'c'), first(36, 'd'), second(36, 'e'),
        last(36, 'f');
    Json snap = {
        {"inboxGrants", Json::array({Json{{"peer", peer}, {"revision", "authorized"}, {"used", 0}}})},
        {"transfer", Json{{"sender", false},
                          {"peer", peer},
                          {"sid", std::string(36, '1')},
                          {"automatic", false},
                          {"name", "from-android.bin"},
                          {"phase", "complete"}}}};
    auto &task = snap["transfer"], &grants = snap["inboxGrants"];
    std::vector<Json> events;
    auto step = [&] {
        return p.tick(root, snap, owner, peer, withdraw, [&](const Json &m) { events.push_back(m); });
    };
    assert(step() && p.stage == Stage::automatic);
    task.update({{"job", job},
                 {"sid", first},
                 {"phase", "receiving"},
                 {"name", "checkpoint.bin"},
                 {"total", size},
                 {"count", 1},
                 {"automatic", true}});
    assert(!step());
    grants[0]["used"] = size;
    assert(step() && p.stage == Stage::pause);
    task["phase"] = "interrupted";
    assert(!step());
    task["peerPaused"] = true;
    assert(!step());
    populate(part, 800000);
    assert(step() && p.stage == Stage::resume);
    task["phase"] = "receiving";
    task["bytes"] = 1120000;
    assert(!step());
    task["sid"] = second;
    task["job"] = peer;
    assert(!step());
    task["job"] = job;
    grants[0]["used"] = size * 2;
    assert(!step());
    grants[0]["used"] = size;
    assert(step());
    if (withdraw) {
        assert(events.size() == 1 && events[0].at("op") == "revoke-inbox" &&
               events[0].at("revision") == "authorized");
        task["phase"] = "cancelled";
        grants = Json::array();
        snap["inboxNotice"] = "revoked";
        populate(part, 1300000);
        assert(step() && p.stage == Stage::manual);
        task["phase"] = "offer";
        task["sid"] = first;
        task["automatic"] = false;
        assert(!step());
        task["sid"] = last;
        assert(step() && step() && events.size() == 1);
        std::ofstream(root / "test-accept").close();
        assert(step() && events.size() == 2 && events.back().at("op") == "accept-file" &&
               events.back().at("sid") == last && events.back().at("job") == job);
        assert(!events.back().contains("inboxGiB") && !fs::exists(root / "test-accept"));
    } else
        assert(events.empty());
    fs::remove(part);
    populate(inbox / "checkpoint.bin", size);
    task["phase"] = "complete";
    task["bytes"] = size;
    assert(step() && p.stage == Stage::done);
}
int main() {
    auto root = fs::current_path();
    if (!root.filename().string().starts_with("batch-test-") || !fs::is_empty(root))
        return 2;
    run(root / "normal", false);
    run(root / "withdraw", true);
    std::cout << "PASS receiver fixture: job, lease, cursor, same charge, revocation and manual reapproval\n";
}
