#pragma once
#include "cpace.hpp"
#include "display_session.hpp"
#include "../agent/signal.hpp"

// Wire format: proto/ankidesk/session/v1/session.proto. Account proof is
// scoped to a user-confirmed single session; it is not a persistent trust.
namespace ad::control {
using namespace ad::wire;
using auth::require;
inline View raw(auth::View v) { return {reinterpret_cast<const char *>(v.data()), v.size()}; }
inline View body(View frame, unsigned kind) {
    auto f = single(frame, 2);
    require(f.tag == kind);
    return f.bytes;
}
// A clean close must be an explicit bounded Disconnect. Closing an input
// channel, a stalled encoder or losing ICE is not evidence of user intent.
inline bool explicitDisconnect(View frame) noexcept {
    if (frame.empty() || frame.size() > 1024)
        return false;
    try {
        auto msg = body(frame, 8);
        if (msg.empty())
            return true;
        auto reason = single(msg, 2);
        return reason.tag == 1 && reason.bytes.size() <= 512;
    } catch (...) {
        return false;
    }
}
inline auth::View field(View bytes, unsigned tag, size_t size) {
    auto v = single(bytes, 2, tag).bytes;
    require(v.size() == size);
    return auth::view(v);
}
inline auth::View associated(View bytes) {
    Reader r(bytes);
    bool found = false;
    auth::View value;
    while (auto f = r.next())
        if (f->tag == 2) {
            require(!found && f->type == 2 && f->bytes.size() <= 4096);
            found = true;
            value = auth::view(f->bytes);
        }
    return value;
}
// The media process needs only authenticated capabilities. A password proof
// is computed by the Agent; it never delegates a reusable key to the renderer.
class Grant {
    bool accepted, pulse, demand = false, received = false, systemActions = false, secureAttention = false;
    DisplayLayout layout;

  public:
    Grant(bool hostVerified, bool requestPulse) : accepted(hostVerified), pulse(requestPulse) {}
    const DisplayLayout &displays() const {
        require(received && accepted);
        return layout;
    }
    bool verifyServer(View frame, unsigned expectedDisplays = 1) {
        require(!accepted && !received);
        received = true;
        auto result = body(frame, 4);
        require(single(result, 0, 1).value == 1);
        Reader fields(result);
        while (auto f = fields.next())
            if (f->tag == 2)
                require(f->type == 0 && f->value == 0);
        auto capabilities = single(result, 2, 4).bytes;
        require(single(capabilities, 0, 1).value == 1);
        bool seen[7]{}, has[7]{};
        bool echo = false, seenSecure = false, hasSecure = false;
        Reader caps(capabilities);
        while (auto field = caps.next()) {
            if (field->tag == 13) {
                require(field->type == 0 && field->value <= 1 && !seenSecure);
                seenSecure = true;
                hasSecure = field->value == 1;
            } else if (field->tag == 12) {
                require(expectedDisplays > 1 && field->type == 2 && layout.size() < 3);
                layout.push_back(DisplaySlot::parse(field->bytes));
            } else if (field->tag == 11) {
                require(pulse && !echo && field->type == 0 && field->value == 1);
                echo = true;
            } else if (field->tag == 10) {
                require(field->type == 0 && field->value <= 1 && !seen[0]);
                seen[0] = true;
                demand = field->value == 1;
            } else if (field->tag >= 2 && field->tag <= 6) {
                require(field->type == 0 && field->value <= 1 && !seen[field->tag]);
                seen[field->tag] = true;
                has[field->tag] = field->value == 1;
            }
        }
        if (expectedDisplays != 1) {
            validateLayout(layout, expectedDisplays);
            require(echo && demand);
        }
        accepted = true;
        pulse = echo;
        const bool control = has[2] && has[3] && has[5];
        systemActions = control && expectedDisplays == 1 && has[6];
        secureAttention = control && hasSecure;
        return control;
    }
    bool navigationAllowed(bool android) const { return android && received && verified() && systemActions; }
    bool secureAttentionAllowed() const { return received && verified() && secureAttention; }
    bool pulseSupported() const { return verified() && pulse; }
    bool demandSupported() const { return verified() && demand; }
    bool verified() const { return accepted; }
    Bytes viewGrant(unsigned width, unsigned height, bool allowInput = false,
                    const DisplayLayout &screens = {}, bool allowSecureAttention = false) const {
        require(verified() && !received && width >= 2 && height >= 2 && width <= 8192 && height <= 8192);
        // Do not advertise input capabilities for view-only sessions.
        auto grants = number(1, 1);
        if (pulse)
            grants += number(11, 1);
        if (allowInput) {
            grants += number(2, 1) + number(3, 1) + number(5, 1);
            if (allowSecureAttention)
                grants += number(13, 1);
        }
        grants += number(7, width) + number(8, height) + number(10, 1);
        if (!screens.empty()) {
            require(pulse);
            validateLayout(screens, unsigned(screens.size()));
            for (const auto &screen : screens)
                grants += data(12, screen.encode());
        }
        return data(4, number(1, 1) + data(4, grants));
    }
};
// Proto3 omits kind zero (permanent). Never treat a malformed or duplicate
// field as a request for permanent access, or accept an implicit resume.
inline unsigned credentialKind(View frame) {
    Reader fields(body(frame, 1));
    bool seen = false;
    unsigned kind = 0;
    while (auto f = fields.next()) {
        if (f->tag == 3) {
            require(!seen && f->type == 0 && f->value <= 2);
            kind = unsigned(f->value);
            seen = true;
        } else
            require(f->tag == 1 || f->tag == 2 || f->tag == 5);
    }
    return kind;
}
class Handshake {
    enum class State { initial, hello, proof, verified, failed };
    State state = State::initial;
    const auth::Role role;
    const unsigned kind;
    auth::Binding binding;
    auth::Exchange exchange;
    auth::Key expected;
    auth::Secret<32> pathKey;
    void derivePathKey(const auth::Key &key) {
        const auto domain = auth::view("AnkiDesk/desktop/ice-restart/1");
        auth::Bytes context;
        auth::add(context, domain);
        auth::add(context, binding.ci);
        require(crypto_generichash(pathKey.data.data(), pathKey.data.size(), context.data(), context.size(),
                                   key.data.data(), key.data.size()) == 0);
    }
    Bytes preferences;
    bool demand = false, pulse = false;
    void enter(State from, auth::Role permitted) {
        bool ok = state == from && role == permitted;
        state = State::failed;
        require(ok);
    }
    void checkProof(auth::View proof) {
        auto ok = auth::equal(expected.data, proof);
        expected.clear();
        require(ok);
    }

