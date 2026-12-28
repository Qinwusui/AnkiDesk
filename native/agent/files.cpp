#include "files.hpp"
#include "proxy_json.hpp"
#include "../transfer/deadlines.hpp"
#include "session_signal.hpp"
#include "frontend.hpp"
#include "profile.hpp"
#include "../session/cpace.hpp"
#include "../session/ice_gather.hpp"
#include <iostream>
#include <utility>
#ifdef AD_TEST_ORIGIN
#include "../tests/file_route_fixture.hpp"
#endif
using namespace std::chrono_literals;
namespace ad {
using namespace sessionSignal;
using Json = nlohmann::json;
namespace {
bool localPath(const std::string &path) {
#ifdef _WIN32
    return path.size() > 2 && path[1] == ':' && (path[2] == '/' || path[2] == '\\');
#else
    return path.starts_with('/');
#endif
}
void validateSelection(const std::string &path, const std::vector<std::string> &additional) {
    auto valid = [](const auto &name) {
        return localPath(name) && name.size() < 4096 && name.find('\0') == name.npos;
    };
    auth::require(valid(path) && additional.size() < 64);
    size_t total = path.size();
    for (const auto &other : additional) {
        auth::require(valid(other));
        total += other.size();
    }
    auth::require(total <= 10000);
}
} // namespace
FileSession::FileSession(Frontend &view, SessionLink &s, Identity &user, Vault *store, std::string peer)
    : ui(view), socket(s), local(user.device), remote(std::move(peer)), identity(user), vault(store) {
    if (auto saved = identity.paused.find(remote); saved != identity.paused.end()) {
        paused = saved->second;
        showPaused("");
    }
}
void FileSession::showPaused(const char *result, bool renew) {
    if (renew)
        sourceNonce = newId();
    Json status = Json::object();
    if (task && !task->sid.empty())
        status["sid"] = task->sid; // identifies the stopped attempt, not a live route
    if (paused->count) {
        status["total"] = paused->total;
        status["count"] = paused->count;
        status["bytes"] = paused->acknowledged;
    }
    if (progressUnsaved)
        status["progressUnsaved"] = true;
    if (paused->sourceId.empty())
        status["needsSource"] = true;
    status.update({{"phase", "paused"},
                   {"job", paused->job},
                   {"taskLimit", paused->rate},
                   {"paste", paused->paste},
                   {"peer", remote},
                   {"sender", true},
                   {"name", paused->path.substr(paused->path.find_last_of("/\\") + 1)},
                   {"roots", 1 + paused->additional.size()},
                   {"sourceNonce", sourceNonce},
                   {"sourceCheck", result}});
    ui.fileStatus(std::move(status));
}
void FileSession::inspect(const Json &msg) {
    if (task || inspection || !paused || !socket.online() || ui.sharing() ||
        msg.value("owner", "") != local || msg.value("peer", "") != remote ||
        msg.value("job", "") != paused->job || msg.value("request", "") != sourceNonce || sourceNonce.empty())
        return;
    auto candidate = *paused;
    candidate.path = msg.at("path").get<std::string>();
    candidate.additional = msg.at("additional").get<std::vector<std::string>>();
    validateSelection(candidate.path, candidate.additional);
    if (candidate.additional.size() != paused->additional.size())
        return showPaused("different");
    inspectLocal(std::move(candidate), false);
}
void FileSession::inspectLocal(RetryFile candidate, bool resume) {
    auto worker = std::make_unique<Child>(executableDirectory(), ChildKind::transfer);
    worker->send(Json{{"op", "inspect-source"},
                      {"request", sourceNonce},
                      {"path", candidate.path},
                      {"additional", candidate.additional}}
                     .dump());
    inspection.emplace(Inspection{std::move(candidate), resume, std::move(worker), Clock::now() + 120s});
    showPaused("checking", false);
}
bool FileSession::pollInspection() {
    const char *result = "unavailable";
    bool matches = false;
    try {
        auto &worker = *inspection->worker;
        if (socket.online() && !ui.sharing() && Clock::now() < inspection->deadline) {
            auto line = worker.poll();
            if (line.empty() && !worker.exited())
                return true;
            if (!line.empty()) {
                const auto msg = Json::parse(line);
                if (msg.at("op") == "source-manifest" && msg.at("request") == sourceNonce) {
                    auto id = msg.at("sourceId").get<std::string>();
                    auth::require(RetryFile::bound(id));
                    if (msg.at("manifest") != paused->manifest)
                        result = "different";
                    else if (paused->sourceId != id && (inspection->resume || !paused->sourceId.empty()))
                        result = "replaced";
                    else {
                        inspection->candidate.sourceId = std::move(id);
                        matches = true;
                        result = "matched";
                    }
                }
            }
        }
    } catch (const std::exception &) { /* retain the original checkpoint */
    }
    if (!matches)
        inspection->worker->cancel();
    auto candidate = std::move(inspection->candidate);
    const bool resume = inspection->resume;
    inspection.reset();
    if (matches && resume) {
        // No lease or peer traffic until the source check has completed.
        // Recheck the full local context after the asynchronous disk walk.
        if (!socket.online() || ui.sharing() || !ui.listed(remote) || candidate.local != local ||
            candidate.peer != remote || !paused || paused->job != candidate.job) {
            showPaused("unavailable");
            return false;
        }
        task.emplace();
        task->sender = true;
        task->path = std::move(candidate.path);
        task->additional = std::move(candidate.additional);
        task->paste = candidate.paste;
        task->peer = remote;
        task->job = std::move(candidate.job);
        task->manifest = std::move(candidate.manifest);
        task->sourceId = std::move(candidate.sourceId);
        task->rate = candidate.rate;
        task->status["resumable"] = true;
        task->status["job"] = task->job;
        paused.reset();
        request();
        return true;
    }
    if (matches) {
        try {
            checkpoint(candidate);
            paused = std::move(candidate);
        } catch (const std::exception &) {
            result = "unsaved";
        }
    }
    showPaused(result);
    return false;
}
void FileSession::checkpoint(std::optional<RetryFile> record) {
    if (record)
        auth::require(record->peer == remote);
    // Never let a failed save change the source written by a later, unrelated
    // identity update. Retain the old node until the atomic write succeeds.
    auto prior = identity.paused.extract(remote);
    try {
        if (record)
            identity.paused.emplace(remote, std::move(*record));
        if (vault)
            vault->save(identity);
    } catch (...) {
        identity.paused.erase(remote);
        if (prior)
            identity.paused.insert(std::move(prior));
        throw;
    }
    progressUnsaved = false;
}
FileSession::~FileSession() {
    if (!task)
        return;
    if (task->child)
        task->child->cancel();
    task->status.erase("inboxNonce");
    task->status.erase("destination");
    task->status.erase("nonce");
    if (task->sender && identity.paused.contains(remote) && identity.paused.at(remote).job == task->job)
        pause(false); // no storage I/O while unwinding
    else
        show("interrupted");
}
void FileSession::rememberProgress(bool force) {
    auto &a = *task;
    if (!a.sender || !a.approved || !a.status.contains("bytes"))
        return;
    auto found = identity.paused.find(remote);
    if (found == identity.paused.end() || found->second.job != a.job)
        return;
    auto &saved = found->second;
    const auto n = a.status.at("bytes").get<uint64_t>();
    auth::require(n <= saved.total);
    // A fresh receiver may legitimately restart at zero in another folder.
    // This is only what the current attempt has actually acknowledged.
    saved.acknowledged = n;
    const auto now = Clock::now();
    if (!vault || (!force && now < a.nextSave))
        return;
    a.nextSave = now + 15s;
    try {
        vault->save(identity);
        progressUnsaved = false;
        a.status.erase("progressUnsaved");
    } catch (const std::exception &) {
        // The original checkpoint predates all data. An optional progress
        // update must not log the user out or discard the resumable task.
        progressUnsaved = true;
        a.status["progressUnsaved"] = true;
    }
}
void FileSession::pause(bool persist) {
    auto &a = *task;
    if (!a.sender || a.manifest.empty())
        return;
    if (persist)
        rememberProgress(true);
    auto saved = identity.paused.find(remote);
    if (saved == identity.paused.end() || saved->second.job != a.job)
        return;
    paused = saved->second;
    showPaused(a.status.value("checkpointFailed", false) ? "checkpoint-unsaved" : "");
}
void FileSession::show(const char *phase) {
    auto &a = *task;
    a.status["phase"] = phase;
    a.status["taskLimit"] = a.rate;
    if (std::string_view(phase) != "sending" && std::string_view(phase) != "receiving" &&
        std::string_view(phase) != "verifying") {
        a.status.erase("priorityLimit");
        a.status.erase("effectiveLimit");
    }
    a.status["sid"] = a.localSid();
    a.status["peer"] = a.peer;
    a.status["sender"] = a.sender;
    a.status["route"] = a.route;
    a.status["paste"] = a.paste;
    // A failed incoming ICE probe is not an offer or a user refusal. Avoid
    // stealing focus or presenting a terminal task between two sender routes.
    // Real authentication errors remain visible regardless of the route.
    if (!a.incomingProbe() || std::string_view(phase) == "auth-failed")
        ui.fileStatus(a.status);
}
void FileSession::finish(const char *phase, bool notify, bool persist) {
    if (!task)
        return;
    task->status.erase("inboxNonce");
    task->status.erase("destination");
    task->status.erase("nonce");
    auto id = task->sid;
#ifdef AD_TEST_ORIGIN
    if (task->incomingProbe() && std::string_view(phase) != "auth-failed")
        std::cout << "file-probe-ended " << task->route << std::endl;
    else
        std::cout << "file-end " << phase << " " << task->status.value("bytes", uint64_t{}) << std::endl;
#endif
    if (task->child && std::string_view(phase) != "complete")
        task->child->cancel();
    if (std::string_view(phase) == "paused") {
        pause();
    } else {
        // Do not publish a terminal UI state before protecting the old
        // checkpoint. A history row is not itself a delivery receipt.
        task->status["phase"] = phase;
        bool changed =
            task->sender && identity.paused.contains(remote) && identity.paused.at(remote).job == task->job;
        if (changed)
            identity.paused.erase(remote);
        if (!task->sender && task->automatic &&
            (std::string_view(phase) == "complete" || std::string_view(phase) == "cancelled"))
            changed = identity.inbox.settle(remote, task->batch()) || changed;
        if (changed && vault && persist)
            vault->retireFile(identity, remote, task->job, task->sender ? "" : task->inboxToken);
        if (task->offered && identity.history.record(task->status)) {
            changed = true;
            ui.historyStatus(identity.history.entries());
        }
        if (changed && vault && persist)
            vault->saveFileState(identity);
        show(phase);
    }
    task.reset();
    retry = {};
    if (notify && !id.empty())
        socket.send(wire::data(7, wire::data(1, id)));
}
void FileSession::failure(bool retryIce) {
    if (!task)
        return;
    auto &a = *task;
#ifndef AD_TEST_ORIGIN
    retryIce = false; // Production files never consume desktop relay budget.
#endif
    if (a.sender && !a.connected && retryIce && a.route < 3) {
        if (a.child)
            a.child->cancel();
        socket.send(wire::data(7, wire::data(1, a.sid)));
        a.child.reset();
        a.queue.clear();
        a.described = a.localDescription = false;
        a.candidates = 0;
        a.lease.clear();
        a.remoteEnded = false;
        a.drainBy = {};
        ++a.route;
        a.sid.clear();
        a.queuedSid = newId();
        retry = Clock::now() + 450ms;
        show("retry");
    } else
        finish(a.sender && a.status.value("resumable", false)
                   ? "paused"
                   : (a.sender && a.offered && !a.approved ? "declined" : "failed"));
}
void FileSession::request() {
    auto &a = *task;
#ifndef AD_TEST_ORIGIN
    if (a.route != 1 || ui.proxyActive()) {
        finish("direct-only", false);
        return;
    }
#endif
    auth::require(a.sid.empty() && a.sender);
    a.sid = a.queuedSid.empty() ? newId() : std::exchange(a.queuedSid, std::string{});
    a.deadline = Clock::now() + 12s;
    retry = {};
    if (!a.connectCode.empty() && a.peer.empty()) {
        socket.send(wire::data(9, wire::data(1, a.sid) + wire::number(3, a.route) + wire::data(4, a.connectCode)));
    } else {
        socket.send(wire::data(9, wire::data(1, a.sid) + wire::data(2, a.peer) + wire::number(3, a.route)));
    }
    show("connecting");
}
void FileSession::start(wire::View grant) {
    auto &a = *task;
    auth::require(!a.child && integer(grant, 4) == a.route);
#ifndef AD_TEST_ORIGIN
    auth::require(a.route == 1 && !ui.proxyActive());
#endif
    auto peerIdField = std::string{};
    auto peerNameField = std::string{};
    {
        wire::Reader reader(grant);
        while (auto f = reader.next()) {
            if (f->tag == 8 && f->type == 2 && f->bytes.size() <= 64)
                peerIdField = f->bytes;
            else if (f->tag == 9 && f->type == 2 && f->bytes.size() <= 256)
                peerNameField = f->bytes;
        }
    }
    if (a.peer.empty()) {
        auth::require(auth::uuid(peerIdField) && peerIdField != local);
        a.peer = peerIdField;
        remote = peerIdField;
        a.crossAccount = !ui.inAccount(peerIdField);
        a.status["crossAccount"] = a.crossAccount;
    }
    if (!peerNameField.empty()) {
        a.peerName = peerNameField;
        a.status["peerName"] = peerNameField;
    }
    a.lease.read(grant);
    auto secret = wire::single(grant, 2, 3).bytes;
    auth::require(secret.size() == 32);
    bool lab = false;
#ifdef AD_TEST_ORIGIN
    lab = !ui.lanTest();
#endif
    auto ice = servers(grant, a.route, lab);
#ifdef AD_TEST_ORIGIN
    std::cout << "file-route " << a.route << std::endl;
    if (ui.lanTest()) {
        // Correlate fresh attempts across lab endpoints without logging a SID,
        // a secret, a URL, file paths, or the contents of the grant.
        unsigned char tag[16];
        char hex[33];
        auth::require(crypto_generichash(tag, sizeof tag, reinterpret_cast<const unsigned char *>(a.sid.data()),
                                        a.sid.size(), nullptr, 0) == 0);
        sodium_bin2hex(hex, sizeof hex, tag, sizeof tag);
        std::cout << "file-attempt " << (a.sender ? "out " : "in ") << a.route << " " << hex << std::endl;
    }
    // Fault injection only before ICE, only for private loopback peers.
    if (lab && a.route < 3 && std::filesystem::exists("simulate-ice-loss")) {
        failure(true);
        return;
    }
#endif
    if (a.route != 1 && ice.empty()) {
        failure(true);
        return;
    }
    char key[65];
    sodium_bin2hex(key, sizeof key, reinterpret_cast<const unsigned char *>(secret.data()), secret.size());
    Json init{{"op", "start"},  {"sid", a.sid},     {"sender", a.sender}, {"local", local},
              {"peer", a.peer}, {"route", a.route}, {"key", key},         {"ice", std::move(ice)},
              {"job", a.job},   {"path", a.path},   {"loopback", lab}};
#ifdef AD_TEST_ORIGIN
    if (a.route == 3)
        init["labTurnCA"] = std::filesystem::absolute("ca.pem").string();
#endif
    if (a.route == 3 && !init["ice"].empty()) {
        const auto &url = init["ice"].front().at("url").get_ref<const std::string &>();
        if (url.starts_with("turns:")) {
            const auto q = url.find('?');
            const std::string target = "https://" + url.substr(6, q == std::string::npos ? std::string::npos : q - 6);
            auto wp = ui.resolveProxy(target);
            if (wp.active())
                init["proxy"] = proxy::toJson(wp);
        }
    }
    init["paste"] = a.paste;
    init["mobileSender"] = a.mobileSender;
    init["manifest"] = a.manifest;
    if (a.sender)
        init["sourceId"] = a.sourceId;
    init["additional"] = a.additional;
    if (!a.sender) {
        auth::Secret<32> receipt;
        const auto scope = "AnkiDesk-file-receipts-v1:" + local + ":" + a.peer;
        auth::require(crypto_generichash(receipt.data.data(), receipt.data.size(),
                                         reinterpret_cast<const unsigned char *>(scope.data()), scope.size(),
                                         identity.seed.data(), identity.seed.size()) == 0);
        sodium_bin2hex(key, sizeof key, receipt.data.data(), receipt.data.size());
        init["receiptKey"] = key;
    }
    sodium_memzero(key, sizeof key);
    a.child = std::make_unique<Child>(executableDirectory(), ChildKind::transfer);
    proxy::WipeWorkerJson wipeInit{init};
    std::string wire = init.dump();
    a.child->send(std::move(wire));
    proxy::wipeString(wire);
    proxy::wipeJsonPassword(init);
    sodium_memzero(init["key"].get_ref<std::string &>().data(), 64);
    if (!a.sender)
        sodium_memzero(init["receiptKey"].get_ref<std::string &>().data(), 64);
    a.deadline = Clock::now() + (a.route == 1 ? 10s : 24s);
    std::cout << "file-worker " << a.child->id() << std::endl;
}
void FileSession::command(const Json &msg) {
    auto op = msg.at("op").get<std::string>();
    if (op == "relink-file") {
        try {
            inspect(msg);
        } catch (const std::exception &) {
            if (paused && !inspection)
                showPaused("unavailable");
        }
        return;
    }
    if (op == "discard-file" && !task && paused && paused->job == msg.value("job", "")) {
        if (inspection) {
            inspection->worker->cancel();
            inspection.reset();
        }
        Json status{{"phase", "cancelled"},
                    {"peer", remote},
                    {"sender", true},
                    {"paste", paused->paste},
                    {"name", paused->path.substr(paused->path.find_last_of("/\\") + 1)}};
        if (paused->count) {
            status["count"] = paused->count;
            status["total"] = paused->total;
            status["bytes"] = paused->acknowledged;
        }
        auto history = identity.history;
        try {
            identity.history.record(status);
            checkpoint({});
        } catch (const std::exception &) {
            identity.history = std::move(history);
            showPaused("cancel-unsaved");
            return;
        }
        paused.reset();
        ui.historyStatus(identity.history.entries());
        ui.fileStatus(std::move(status));
        return;
    }
    if (op == "resume-file" && !task && !inspection && paused) {
        auto &p = *paused;
        if (msg.value("job", "") != p.job || p.local != local || ui.sharing() || !ui.listed(p.peer))
            return;
        if (!RetryFile::bound(p.sourceId))
            return showPaused("needs-source");
        try {
            inspectLocal(p, true);
        } catch (const std::exception &) {
            showPaused("unavailable");
        }
        return;
    }
    if (op == "send-file" && !task && !paused) {
        std::string peer = msg.value("peer", "");
        std::string connectCode;
        if (msg.contains("connectCode") && msg.at("connectCode").is_string()) {
            auto norm = wire::normalizeConnectCode(msg.at("connectCode").get<std::string>());
            auth::require(bool(norm));
            connectCode = *norm;
            peer.clear();
        } else {
            auth::require(peer == remote && auth::uuid(peer) && peer != local &&
                          (ui.listed(peer) || ui.isActiveDesktopPeer(peer)));
        }
        auto path = msg.at("path").get<std::string>();
        auto additional = msg.value("additional", std::vector<std::string>{});
        validateSelection(path, additional);
        auth::require(!msg.contains("rate") || msg.at("rate").is_number_unsigned());
        auto rate = msg.value("rate", uint64_t{});
        auth::require(transfer::FileLimits::valid(rate));
        task.emplace();
        task->sender = true;
        task->peer = peer;
        task->connectCode = std::move(connectCode);
        task->path = path;
        task->additional = std::move(additional);
        task->paste = false; // Always send directly without 3-step sender re-confirmation.
        task->job = newId();
        task->rate = rate;
#ifdef AD_TEST_ORIGIN
        if (msg.value("forceRelay", false))
            task->route = 2;
        if (msg.value("forceTls", false))
            task->route = 3;
#endif
#ifdef AD_TEST_ORIGIN
        if (ui.proxyActive())
            task->route = 3;
#else
        if (ui.proxyActive()) {
            finish("direct-only", false);
            return;
        }
#endif
        request();
        return;
    }
    if (!task || msg.value("sid", "") != task->localSid())
        return;
    auto &a = *task;
    if (!a.queuedSid.empty()) {
        if (op == "cancel-file")
            finish("cancelled", false); // no request to end on the wire
        return;
    }
    if (a.releaseBy != Clock::time_point{})
        return;
    if (op == "confirm-path") {
        if (!a.sender || !a.paste || !a.offered || !a.authenticated || a.approved || a.confirmed ||
            a.destinationNonce.empty() || msg.value("nonce", "") != a.destinationNonce ||
            msg.value("peer", "") != a.peer || msg.value("job", "") != a.job || Clock::now() >= a.deadline)
            return;
        a.queue.push_back({{"op", "confirm-path"}, {"job", a.job}});
        a.confirmed = true;
        a.destinationNonce.clear();
        a.status.erase("destination");
        a.status.erase("nonce");
        show("awaiting");
        return;
    }
    if (op == "pause-file" && a.sender && a.status.value("resumable", false)) {
        finish("paused");
        return;
    }
    if (op == "cancel-file") {
        finish("cancelled");
        return;
    }
    if (!a.offered || a.approved || a.sender || !a.authenticated || msg.value("job", "") != a.job)
        return;
    if (op == "decline-file") {
        finish("declined");
        return;
    }
    if (op != "accept-file")
        return;
    if (!a.inboxCheck.empty() || !socket.online() || !ui.listed(a.peer) || Clock::now() >= a.deadline)
        return;
    auto path = msg.at("directory").get<std::string>();
    auth::require(localPath(path) && path.size() < 4096 && path.find('\0') == path.npos);
    if (msg.contains("inboxGiB")) {
        if (!vault || ui.sharing() || msg.value("owner", "") != local || msg.value("peer", "") != a.peer ||
            !a.status.contains("inboxNonce") ||
            msg.value("nonce", "") != a.status.at("inboxNonce").get<std::string>() ||
            !msg.at("inboxGiB").is_number_unsigned() || msg.at("inboxGiB") < 1 ||
            msg.at("inboxGiB") > 1000000 || !msg.value("confirmed", false))
            return;
        if (path.size() <= 3 || path.back() == '/' || path.back() == '\\')
            return manualOffer("directory");
        checkInbox(path, nullptr, msg.at("inboxGiB").get<uint64_t>() * InboxPolicy::gib);
    } else
        beginReceipt({{"op", "accept"}, {"job", a.job}, {"directory", path}});
}
void FileSession::manualOffer(const char *reason) {
    auto &a = *task;
    a.inboxCheck.clear();
    a.inboxPath.clear();
    a.inboxToken.clear();
    a.inboxQuota = 0;
    a.status["inboxReason"] = reason;
    if (vault && !ui.sharing())
        a.status["inboxNonce"] = newId();
    show("offer");
    ui.requestAttention();
}
void FileSession::beginReceipt(Json approval) {
    auto &a = *task;
    a.queue.push_back(std::move(approval));
    a.status.erase("inboxNonce");
    a.status.erase("inboxReason");
    a.approved = true;
    a.deadline = Clock::now() + transfer::verificationTimeout(a.status.at("total").get<uint64_t>());
    show(a.paste ? "waiting-path" : "receiving");
}
void FileSession::checkInbox(const std::string &path, const InboxPolicy::Grant *grant, uint64_t quota) {
    auto &a = *task;
    auth::require(a.inboxCheck.empty() && a.authenticated && a.offered && !a.sender && !a.approved && vault);
    a.inboxCheck = newId();
    a.inboxPath = path;
    a.inboxQuota = quota;
    a.status.erase("inboxNonce");
    Json command{
        {"op", "check-inbox"}, {"sid", a.sid}, {"job", a.job}, {"directory", path}, {"check", a.inboxCheck}};
    if (grant) {
        a.inboxToken = grant->token;
        command["folderId"] = grant->folderId;
        command["resume"] =
            identity.inbox.decide(a.peer, a.batch(), InboxPolicy::today()) == InboxPolicy::Decision::resume;
    }
    a.queue.push_back(std::move(command));
    show("checking-inbox");
}
void FileSession::confirmInbox(const Json &reply) {
    auto &a = *task;
    auth::require(a.authenticated && a.offered && !a.sender && !a.approved && vault &&
                  !a.inboxCheck.empty() && reply.at("sid") == a.sid && reply.at("job") == a.job &&
                  reply.at("check") == a.inboxCheck);
    auto folder = reply.at("folderId").get<std::string>();
    if (folder.empty())
        return manualOffer("directory");
    Json commit{{"op", "commit-inbox"},
                {"check", a.inboxCheck},
                {"job", a.job},
                {"sid", a.sid},
                {"folderId", folder}};
    auto fallback = [&](const char *reason) {
        commit["op"] = "retry-inbox";
        a.queue.push_back(std::move(commit));
        manualOffer(reason);
    };
    if (!socket.online() || !ui.listed(a.peer) || ui.sharing() || Clock::now() >= a.deadline || a.remoteEnded)
        return fallback("confirm");
    auto day = InboxPolicy::today();
    auto old = identity.inbox;
    try {
        if (a.inboxQuota) {
            identity.inbox.allow(a.peer, a.inboxPath, folder, a.inboxQuota, day);
        } else {
            auto grant = identity.inbox.find(a.peer);
            if (!grant || grant->folderId != folder || grant->directory != a.inboxPath ||
                !identity.inbox.reserve(a.peer, a.inboxToken, a.batch(), day))
                return fallback("confirm");
        }
        vault->save(identity);
    } catch (const std::exception &) {
        identity.inbox = std::move(old);
        return fallback("save");
    }
    a.automatic = !a.inboxQuota;
    a.status["automatic"] = a.automatic;
    a.inboxCheck.clear();
    a.inboxPath.clear();
    ui.inboxStatus(identity.inbox.summary(day), a.automatic ? "" : "saved");
    beginReceipt(std::move(commit));
}
void FileSession::handle(const Json &msg) {
    auto &a = *task;
    auto op = msg.at("op").get<std::string>();
    if (op == "sdp") {
        auth::require(!a.localDescription && !a.connected);
        auto sdp = msg.at("value").get<std::string>();
#ifdef AD_TEST_ORIGIN
        if (ui.lanTest() && a.route == 1) {
            if (ui.isDesktop(a.peer))
                fixture::directFixture(sdp, ui.fileFixtureOrigin());
            else if (!a.sender && a.mobileSender && ui.mobile(a.peer))
                fixture::directFixture(sdp, ui.fileFixtureOrigin(), true);
        }
#endif
        auth::dataFingerprint(sdp);
        socket.send(
            wire::data(5, wire::data(1, a.sid) + wire::number(2, a.sender ? 1 : 2) + wire::data(3, sdp)));
        a.localDescription = true;
    } else if (op == "connected") {
        auth::require(!a.connected && a.described && a.localDescription);
        a.connected = true;
        a.deadline = Clock::now() + 14s;
        auto pair = msg.at("pair").get<std::string>();
        auto localType = msg.at("localType").get<std::string>();
        auto remoteType = msg.at("remoteType").get<std::string>();
        auth::require(!pair.empty() && control::ice::filePair(localType, remoteType, a.route != 1) == pair);
#ifdef AD_TEST_ORIGIN
        if (ui.lanTest())
            std::cout << "file-selected " << (a.sender ? "out " : "in ") << a.route << " " << localType
                      << " " << remoteType << " " << pair << std::endl;
#endif
        a.status["pair"] = pair;
        a.status["localType"] = localType;
        a.status["remoteType"] = remoteType;
        show("authenticating");
    } else if (op == "authenticated") {
        auth::require(a.connected && !a.authenticated);
        a.authenticated = true;
        a.deadline = Clock::now() + 195s;
        show("authenticated");
        std::cout << "file-authenticated" << std::endl;
    } else if (op == "offer" || op == "sending") {
        auth::require(a.authenticated && !a.offered && a.sender == (op == "sending"));
        a.offered = true;
        auth::require(msg.at("bytes").is_number_unsigned() && msg.at("bytes") <= INT64_MAX &&
                      msg.at("count").is_number_unsigned() && msg.at("count") > 0 && msg.at("count") <= 100000);
        a.status["total"] = msg.at("bytes").get<uint64_t>();
        a.status["count"] = msg.at("count").get<unsigned>();
        if (!a.sender) {
            a.paste = msg.value("paste", false);
            a.job = msg.at("job");
            auth::require(auth::uuid(a.job));
            a.status["job"] = a.job;
            a.status["name"] = msg.at("name").get<std::string>();
            a.manifest = msg.at("manifest").get<std::string>();
            auth::require(a.batch().valid());
            auto dir = identity.effectiveDownloadDir();
            if (!ensureDirectory(dir)) {
                dir = defaultDownloadDirectory();
                if (!ensureDirectory(dir)) {
                    finish("failed");
                    return;
                }
            }
            a.status["directory"] = dir;
            beginReceipt({{"op", "accept"}, {"job", a.job}, {"directory", dir}});
        } else {
            a.manifest = msg.at("manifest").get<std::string>();
            const auto id = msg.at("sourceId").get<std::string>();
            auth::require(a.manifest.size() == 64 && RetryFile::bound(id) &&
                          (a.sourceId.empty() || a.sourceId == id));
            a.sourceId = id;
            a.status["job"] = a.job;
            a.status["name"] = msg.at("name");
            show("awaiting");
        }
    } else if (op == "inbox-checked") {
        confirmInbox(msg);
    } else if (op == "destination") {
        auth::require(a.sender && a.paste && a.authenticated && a.offered && !a.confirmed && !a.approved &&
                      a.destinationNonce.empty());
        auto label = msg.at("label").get<std::string>();
        auth::require(!label.empty() && label.size() <= 3072);
        a.destinationNonce = newId();
        a.status["destination"] = label;
        a.status["nonce"] = a.destinationNonce;
        a.deadline = Clock::now() + 170s;
        show("confirming");
        ui.requestAttention();
    } else if (op == "approved") {
        auth::require(!a.paste || a.confirmed);
        auth::require(a.sender && a.authenticated && a.offered && !a.approved && !a.manifest.empty());
        a.approved = true;
        a.deadline = Clock::now() + transfer::verificationTimeout(a.status["total"].get<uint64_t>());
        RetryFile record{local, a.peer, a.job, a.path, a.manifest, a.rate, a.additional, a.paste};
        record.sourceId = a.sourceId;
        record.count = a.status.at("count").get<uint32_t>();
        record.total = a.status.at("total").get<uint64_t>();
        if (auto it = identity.paused.find(remote); it != identity.paused.end()) {
            const auto &prior = it->second;
            auth::require(prior.job == a.job && prior.manifest == a.manifest && prior.sourceId == a.sourceId &&
                          (!prior.count || (prior.count == record.count && prior.total == record.total)));
            record.acknowledged = prior.acknowledged;
        }
        auth::require(record.validSummary());
        try {
            checkpoint(std::move(record));
        } catch (const std::exception &) {
            // The sender worker cannot start sending payload until its first
            // budget. Never grant it on failure, or retire an older checkpoint.
            a.approved = false;
            a.status["checkpointFailed"] = true;
            finish(identity.paused.contains(remote) ? "paused" : "failed");
            return;
        }
        a.nextSave = Clock::now() + 15s;
        a.status["resumable"] = true;
        show("sending");
    } else if (op == "budget-applied") {
        auth::require(a.approved && msg.at("job") == a.job && msg.at("sid") == a.sid);
        const auto generation = msg.at("generation").get<uint64_t>();
        auth::require(generation > 0 && generation <= a.generation);
        if (generation != a.generation)
            return; // A newer rate is already in transit.
        auth::require(msg.at("rate") == a.budget);
#ifdef AD_TEST_ORIGIN
        std::cout << "file-rate-applied " << (a.sender ? "upload " : "download ") << a.budget << std::endl;
#endif
        a.status["effectiveLimit"] = a.budget;
        a.status["priorityLimit"] = a.priority;
        ui.fileStatus(a.status);
    } else if (op == "cursor") {
        auth::require(a.approved && a.offered);
        auto offset = msg.at("offset").get<uint64_t>();
        auth::require(offset <= a.status["total"].get<uint64_t>());
        a.deadline = Clock::now() + transfer::verificationTimeout(offset);
#ifdef AD_TEST_ORIGIN
        std::cout << "file-cursor " << offset << std::endl;
#endif
    } else if (op == "verifying") {
        auth::require(a.offered && a.approved);
        const auto done = msg.at("bytes").get<uint64_t>(), size = msg.at("size").get<uint64_t>();
        auth::require(size <= done && done <= a.status.at("total").get<uint64_t>());
        // END_FILE being queued is not an ACK. A receiver has already
        // written these bytes; a sender must keep its last confirmed count.
        if (!a.sender)
            a.status["bytes"] = done;
        a.lastProgress = {};
        a.status.erase("speed");
        a.status.erase("eta");
        a.deadline = Clock::now() + transfer::verificationTimeout(size);
#ifdef AD_TEST_ORIGIN
        std::cout << "file-verifying" << std::endl;
#endif
        show("verifying");
    } else if (op == "progress") {
        auth::require(a.offered && a.approved);
        auto n = msg.at("bytes").get<uint64_t>();
        auth::require(msg.at("bytes").is_number_unsigned() && n >= a.previousBytes &&
                      n <= a.status.at("total").get<uint64_t>());
#ifdef AD_TEST_ORIGIN
        if (n / (64ULL << 20) != a.status.value("bytes", uint64_t{}) / (64ULL << 20))
            std::cout << "file-position " << n << std::endl;
#endif
        auto now = Clock::now();
        if (a.lastProgress != Clock::time_point{}) {
            auto dt = std::chrono::duration<double>(now - a.lastProgress).count();
            if (dt >= 0.15) {
                auto rate = uint64_t((n - a.previousBytes) / dt);
                a.status["speed"] = rate;
                a.status["eta"] = rate ? (a.status.at("total").get<uint64_t>() - n) / rate : 0;
            }
        }
        a.lastProgress = now;
        a.previousBytes = n;
        a.status["bytes"] = n;
        rememberProgress(false);
        a.deadline = Clock::now() + 190s;
        show(a.sender ? "sending" : "receiving");
    } else if (op == "complete") {
        auth::require(a.offered && (a.sender || a.approved));
        a.status["bytes"] = a.status.at("total");
        // Android's sender cancels its signal watcher only after closing its
        // peer connection. Sending End first can turn a verified CLOSE into
        // TransferInterrupted on that peer. Wait for its own End, with bounded
        // local cleanup. Never infer success from End without worker receipt.
        if (a.mobileSender && !a.remoteEnded && socket.online()) {
            a.releaseBy = Clock::now() + 1500ms;
            a.child.reset();
            a.queue.clear();
            return;
        }
        complete();
    } else if (op == "insufficient-space") {
        auth::require(!a.sender && a.connected && a.authenticated && a.offered && a.approved);
        // Preserve any receiver checkpoint. The peer still receives the normal
        // lease end; local storage details are not sent to the network.
        a.status["failureReason"] = "insufficient-space";
        finish("failed");
    } else if (op == "peer-paused") {
        auth::require(a.connected && a.authenticated && a.offered);
        if (!a.sender && a.approved) {
            // The peer owns its queue. Do not create a local sender retry,
            // release the reservation, or confer fresh write permission.
            a.status["peerPaused"] = true;
            finish("interrupted");
        } else
            failure(false);
    } else if (op == "auth-failed") {
        finish("auth-failed");
    } else if (op == "failed") {
        failure(!a.connected);
    } else
        throw auth::Invalid{};
}
void FileSession::complete() {
    auto &a = *task;
#ifdef AD_TEST_ORIGIN
    if (a.mobileSender)
        std::cout << (a.remoteEnded ? "file-mobile-end-first" : "file-mobile-end-fallback") << std::endl;
#endif
    std::cout << "file-complete" << std::endl;
    finish("complete", !a.sender && !a.remoteEnded && socket.online());
}
bool FileSession::tick() {
    if (!ui.canTransfer())
        return false;
    try {
        if (inspection)
            return pollInspection();
        if (!task)
            return false;
        if (retry != Clock::time_point{}) {
            if (Clock::now() >= retry)
                request();
            return true;
        }
        auto &a = *task;
        if (a.releaseBy != Clock::time_point{}) {
            if (a.remoteEnded || Clock::now() >= a.releaseBy)
                complete();
            return task.has_value();
        }
        if (Clock::now() >= a.deadline || (a.drainBy != Clock::time_point{} && Clock::now() >= a.drainBy)) {
#ifdef AD_TEST_ORIGIN
            std::cout << "file-timeout" << std::endl;
#endif
            failure(!a.connected);
            return task.has_value();
        }
        if (!a.child)
            return true;
        if (a.described && a.child->writable() && !a.queue.empty()) {
            a.child->send(a.queue.front().dump());
            a.queue.pop_front();
        }
        auto line = a.child->poll();
        if (!line.empty())
            handle(Json::parse(line));
        else if (a.child->exited()) {
#ifdef AD_TEST_ORIGIN
            std::cout << "file-worker-exit" << std::endl;
#endif
            failure(false);
        }
    } catch (const Failure &) {
        throw;
    } catch (const std::exception &) {
        if (task)
            finish("failed");
        else
            ui.fileStatus({{"phase", "failed"}, {"peer", remote}});
    }
    return task.has_value();
}
bool FileSession::signal(const wire::Field &envelope) {
    unsigned tag = envelope.tag;
    if (!ui.canTransfer() || (tag != 13 && tag != 7 && tag != 8 && tag != 9 && tag != 10))
        return false;
    auto body = envelope.bytes;
    try {
        auto sid = text(body, 1);
        if (tag == 13) {
            auto peer = text(body, 2);
            auto route = integer(body, 3);
#ifndef AD_TEST_ORIGIN
            if (route != 1 || ui.proxyActive()) {
                socket.send(wire::decline(sid));
                return true;
            }
#endif
            bool isCross = false;
            std::string senderName;
            {
                wire::Reader reader(body);
                while (auto f = reader.next()) {
                    if (f->tag == 4 && f->type == 0)
                        isCross = f->value == 1;
                    else if (f->tag == 5 && f->type == 2 && f->bytes.size() <= 256)
                        senderName = f->bytes;
                }
            }
            if (task || paused || peer != remote || !auth::uuid(sid) || !auth::uuid(peer) || local == peer ||
                (!isCross && !ui.listed(peer) && !ui.isActiveDesktopPeer(peer)) || route < 1 || route > 3) {
                socket.send(wire::decline(sid));
                std::cout << "file-declined" << std::endl;
                return true;
            }
            task.emplace();
            task->sid = sid;
            task->peer = peer;
            task->crossAccount = isCross;
            task->peerName = senderName;
            if (!senderName.empty())
                task->status["peerName"] = senderName;
            task->status["crossAccount"] = isCross;
            task->mobileSender = ui.mobile(peer);
            task->route = unsigned(route);
            task->deadline = Clock::now() + 12s;
            socket.send(wire::data(4, wire::data(1, sid) + wire::number(2, 1) + wire::number(4, 1)));
            show("connecting");
            return true;
        }
        if (!task || sid != task->sid || sid.empty())
            return true;
        auto &a = *task;
        if (tag == 10)
            a.remoteEnded = true;
        if (a.releaseBy != Clock::time_point{}) {
            if (a.remoteEnded)
                complete();
            return true;
        }
        if (tag == 10) {
            // A remote ICE failure can arrive before our own transport times
            // out. Only retry an accepted attempt that never reached DTLS.
            // Explicit rejection, offline/revoked peers, auth errors and user
            // decisions after connection are terminal, not a route hint.
            const auto reason = integer(body, 2);
            if (a.sender && !a.connected && a.child && a.route < 3 && reason == 1) {
                failure(true);
                return true;
            }
            if (reason == 1 && a.authenticated && a.offered && (a.sender || a.approved)) {
                // WebSocket End can overtake the final data-channel receipt.
                // Only a successful worker receipt may report completion.
                // A late progress/verification callback must not extend this
                // independent bound after the peer has ended its lease.
                if (a.drainBy == Clock::time_point{})
                    a.drainBy = Clock::now() + 2s;
            } else {
                // No grace window for a rejected or revoked lease. In
                // particular, a failed TLS setup never reached the recipient's
                // approval UI and must not be reported as an explicit refusal.
                finish(fileEndStatus(reason, a.connected, a.sender && a.status.value("resumable", false)), false);
            }
        } else if (tag == 7)
            start(body);
        else if (tag == 8) {
            auth::require(a.child && !a.described && integer(body, 2) == (a.sender ? 2 : 1));
            auto sdp = text(body, 3);
            auth::dataFingerprint(sdp);
            a.described = true;
            a.queue.push_front({{"op", "sdp"}, {"value", sdp}});
        } else if (tag == 9) {
            auth::require(a.child && ++a.candidates <= 128);
            if (!a.connected)
                a.queue.push_back(sessionSignal::ice(body));
        }
    } catch (const Failure &) {
        throw;
    } catch (const std::exception &) {
        if (task)
            finish("failed");
    }
    return true;
}
FileSessions::FileSessions(Frontend &v, SessionLink &s, Identity &id, Vault *store)
    : ui(v), socket(s), identity(id), vault(store) {
    if (ui.canTransfer()) {
        publishLimits();
        ui.preferencesStatus(identity.effectiveDownloadDir(), identity.autoClipboard);
        inboxDay = InboxPolicy::today();
        if (vault)
            ui.inboxStatus(identity.inbox.summary(inboxDay));
        ui.historyStatus(identity.history.entries());
        for (const auto &[peer, unused] : identity.paused)
            slots.push_back(std::make_unique<FileSession>(ui, socket, identity, vault, peer));
    }
}
FileSessions::~FileSessions() {
    slots.clear();
    ui.discardCommands();
}
FileSession *FileSessions::find(const std::string &peer) {
    for (auto &slot : slots)
        if (slot->remote == peer)
            return slot.get();
    return nullptr;
}
void FileSessions::collect() {
    std::erase_if(slots, [](const auto &s) { return !s->task && !s->paused; });
}
void FileSessions::publishLimits() {
    ui.fileLimitsStatus({{"upload", identity.fileLimits.upload}, {"download", identity.fileLimits.download}});
}
const char *FileSessions::setLimits(const Json &msg) {
    using Limits = transfer::FileLimits;
    if (!socket.online() || ui.sharing() || !msg.contains("owner") || msg["owner"] != identity.device)
        return "stale";
    for (const char *key : {"upload", "download", "rate"}) {
        if (!msg.contains(key) || !msg[key].is_number_unsigned() || !Limits::valid(msg[key].get<uint64_t>()))
            return "invalid";
    }
    const auto rate = msg["rate"].get<uint64_t>();
    FileSession::Attempt *current = nullptr;
    if (!msg.contains("sid") || !msg["sid"].is_string())
        return "invalid";
    if (msg["sid"] != "") {
        for (auto &s : slots) {
            if (!s->task)
                continue;
            auto &a = *s->task;
            if (a.approved && a.authenticated && a.child && msg["sid"] == a.sid && msg.contains("job") &&
                msg["job"] == a.job && msg.contains("peer") && msg["peer"] == a.peer &&
                (a.status.at("phase") == "sending" || a.status.at("phase") == "receiving"))
                current = &a;
        }
        if (!current)
            return "stale"; // A dialog for a past attempt cannot update even the global policy.
    } else if (rate || !msg.contains("job") || msg["job"] != "" || !msg.contains("peer") || msg["peer"] != "")
        return "invalid";
    RetryFile *sender = nullptr;
    if (current && current->sender) {
        auto saved = identity.paused.find(current->peer);
        if (saved == identity.paused.end() || saved->second.job != current->job)
            return "stale";
        sender = &saved->second;
    }
    const Limits next{msg["upload"].get<uint64_t>(), msg["download"].get<uint64_t>()};
    if (vault) {
        try {
            vault->saveLimits(identity, next, sender, rate);
        } catch (const std::exception &) {
            return "save-failed";
        }
    } else {
        // Only disposable, non-persistent agents lack a vault. Never tell a
        // settings dialog that a memory-only rate was stored on disk.
        if (msg.contains("request"))
            return "save-failed";
        identity.fileLimits = next;
        if (sender)
            sender->rate = rate;
    }
    if (current) {
        current->rate = rate;
        current->status["taskLimit"] = rate;
        ui.fileStatus(current->status);
    }
    publishLimits();
    return "saved";
}
void FileSessions::allocateRates() {
    using Attempt = FileSession::Attempt;
    std::vector<Attempt *> outgoing, incoming;
    for (auto &s : slots) {
        if (!s->task || !s->task->approved || !s->task->child)
            continue;
        auto &a = *s->task;
        (a.sender ? outgoing : incoming).push_back(&a);
    }
    auto cap = budget.update(outgoing.empty() ? transfer::VideoPressure{} : ui.videoPressure(),
                             unsigned(outgoing.size()), Clock::now());
    auto assign = [](const std::vector<Attempt *> &tasks, uint64_t total, uint64_t video) {
        if (tasks.empty())
            return;
        std::vector<uint64_t> caps;
        for (auto *a : tasks)
            caps.push_back(transfer::FileLimits::tighter(a->rate, video));
        auto shares = transfer::shares(total, std::move(caps));
        for (size_t i = 0; i < tasks.size(); ++i) {
            auto &a = *tasks[i];
            auto next = shares[i];
            auto priority = video && next == video && (!a.rate || video < a.rate) ? video : 0;
            if (a.generation && a.budget == next && a.priority == priority)
                continue;
            a.budget = next;
            a.priority = priority;
            // Never coalesce past 'accept' / 'confirm-path'. No transfer content
            // starts before this decision from the local Agent.
            std::erase_if(a.queue, [](const auto &m) { return m.value("op", "") == "file-rate"; });
            a.queue.push_back({{"op", "file-rate"},
                               {"sid", a.sid},
                               {"job", a.job},
                               {"rate", next},
                               {"generation", ++a.generation}});
        }
    };
    assign(outgoing, identity.fileLimits.upload, cap);
    assign(incoming, identity.fileLimits.download, 0);
}
void FileSessions::saveRevocation() {
    try {
        vault->save(identity);
    } catch (const std::exception &) {
        // Do not roll back a revocation under storage pressure. The next
        // profile save will carry the revoked state, even during a reconnect.
        retryRevocation = Clock::now() + 2s;
        ui.inboxStatus(identity.inbox.summary(InboxPolicy::today()), "failed");
        return;
    }
    retryRevocation = {};
    ui.inboxStatus(identity.inbox.summary(InboxPolicy::today()), "revoked");
}
void FileSessions::revokeInbox(const Json &msg) {
    if (!vault || !msg.contains("owner") || msg["owner"] != identity.device || !msg.contains("peer") ||
        !msg["peer"].is_string() || !msg.contains("revision") || !msg["revision"].is_string() ||
        (!(msg.contains("removed") && msg["removed"] == true) &&
         (ui.sharing() || !msg.contains("confirmed") || msg["confirmed"] != true)))
        return;
    const auto &peer = msg.at("peer").get_ref<const std::string &>();
    const auto &revision = msg.at("revision").get_ref<const std::string &>();
    if (!identity.inbox.revoke(peer, revision))
        return;
    auto route = find(peer);
    const bool active =
        route && route->task && !route->task->sender &&
        (route->task->automatic || !route->task->inboxToken.empty() || route->task->inboxQuota);
    if (active && route->task->child)
        route->task->child->cancel();
    vault->markInboxRevoked(revision);
    std::string sid;
    if (active) {
        sid = route->task->sid;
        // Include the stopped task's history in the same atomic vault save.
        route->finish("cancelled", false, false);
    } else if (route && route->task && route->task->status.contains("inboxNonce")) {
        // Revoke any open re-authorization draft for the old directory.
        route->manualOffer("confirm");
    }
    saveRevocation();
    if (!sid.empty())
        socket.send(wire::data(7, wire::data(1, sid)));
}
void FileSessions::command(const Json &msg) {
    auto op = msg.value("op", "");
    if (op == "revoke-inbox")
        return revokeInbox(msg);
    if (op == "remove-history" || op == "clear-history") {
        if (!socket.online() || ui.sharing() || !msg.contains("owner") || msg["owner"] != identity.device ||
            !msg.contains("id") || !msg["id"].is_string())
            return;
        const auto id = msg["id"].get<std::string>();
        if (op == "clear-history" && (!msg.contains("confirmed") || msg["confirmed"] != true))
            return;
        auto next = identity.history;
        if (op == "clear-history" ? next.clear(id) : next.remove(id)) {
            try {
                if (vault)
                    vault->saveHistory(identity, std::move(next));
                else
                    identity.history = std::move(next);
            } catch (const std::exception &) {
                ui.historyStatus(identity.history.entries(), true);
                return;
            }
            ui.historyStatus(identity.history.entries());
        }
        return;
    }
    if (op == "set-file-limits") {
        if (msg.contains("request") && (!msg["request"].is_string() || !auth::uuid(msg["request"].get<std::string>())))
            return;
        ui.settingsResult(msg, setLimits(msg));
        return;
    }
    if (op == "set-download-dir") {
        if (msg.contains("request") && (!msg["request"].is_string() || !auth::uuid(msg["request"].get<std::string>())))
            return;
        if (!socket.online() || !msg.contains("owner") || msg["owner"] != identity.device ||
            !msg.contains("directory") || !msg["directory"].is_string()) {
            ui.settingsResult(msg, "stale");
            return;
        }
        auto dir = msg["directory"].get<std::string>();
        if (!dir.empty() && !localPath(dir)) {
            ui.settingsResult(msg, "invalid");
            return;
        }
        const auto effective = dir.empty() ? defaultDownloadDirectory() : dir;
        if (!ensureDirectory(effective)) {
            ui.settingsResult(msg, "invalid");
            return;
        }
        if (vault) {
            try {
                vault->saveDownloadDir(identity, dir);
            } catch (const std::exception &) {
                ui.settingsResult(msg, "save-failed");
                return;
            }
        } else {
            identity.defaultDownloadDir = dir;
        }
        ui.preferencesStatus(identity.effectiveDownloadDir(), identity.autoClipboard);
        ui.settingsResult(msg, "saved");
        return;
    }
    if (op == "select-file") {
        ui.selectFile(msg.value("peer", ""));
        return;
    }
    FileSession *route = nullptr;
    if (op == "send-file") {
        // A file picker can outlive the session that opened the host panel.
        // A later connection, even to the same device, cannot inherit it.
        if (msg.contains("hostSession") &&
            (!msg.at("hostSession").is_string() || msg.contains("connectCode") ||
             !ui.isCurrentHost(msg.at("hostSession").get<std::string>(), msg.value("peer", ""))))
            return;
        if (!socket.online() || !msg.contains("owner") || msg["owner"] != identity.device)
            return;
        if (msg.contains("connectCode") && msg.at("connectCode").is_string()) {
            auto norm = wire::normalizeConnectCode(msg.at("connectCode").get<std::string>());
            if (!norm || slots.size() >= 5)
                return;
            for (auto &s : slots)
                if (s->task && s->task->connectCode == *norm) {
                    ui.selectFile(s->remote);
                    return;
                }
            slots.push_back(std::make_unique<FileSession>(ui, socket, identity, vault, std::string{}));
            route = slots.back().get();
        } else {
            const auto id = msg.value("peer", "");
            if (!auth::uuid(id) || (!ui.listed(id) && !ui.isActiveDesktopPeer(id)) || id == identity.device)
                return;
            if (find(id)) {
                ui.selectFile(id);
                return;
            }
            if (slots.size() >= 5)
                return;
            slots.push_back(std::make_unique<FileSession>(ui, socket, identity, vault, id));
            route = slots.back().get();
        }
    } else if (op == "resume-file" || op == "discard-file" || op == "relink-file") {
        auto job = msg.value("job", "");
        for (auto &s : slots)
            if (s->paused && s->paused->job == job)
                route = s.get();
    } else {
        auto sid = msg.value("sid", "");
        if (!auth::uuid(sid))
            return;
        for (auto &s : slots)
            if (s->task && s->task->localSid() == sid)
                route = s.get();
    }
    if (!route)
        return;
    try {
        route->command(msg);
    } catch (const Failure &) {
        throw;
    } catch (const std::exception &) {
        if (route->task)
            route->failure(false);
        else if (!route->paused)
            ui.fileStatus({{"phase", "failed"}, {"peer", route->remote}});
    }
}
bool FileSessions::detach() {
    bool retained = false;
    for (auto &s : slots) {
        if (s->inspection) {
            s->inspection->worker->cancel();
            s->inspection.reset();
            s->showPaused("unavailable");
        }
    }
    for (auto &s : slots)
        if (s->task) {
            auto &a = *s->task;
            if (a.releaseBy != Clock::time_point{}) {
                s->complete();
                continue;
            }
            if (a.connected && a.authenticated && a.offered && a.approved && a.child && a.lease.present() &&
                (!a.paste || (a.sender ? a.confirmed : a.status.value("phase", "") != "waiting-path")) &&
                !a.child->exited()) {
                retained = true;
            } else
                s->finish(a.sender && a.status.value("resumable", false) ? "paused" : "interrupted", false);
        }
    collect();
    return retained;
}
void FileSessions::claims(Claims &claims) const {
    for (const auto &s : slots)
        if (s->task)
            claims.add(s->task->sid, s->task->lease);
}
void FileSessions::revalidate(const std::set<std::string> &keep) {
    for (auto &s : slots)
        if (s->task && !keep.contains(s->task->sid)) {
            auto &a = *s->task;
            s->finish(a.sender && a.status.value("resumable", false) ? "paused" : "interrupted", false);
        }
    collect();
}
void FileSessions::closeAll() {
    for (auto &s : slots)
        if (s->task) {
            auto &a = *s->task;
            if (a.releaseBy != Clock::time_point{})
                s->complete();
            else
                s->finish(a.sender && a.status.value("resumable", false) ? "paused" : "interrupted",
                          socket.online());
        }
    collect();
}
void FileSessions::updateFileStorage() {
    if (!vault)
        return;
    const auto now = Clock::now();
    if (vault->fileState() != FileCommit::clean && retryFileSave != Clock::time_point{} && now >= retryFileSave) {
        // Only retry the latest local snapshot, never an old copy, an offer,
        // an approval, a file payload, or the completion receipt itself.
        vault->saveFileState(identity);
        fileSaveDelay = std::min(30u, fileSaveDelay * 2);
        retryFileSave = {};
    }
    if (vault->fileState() == FileCommit::clean) {
        if (retryFileSave != Clock::time_point{} || fileSaveDelay != 2) {
            ui.fileStorage("");
            fileSaveDelay = 2;
            retryFileSave = {};
        }
        return;
    }
    if (retryFileSave == Clock::time_point{})
        retryFileSave = now + std::chrono::seconds(fileSaveDelay);
    ui.fileStorage(vault->fileState() == FileCommit::unguarded ? "unguarded" : "pending");
}
bool FileSessions::tick() {
    if (!ui.canTransfer())
        return false;
    auto day = InboxPolicy::today();
    if (retryRevocation != Clock::time_point{} && Clock::now() >= retryRevocation)
        saveRevocation();
    if (vault && day != inboxDay) {
        inboxDay = day;
        ui.inboxStatus(identity.inbox.summary(day));
    }
    if (auto msg = ui.takeFileCommand()) {
        const auto op = msg->value("op", "");
        if (socket.online() || op == "pause-file" || op == "cancel-file" || op == "select-file" ||
            op == "revoke-inbox")
            command(*msg);
    }
    allocateRates();
    bool busy = false;
    for (auto &s : slots)
        if (s->tick())
            busy = true;
    collect();
    updateFileStorage();
    return busy;
}
bool FileSessions::signal(const wire::Field &envelope) {
    auto tag = envelope.tag;
    if (!ui.canTransfer() || (tag != 13 && (tag < 7 || tag > 10)))
        return false;
    auto sid = text(envelope.bytes, 1);
    if (tag == 13) {
        auto peer = text(envelope.bytes, 2);
        bool isCross = false;
        {
            wire::Reader reader(envelope.bytes);
            while (auto f = reader.next())
                if (f->tag == 4 && f->type == 0)
                    isCross = f->value == 1;
        }
        if (slots.size() >= 5 || find(peer) || !auth::uuid(peer) ||
            (!isCross && !ui.listed(peer) && !ui.isActiveDesktopPeer(peer))) {
            socket.send(wire::decline(sid));
            return true;
        }
        slots.push_back(std::make_unique<FileSession>(ui, socket, identity, vault, peer));
        slots.back()->signal(envelope);
        collect();
        return true;
    }
    for (auto &s : slots)
        if (s->task && s->task->sid == sid) {
            s->signal(envelope);
            collect();
            return true;
        }
    return false;
}
} // namespace ad
