#pragma once
#include "../transfer/deadlines.hpp"
#include "../transfer/file_limits.hpp"
#include "../transfer/selection.hpp"
// Local-only preflight for a paused sender. The Agent sends no ICE, session
// material or authorization. Only the Agent receives the manifest and local object digests.
// The actual send re-opens the source, checks the manifest again and verifies
// the receiver's prefix under a new, independently authorized connection.
static bool inspectSource(const Json &init) {
    if (init.at("op") != "inspect-source")
        return false;
    const auto request = init.at("request").get<std::string>();
    t::require(init.size() == 4 && auth::uuid(request));
    t::Selection files(init.at("path").get<std::string>(),
                       init.at("additional").get<std::vector<std::string>>());
    emit({{"op", "source-manifest"}, {"request", request}, {"manifest", t::hex(files.manifest.hash.value())},
          {"sourceId", files.sourceId()}});
    return true;
}
static Json decision(Clock::time_point until = Clock::now() + 180s) {
    for (;;) {
        Json msg = command(until);
        if (msg.at("op") != "ice")
            return msg;
    }
}
// Each transfer worker is a separate process. The first rate is a barrier:
// even a tiny transfer must not send content before the Agent allocates its
// share. Later updates are ordered, local IPC only (never WebRTC commands).
class FileRateControl {
    std::string sid, job;
    uint64_t applied = 0, generation = 0;
    Clock::time_point nextPoll{};
    void apply(const Json &msg) {
        t::require(msg.at("op") == "file-rate" && msg.at("job") == job && msg.at("sid") == sid &&
                   msg.at("generation").is_number_unsigned() && msg.at("rate").is_number_unsigned());
        auto seq = msg.at("generation").get<uint64_t>();
        auto rate = msg.at("rate").get<uint64_t>();
        t::require(seq > generation && rate <= t::FileLimits::maxRate &&
                   (!rate || rate >= t::FileLimits::minRate / 5));
        generation = seq;
        applied = rate;
        emit({{"op", "budget-applied"},
              {"sid", sid},
              {"job", job},
              {"generation", generation},
              {"rate", applied}});
    }