  public:
    Handshake(auth::Role role, auth::Binding binding, auth::Secret<32> &sessionSecret)
        : role(role), kind(2), binding(std::move(binding)),
          exchange(sessionSecret.data, this->binding.ci, auth::view(this->binding.session)) {
        const bool good = !sodium_is_zero(sessionSecret.data.data(), 32);
        sessionSecret.clear();
        require(good && auth::uuid(this->binding.session));
    }
    Handshake(auth::Role role, auth::Binding binding, auth::View password, unsigned mode)
        : role(role), kind(mode), binding(std::move(binding)),
          exchange(password, this->binding.ci, auth::view(this->binding.session)) {
        require(kind <= 1 && !password.empty() && password.size() <= 512 &&
                auth::uuid(this->binding.session));
        if (kind == 1)
            require(password.size() == 8 && std::all_of(password.begin(), password.end(),
                                                        [](auto c) { return c >= '0' && c <= '9'; }));
    }
    Bytes clientHello(bool requestPulse = false, Bytes options = {}) {
        enter(State::initial, auth::Role::initiator);
        state = State::hello;
        pulse = requestPulse;
        require(options.size() <= 64);
        preferences = std::move(options);
        return data(1, data(1, raw(exchange.share())) +
                           (preferences.empty() ? Bytes{} : data(2, preferences)) +
                           (kind ? number(3, kind) : Bytes{}) + (requestPulse ? number(5, 1) : Bytes{}));
    }
    Bytes serverHello(View frame, View options = {}) {
        require(options.size() <= 64);
        enter(State::initial, auth::Role::responder);
        auto msg = body(frame, 1);
        require(credentialKind(frame) == kind);
        Reader r(msg);
        while (auto f = r.next()) {
            if (f->tag == 5) {
                require(!pulse && f->type == 0 && f->value == 1);
                pulse = true;
            } else
                require(f->tag <= 3);
        }
        auth::Key key, mac;
        exchange.finish(key, role, field(msg, 1, 32), auth::view(options), associated(msg));
        derivePathKey(key);
        auth::confirmation(mac, role, key, binding.ci);
        auth::confirmation(expected, auth::Role::initiator, key, binding.ci);
        state = State::proof;
        return data(2, data(1, raw(exchange.share())) + (options.empty() ? Bytes{} : data(2, options)) +
                           data(3, raw(mac.data)));
    }
    Bytes clientProof(View frame) {
        enter(State::hello, auth::Role::initiator);
        auto msg = body(frame, 2);
        auth::Key key, mac;
        exchange.finish(key, role, field(msg, 1, 32), auth::view(preferences), associated(msg));
        auth::confirmation(expected, auth::Role::responder, key, binding.ci);
        checkProof(field(msg, 3, 64));
        derivePathKey(key);
        auth::confirmation(mac, role, key, binding.ci);
        state = State::proof;
        return data(3, data(1, raw(mac.data)));
    }
    void verifyClient(View frame) {
        enter(State::proof, auth::Role::responder);
        checkProof(field(body(frame, 3), 1, 64));
        state = State::verified;
    }
    bool verifyServer(View frame) {
        enter(State::proof, auth::Role::initiator);
        Grant result(false, pulse);
        auto enabled = result.verifyServer(frame);
        demand = result.demandSupported();
        pulse = result.pulseSupported();
        state = State::verified;
        return enabled;
    }
    bool verified() const { return state == State::verified; }
    // On the initiator the responder proof has been checked by clientProof;
    // the responder must first have verified the initiator proof. Only the
    // Agent retains this exporter and may use it after the grant is active.
    void takePathKey(auth::Secret<32> &dest) {
        require(pulse && (verified() || (role == auth::Role::initiator && state == State::proof)) &&
                !sodium_is_zero(pathKey.data.data(), pathKey.data.size()));
        dest.data = pathKey.data;
        pathKey.clear();
    }
    bool pulseRequested() const {
        require(state == State::proof || verified());
        return pulse;
    }
    bool pulseSupported() const { return verified() && pulse; }
    bool demandSupported() const { return verified() && demand; }
    Bytes viewGrant(unsigned w, unsigned h, bool control = false, bool allowSecureAttention = false) const {
        require(verified() && role == auth::Role::responder);
        return Grant(true, pulse).viewGrant(w, h, control, {}, allowSecureAttention);
    }
};
inline Bytes description(bool offer, View sdp) { return data(5, number(1, offer ? 1 : 2) + data(2, sdp)); }
inline View readDescription(View frame, bool offer, View fingerprint) {
    auto message = body(frame, 5);
    require(single(message, 0, 1).value == (offer ? 1u : 2u));
    auto sdp = single(message, 2, 2).bytes;
    require(auth::descriptionFingerprint(sdp, true) == fingerprint);
    return sdp;
}
} // namespace ad::control
