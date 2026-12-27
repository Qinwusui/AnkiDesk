#pragma once
#include "codec_description.hpp"
#include <chrono>
#include <optional>
#include <vector>

namespace ad::control::video {
// The plan is fixed by both authenticated capability sets. Never promote a
// previous failure back into the candidate set. VP8 is the final safe option;
// don't force a CPU-intensive AV1 encode on a struggling fallback path.
inline unsigned alternative(unsigned codec, unsigned common) {
    auth::require(bit(codec) && (common & bit(codec)) && !(common & ~all));
    if (codec == vp8)
        return 0;
    if (codec != avc && (common & bit(avc)))
        return avc;
    return (common & bit(vp8)) ? vp8 : 0;
}
// Reliable ordered, peer-local video-recovery-v1 channel only. This is never a
// signaling, authorization, input or ICE message. Nothing is persisted.
struct RecoveryFrame {
    enum Kind : unsigned { failure = 1, offer, answer, decoded, committed };
    unsigned kind, revision, codec;
    std::string sdp;
    wire::Bytes encode() const {
        auth::require(kind >= failure && kind <= committed && revision >= 1 && revision <= 2 && bit(codec) &&
                      sdp.size() <= 16000 &&
                      (sdp.empty() == (kind == failure || kind == decoded || kind == committed)));
        return wire::number(1, kind) + wire::number(2, revision) + wire::number(3, codec) +
               (sdp.empty() ? wire::Bytes{} : wire::data(4, sdp));
    }
    static RecoveryFrame parse(wire::View bytes) {
        auth::require(bytes.size() <= 16100);
        auto k = wire::single(bytes, 0, 1).value, r = wire::single(bytes, 0, 2).value,
             c = wire::single(bytes, 0, 3).value;
        auth::require(k <= committed && r <= 2 && c <= av1);
        RecoveryFrame msg{unsigned(k), unsigned(r), unsigned(c), {}};
        if (k == offer || k == answer)
            msg.sdp = wire::single(bytes, 2, 4).bytes;
        auth::require(msg.encode() == bytes);
        return msg;
    }
};
// A codec change is not an ICE restart, display switch or a new track.
// Both SDP directions retain their original m-line order, transport and track.
inline void validateReplacement(wire::View prior, wire::View next, wire::View fp, unsigned codec,
                                bool offer) {
    auth::require(auth::descriptionFingerprint(next, true) == fp &&
                  auth::descriptionFingerprint(prior, true) == fp);
    validateDescription(next, codec, offer);
    auto identity = [](wire::View sdp) {
        std::vector<wire::View> ids;
        unsigned mids = 0, credentials = 0;
        while (!sdp.empty()) {
            auto end = sdp.find('\n');
            auto line = sdp.substr(0, end);
            sdp.remove_prefix(end == sdp.npos ? sdp.size() : end + 1);
            if (line.ends_with('\r'))
                line.remove_suffix(1);
            if (line.starts_with("m=application ")) {
                // The chosen transport port may change after ICE gathering.
                auto tail = line.substr(14);
                auto endPort = tail.find(' ');
                auth::require(endPort > 0 && endPort <= 5 && tail.front() != '0' &&
                              tail.substr(0, endPort).find_first_not_of("0123456789") == tail.npos &&
                              tail.substr(endPort) == " UDP/DTLS/SCTP webrtc-datachannel");
                ids.push_back("m=application");
            } else if (line.starts_with("m="))
                ids.push_back(line.substr(0, line.find(' ')));
            if (line.starts_with("a=mid:") || line.starts_with("a=msid:") ||
                line.starts_with("a=ice-ufrag:") || line.starts_with("a=ice-pwd:") ||
                line.starts_with("a=group:") || line.starts_with("a=setup:") ||
                line.starts_with("a=sctp-port:")) {
                ids.push_back(line);
                mids += line.starts_with("a=mid:");
                credentials += line.starts_with("a=ice-pwd:");
            }
        }
        auth::require(mids == 2 && credentials > 0 && ids.size() <= 24);
        return ids;
    };
    auth::require(identity(prior) == identity(next));
}
class Recovery {
  public:
    using Time = std::chrono::steady_clock::time_point;
    enum Stage {
        running,
        requested,
        awaitingAnswer,
        awaitingFrame,
        awaitingReceipt,
        awaitingEpoch,
        awaitingCommit
    };

  private:
    bool host;
    unsigned common, active, epoch = 0;
    Stage stage = running;
    Time deadline{};
    void check(const RecoveryFrame &msg, unsigned kind) const {
        auth::require(msg.kind == kind && msg.revision == epoch + 1 && msg.codec == next() && msg.codec);
    }
    void finish() {
        active = next();
        ++epoch;
        stage = running;
    }

  public:
    Recovery(bool host, unsigned common, unsigned initial) : host(host), common(common), active(initial) {
        auth::require((!active && !common) || (bit(active) && (common & bit(active)) && !(common & ~all)));
    }
    bool pending() const { return stage != running; }
    bool expired(Time now) const { return pending() && now >= deadline; }
    unsigned current() const { return active; }
    unsigned revision() const { return epoch; }
    unsigned next() const { return active ? alternative(active, common) : 0; }
    Stage state() const { return stage; }
    RecoveryFrame request(Time now) {
        auth::require(!host && !pending() && next());
        stage = requested;
        deadline = now + std::chrono::seconds(12);
        return {RecoveryFrame::failure, epoch + 1, next(), {}};
    }
    bool requestedByViewer(const RecoveryFrame &msg) const {
        auth::require(host);
        check(msg, RecoveryFrame::failure);
        // A decoder may have failed at the same instant as the encoder.
        auth::require(stage == running || stage == awaitingAnswer);
        return stage == running;
    }
    RecoveryFrame start(std::string sdp, Time now) {
        auth::require(host && !pending() && next() && !sdp.empty());
        stage = awaitingAnswer;
        deadline = now + std::chrono::seconds(12);
        return {RecoveryFrame::offer, epoch + 1, next(), std::move(sdp)};
    }
    void accept(const RecoveryFrame &msg, Time now) {
        auth::require(!host && (stage == running || stage == requested) && !expired(now));
        check(msg, RecoveryFrame::offer);
        if (stage == running)
            deadline = now + std::chrono::seconds(12);
        stage = awaitingFrame;
    }
    RecoveryFrame respond(std::string sdp) const {
        auth::require(!host && stage == awaitingFrame && !sdp.empty());
        return {RecoveryFrame::answer, epoch + 1, next(), std::move(sdp)};
    }
    void answered(const RecoveryFrame &msg, Time now) {
        auth::require(host && stage == awaitingAnswer && !expired(now));
        check(msg, RecoveryFrame::answer);
        stage = awaitingReceipt;
    }
    RecoveryFrame rendered(Time now) {
        auth::require(!host && stage == awaitingFrame && !expired(now));
        stage = awaitingCommit;
        return {RecoveryFrame::decoded, epoch + 1, next(), {}};
    }
    void receipt(const RecoveryFrame &msg, Time now) {
        auth::require(host && stage == awaitingReceipt && !expired(now));
        check(msg, RecoveryFrame::decoded);
        stage = awaitingEpoch;
    }
    RecoveryFrame commit(bool confirmed, Time now) {
        auth::require(host && stage == awaitingEpoch && confirmed && !expired(now));
        finish();
        return {RecoveryFrame::committed, epoch, active, {}};
    }
    void committed(const RecoveryFrame &msg, Time now) {
        auth::require(!host && stage == awaitingCommit && !expired(now));
        check(msg, RecoveryFrame::committed);
        finish();
    }
};
} // namespace ad::control::video