  public:
    FileRateControl(std::string id, std::string task) : sid(std::move(id)), job(std::move(task)) {}
    void start() { apply(decision()); }
    uint64_t pollRate() {
        const auto now = Clock::now();
        if (now < nextPoll)
            return applied;
        nextPoll = now + 50ms;
        for (int i = 0; i < 8; ++i) {
#ifdef _WIN32
            if (!available())
                break;
#else
            pollfd fd{0, POLLIN, 0};
            if (input.find('\n') == input.npos && (poll(&fd, 1, 0) <= 0 || !(fd.revents & POLLIN)))
                break;
#endif
            auto update = command(now + 1s);
            if (update.at("op") != "ice")
                apply(update);
        }
        return applied;
    }
};
static void transferFiles(Json &init, t::Wire &wire, const std::string &mine, const std::string &theirs,
                          auth::Secret<32> &secret, auto timeout) {
    auto sid = init.at("sid").get<std::string>(), local = init.at("local").get<std::string>(),
         peer = init.at("peer").get<std::string>();
    bool sender = init.at("sender").get<bool>();
    auth::Binding binding(auth::Binding::Purpose::file, sid, sender ? local : peer, sender ? peer : local,
                          sender ? mine : theirs, sender ? theirs : mine);
    auth::authenticateFile(wire, sender ? auth::Role::initiator : auth::Role::responder, binding, secret);
    emit({{"op", "authenticated"}});
    timeout(190s);
    bool checking = false;
    uint64_t verifyingThrough = 0;
    auto cursorReady = [&](uint64_t offset) {
        // Both peers may need to hash a large partial file before the next
        // chunk. Extend only that bounded wait, never the consent timer.
        timeout(t::verificationTimeout(offset));
        emit({{"op", "cursor"}, {"offset", offset}});
        checking = true;
    };
    auto verifying = [&](uint64_t done, uint64_t size) {
        // Avoid one IPC message per tiny file. This is a local-only status;
        // the receipt still comes from the receiver after its hash check.
        if (size < 64u * 1024 * 1024)
            return;
        timeout(t::verificationTimeout(size));
        if (sender)
            verifyingThrough = done;
        emit({{"op", "verifying"}, {"bytes", done}, {"size", size}});
        checking = true;
    };
    auto last = Clock::now() - 1s;
    auto progress = [&](uint64_t size) {
        // Queued ACKs for the final chunks may arrive after END_FILE. They
        // do not finish verification or shorten the large-file timeout.
        if (verifyingThrough && size <= verifyingThrough)
            return;
        verifyingThrough = 0;
        if (checking)
            timeout(190s);
        if (checking || Clock::now() - last >= 250ms) {
            checking = false;
            emit({{"op", "progress"}, {"bytes", size}});
            last = Clock::now();
        }
    };
    if (sender) {
        auto job = init.at("job").get<std::string>();
        t::require(auth::uuid(job));
        t::Selection files(init.at("path").get<std::string>(),
                           init.value("additional", std::vector<std::string>{}));
        auto digest = t::hex(files.manifest.hash.value());
        const auto sourceId = files.sourceId();
        // Re-opened after signaling and authentication. Check the same binding
        // again here, before the peer sees an offer or can approve a retry.
        t::require((init.at("manifest") == "" && init.at("sourceId") == "") ||
                   (init.at("manifest") == digest && init.at("sourceId") == sourceId));
        emit({{"op", "sending"},
              {"bytes", files.manifest.total},
              {"count", files.manifest.entries.size()},
              {"name", t::utf8(files.manifest.entries.front().name)},
              {"folder", files.manifest.entries.front().directory},
              {"sourceId", sourceId},
              {"manifest", digest}});
        t::Sender tx(wire);
        FileRateControl rate(sid, job);
        tx.paste = init.value("paste", false);
        tx.confirmDestination = [&](const std::u16string &label) {
            emit({{"op", "destination"}, {"label", t::utf8(label)}});
            auto answer = decision();
            return answer.at("op") == "confirm-path" && answer.value("job", "") == job;
        };
        tx.approved = [&] {
            timeout(t::verificationTimeout(files.manifest.total));
            emit({{"op", "approved"}});
            rate.start();
        };
        tx.cursorReady = cursorReady;
        tx.progress = progress;
        tx.verifying = verifying;
        tx.limit = [&] { return rate.pollRate(); };
        tx.run(t::utf16(job), files.manifest, files);
    } else {
        auto offer = t::readOffer(wire);
        t::Manifest validation;
        validation.add({-1, offer.summary, false, offer.bytes, 0});
        emit({{"op", "offer"},
              {"name", t::utf8(offer.summary)},
              {"bytes", offer.bytes},
              {"count", offer.count},
              {"job", t::utf8(offer.id)},
              {"manifest", offer.hash},
              {"paste", offer.paste}});
        t::BatchKey receipt;
        auto &hex = init.at("receiptKey").get_ref<std::string &>();
        t::require(hex.size() == 64 &&
                   sodium_hex2bin(receipt.bytes.data(), 32, hex.data(), 64, nullptr, nullptr, nullptr) == 0);
        sodium_memzero(hex.data(), hex.size());
        std::unique_ptr<t::DiskSink> destination;
        std::string directory;
        // A preflight opens and retains the actual directory handle but never
        // publishes an ACCEPT or creates a staging file. Only the local Agent
        // can commit the exact request after persisting the grant/charge.
        auto until = Clock::now() + 180s;
        for (unsigned attempts = 0; attempts < 5 && !destination; attempts++) {
            auto response = decision(until);
            auto op = response.at("op");
            if (op != "accept" && op != "check-inbox") {
                wire.send(t::Bytes{t::stop, 2});
                emit({{"op", "declined"}});
                throw t::Interrupted("declined");
            }
            t::require(response.at("job") == t::utf8(offer.id));
            directory = response.at("directory").get<std::string>();
            if (op == "accept") {
                destination = std::make_unique<t::DiskSink>(directory, local, peer, offer, receipt);
                break;
            }
            auto check = response.at("check").get<std::string>();
            t::require(auth::uuid(check) && response.at("sid") == sid);
            std::string id;
            try {
                destination = std::make_unique<t::DiskSink>(directory, local, peer, offer, receipt);
                id = destination->folderIdentity();
                auto expected = response.value("folderId", "");
                if (expected.empty())
                    destination->requireEmptyInbox();
                else
                    t::require(expected == id);
                if (response.value("resume", false))
                    t::require(destination->hasPartial());
            } catch (const std::exception &) {
                destination.reset();
                id.clear();
            }
            emit({{"op", "inbox-checked"},
                  {"job", t::utf8(offer.id)},
                  {"sid", sid},
                  {"check", check},
                  {"folderId", id}});
            if (!destination)
                continue;
            auto commit = decision(until);
            t::require(commit.at("sid") == sid && commit.at("job") == t::utf8(offer.id) &&
                       commit.at("check") == check);
            if (commit.at("op") == "retry-inbox") {
                destination.reset();
                continue;
            }
            t::require(commit.at("op") == "commit-inbox" && commit.at("folderId") == id);
        }
        t::require(destination != nullptr);
        auto &sink = *destination;
        std::u16string label;
        if (offer.paste) {
            // Disclose only the selected folder name after sender confirmation.
            auto trimmed = directory.substr(0, directory.find_last_not_of("/\\") + 1);
            auto leaf = t::utf16(trimmed.substr(trimmed.find_last_of("/\\") + 1));
            t::require(t::validLabel(leaf));
            label = std::move(leaf);
        }
        t::Receiver rx(wire);
        FileRateControl rate(sid, t::utf8(offer.id));
        rate.start();
        rx.limit = [&] { return rate.pollRate(); };
        rx.cursorReady = cursorReady;
        rx.progress = progress;
        rx.verifying = verifying;
        rx.receiveApproved(offer, sink, label);
        sink.complete();
    }
}
