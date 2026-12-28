#pragma once
#include "../transfer/send.hpp"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#elif defined(AD_DC_LOOPBACK) && defined(AD_PATTERN_ONLY) && defined(AD_TEST_ORIGIN)
#include <poll.h>
#include "../tests/loopback_link.hpp"
#include <unistd.h>
#else
#error This worker requires Windows or the isolated transport probe
#endif
#include "../session/cpace.hpp"
#include "../session/input_session.hpp"
#include "../session/display_demand.hpp"
#include "../session/pulse.hpp"
#include "../session/display_session.hpp"
#include "turn_tls.hpp"
#include "relay_ice.hpp"
#include "../agent/proxy_json.hpp"
#include "ice_restart_dc.hpp"
#include "../session/ice_gather.hpp"
#include <rtc/rtc.h>
#ifdef AD_PATTERN_ONLY
#include "../tests/input_probe.hpp"
#endif
#include <nlohmann/json.hpp>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <iostream>
#include <mutex>
#include <cstdio>
#include <fcntl.h>
#ifdef _WIN32
#include <io.h>
#endif
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Json = nlohmann::json;
namespace t = ad::transfer;
namespace auth = ad::auth;
static void emit(const Json &msg) {
    std::cout << msg.dump() << '\n' << std::flush;
    t::require(std::cout.good());
}
#include "clipboard.hpp"
static std::string input;
static bool available() {
    if (input.find('\n') != input.npos)
        return true;
#ifdef _WIN32
    DWORD n = 0;
    t::require(PeekNamedPipe(GetStdHandle(STD_INPUT_HANDLE), nullptr, 0, nullptr, &n, nullptr));
    return n > 0;
#else
    pollfd wait{STDIN_FILENO, POLLIN, 0};
    return poll(&wait, 1, 0) > 0;
#endif
}
static Json command(Clock::time_point until) {
    while (Clock::now() < until) {
        auto end = input.find('\n');
        if (end != input.npos) {
            auto msg = Json::parse(input.begin(), input.begin() + end, nullptr, false);
            sodium_memzero(input.data(), end);
            input.erase(0, end + 1);
            t::require(msg.is_object());
            return msg;
        }
        if (!available()) {
            std::this_thread::sleep_for(10ms);
            continue;
        }
        char buf[8192];
#ifdef _WIN32
        DWORD n = 0;
        t::require(ReadFile(GetStdHandle(STD_INPUT_HANDLE), buf, sizeof(buf), &n, nullptr) && n);
#else
        auto n = read(STDIN_FILENO, buf, sizeof(buf));
        t::require(n > 0);
#endif
        input.append(buf, n);
        sodium_memzero(buf, n);
        t::require(input.size() < 131072);
    }
    throw t::Interrupted("ipc timeout");
}
static std::string escape(std::string_view text) {
    std::string out;
    const char *hex = "0123456789ABCDEF";
    for (unsigned char c : text) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.')
            out += char(c);
        else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}
// One worker owns one connection. A file connection rejects every remote track;
// a viewer still needs a verified grant before enabling its track callback.
class Channel : public t::Wire {
    const bool desktop, hosting;
    std::unique_ptr<ad::turn::Relay> tls;
    std::string tlsOrigin, tlsCertificate;
    ad::proxy::WireProxy tlsProxy;
    unsigned initialBridgePort = 0;
    bool requireRelay = false, selectedRelay = false, budgetRelay = false;
    bool rotationHold = false, inBandRelay = false;
    std::optional<std::string> rotationOffer;
    std::vector<std::pair<std::string, std::string>> rotationCandidates;
    std::vector<ad::media::RelayIce> pendingIce;
    Clock::time_point nextPathCheck{};
    std::unique_ptr<ad::media::DcIceRestart> restart;
    std::pair<unsigned, unsigned> renewBridge() {
        gathered = false;
        if (!pendingIce.empty()) {
            std::vector<std::string> urls;
            std::unique_ptr<ad::turn::Relay> next;
            std::string nextOrigin;
            for (const auto &entry : pendingIce) {
                auto url = entry.url;
                if (url.starts_with("stun:"))
                    continue;
                if (url.starts_with("turns:")) {
                    t::require(!next);
                    nextOrigin = url;
                    next = std::make_unique<ad::turn::Relay>(url, tlsCertificate, tlsProxy);
                    url = next->url();
                }
                t::require(url.starts_with("turn:") && url.find("transport=tcp") == url.npos);
                urls.push_back("turn:" + escape(entry.username) + ":" + escape(entry.credential) + "@" + url.substr(5));
            }
            // Keep the bind policy of this authenticated connection. A
            // proxy-only worker cannot silently introduce a direct UDP path.
            t::require(!tlsProxy.active() || (next && urls.size() == 1));
            std::vector<const char *> servers;
            for (const auto &url : urls)
                servers.push_back(url.c_str());
            t::require(rtcSetIceServers(pc, servers.data(), int(servers.size())) >= 0);
            if (next) {
                tlsOrigin = std::move(nextOrigin);
                initialBridgePort = next->localPort();
            }
            tls = std::move(next);
            pendingIce.clear();
            for (auto &url : urls)
                ad::proxy::wipeString(url);
            return {0, 0};
        }
        if (!tls)
            return {0, 0};
        // Each bridge accepts exactly one local ICE socket. Never rebind it
        // from an incoming Allocate, or accept an upstream chosen by the peer.
        auto next = std::make_unique<ad::turn::Relay>(tlsOrigin, tlsCertificate, tlsProxy);
        if (next->localPort() == initialBridgePort)
            next = std::make_unique<ad::turn::Relay>(tlsOrigin, tlsCertificate, tlsProxy);
        const auto previousPort = initialBridgePort;
        tls = std::move(next);
        initialBridgePort = tls->localPort();
        return {previousPort, initialBridgePort};
    }
    const char *labelName() const { return desktop ? "control" : "file-stream"; }
    std::atomic_int keys{-1}, pointer{-1};
    int pc = -1;
    std::atomic_int dc{-1}, clip{-1};
    std::atomic_bool gathered{false}, invalid{false}, opened{false};
    std::atomic_bool remoteStop{false}, streaming{false};
    std::mutex lock;
    std::condition_variable cv;
    std::deque<t::Bytes> packets;
    struct DisplayInput {
        unsigned slot;
        bool pointer;
        std::string payload;
    };
    std::deque<DisplayInput> routed;
    std::mutex routeLock;
    std::atomic_bool multiple{false};
    unsigned revision = 0, mask = 0;
    void fail() {
        invalid = true;
        cv.notify_all();
    }
    static Channel &self(void *p) { return *static_cast<Channel *>(p); }
    void bind(int id) {
        int none = -1;
        char label[64]{};
        rtcReliability rel{};
        if (id < 0 || rtcGetDataChannelLabel(id, label, 64) < 0 ||
            rtcGetDataChannelReliability(id, &rel) < 0) {
            fail();
            return;
        }
        if (desktop && !strcmp(label, "exchange-v1")) {
            if (!exchange.pending.allowed() || rel.unordered || rel.unreliable ||
                !clip.compare_exchange_strong(none, id)) {
                rtcDeleteDataChannel(id);
                return;
            }
            rtcSetUserPointer(id, this);
            rtcSetClosedCallback(id, [](int, void *p) { self(p).exchange.pending.fail(); });
            rtcSetMessageCallback(id, [](int, const char *data, int n, void *p) {
                auto &pending = self(p).exchange.pending;
                if (n < 1)
                    pending.fail();
                else
                    pending.push(data, size_t(n));
            });
            return;
        }
        if (hosting && (!strcmp(label, "input") || !strcmp(label, "pointer"))) {
            // No packets are retained until the approved source is live.
            bool input = !strcmp(label, "input");
            auto &side = input ? keys : pointer;
            if (rel.unordered == input || (input && rel.unreliable) ||
                !side.compare_exchange_strong(none, id)) {
                fail();
                return;
            }
            rtcSetUserPointer(id, this);
            rtcSetMessageCallback(id, [](int channel, const char *data, int n, void *p) {
                auto &s = self(p);
                if (!data || n <= 0 || n > (s.multiple ? 4222 : 4217)) {
                    s.fail();
                    return;
                }
                std::lock_guard guard(s.routeLock);
                const bool multi = s.multiple;
                auto payload = s.pulse.unwrap(std::string_view(data, size_t(n)));
                if (!payload.empty()) {
                    if (multi) {
                        try {
                            unsigned index = 0;
                            if (!ad::control::DisplaySession::decodeInput(payload, s.revision, s.mask, index))
                                return;
                            if (payload.size() > 4200 || s.routed.size() >= 256) {
                                s.fail();
                                return;
                            }
                            s.routed.push_back({index, channel == s.pointer, std::string(payload)});
                        } catch (...) {
                            s.fail();
                            return;
                        }
                    } else
                        s.incoming.push(channel == s.pointer, payload);
#ifdef _WIN32
                    s.lastInteraction = GetTickCount64();
#endif
                }
            });
            rtcSetClosedCallback(id, [](int, void *p) { self(p).fail(); });
            return;
        }
        if (!dc.compare_exchange_strong(none, id) || strcmp(label, labelName()) || rel.unordered ||
            rel.unreliable) {
            fail();
            return;
        }
        rtcSetUserPointer(id, this);
        rtcSetClosedCallback(id, [](int, void *p) { self(p).fail(); });
        rtcSetMessageCallback(id, [](int, const char *message, int size, void *p) {
            auto &s = self(p);
            std::lock_guard guard(s.lock);
            if (!message || size < 1 || size > 16400 || s.packets.size() > t::window + 4) {
                s.fail();
                return;
            }
            // Only the post-grant ordered control channel can end a live
            // share. Revoke immediately, even when the owner thread is in an
            // encoder callback. Do not log or interpret a peer's reason text.
            if (s.hosting && s.streaming && ad::control::explicitDisconnect({message, size_t(size)})) {
                s.remoteStop = true;
                s.fail();
                return;
            }
            try {
                s.packets.emplace_back(message, message + size);
                s.cv.notify_all();
            } catch (...) {
                s.fail();
            }
        });
        opened = true;
    }

  public:
    ad::control::VideoDemand demand;
    ad::control::Pulse pulse;
    std::atomic_bool disconnected{false};
    bool holding = false, pauseForHandoff = false, videoUnavailable = false;
    std::atomic<uint64_t> lastInteraction{0};
#ifdef AD_PATTERN_ONLY
    bool losePulse = false, pressureFixture = false, displayBackground = false;
    unsigned displayHidden = 0, displayPressure = 0;
    std::optional<unsigned> displayRequest;
#endif
    void rememberMedia(const Json &init, std::string_view local, std::string_view remote, bool remb = false) {
        if (!init.value("restartIce", false) && !budgetRelay)
            return;
        t::require(desktop && (!init.value("mobile", false) || budgetRelay) && !restart && alive());
        restart = std::make_unique<ad::media::DcIceRestart>(pc, hosting, init.at("displays").get<unsigned>(),
                                                           remb, requireRelay, local, remote);
    }
    bool pulseTick(auto changed) {
        if (rotationHold && restart && !restart->busy() && !pauseForHandoff) {
            pulse.requestRestart(Clock::now());
            rotationHold = false;
        }
        if (!pulse.tick(Clock::now(), disconnected, [&](const auto &msg) { send(auth::view(msg)); }))
            return false;
        if (restart)
            restart->tick(pulse, gathered, [this](const std::string &sdp) {
                if (inBandRelay)
                    send(auth::view(ad::control::description(hosting, sdp)));
                else
                    emit({{"op", "ice-description"}, {"value", sdp}});
            });
        if (holding != pulse.suspended()) {
            holding = pulse.suspended();
            Json status{{"op", holding ? "transport-hold" : "transport-back"}};
            if (!holding && restart && restart->checking()) {
                selectedRelay = restart->confirm();
                status["relay"] = selectedRelay;
            }
            exchange.suspend(holding || pauseForHandoff || videoUnavailable);
            if (hosting) {
                std::lock_guard guard(routeLock);
                routed.clear();
            }
            changed(holding);
            emit(status);
        } else if (restart && !holding && !disconnected && Clock::now() >= nextPathCheck) {
            nextPathCheck = Clock::now() + 1500ms;
            if (auto value = restart->selectedRelay(); value && *value != selectedRelay) {
                selectedRelay = *value;
                emit({{"op", "selected-path"}, {"relay", selectedRelay}});
            }
        }
        if (inBandRelay && restart && !restart->busy() && pulse.suspended() && !pendingIce.empty()) {
            if (hosting)
                restart->command(pulse, "", [&] { return renewBridge(); });
            else if (rotationOffer) {
                restart->command(pulse, *rotationOffer, [&] { return renewBridge(); });
                rotationOffer.reset();
                for (const auto &[candidate, mid] : rotationCandidates)
                    t::require(rtcAddRemoteCandidate(pc, candidate.c_str(), mid.c_str()) >= 0);
                rotationCandidates.clear();
            }
        }
        return true;
    }
    bool relayDescription(ad::wire::View frame) {
        if (!inBandRelay)
            return false;
        auto packet = ad::wire::single(frame, 2);
        if (packet.tag == 6) {
            auto candidate = ad::wire::single(packet.bytes, 2, 1).bytes;
            t::require(candidate.size() < 4096);
            std::string mid;
            ad::wire::Reader fields(packet.bytes);
            while (auto field = fields.next()) {
                if (field->tag == 2)
                    mid = field->bytes;
                if (field->tag == 3)
                    t::require(field->value <= 3);
            }
            t::require(mid.size() <= 64);
            if (rotationOffer) {
                t::require(rotationCandidates.size() < 128);
                rotationCandidates.emplace_back(candidate, mid);
            } else
                t::require(rtcAddRemoteCandidate(pc, std::string(candidate).c_str(), mid.c_str()) >= 0);
            return true;
        }
        if (packet.tag != 5)
            return false;
        t::require(restart != nullptr);
        auto body = ad::control::body(frame, 5);
        t::require(ad::wire::single(body, 0, 1).value == (hosting ? 2u : 1u));
        std::string value(ad::wire::single(body, 2, 2).bytes);
        if (hosting)
            restart->command(pulse, value, [&] { return renewBridge(); });
        else {
            t::require(!restart->busy() && !rotationOffer);
            rotationOffer = std::move(value);
            pulse.requestRestart(Clock::now());
        }
        return true;
    }
    void pulseRead(ad::wire::View frame, auto resetInput) {
#ifdef AD_PATTERN_ONLY
        if (losePulse)
            return;
#endif
        if (!disconnected)
            pulse.read(frame, Clock::now(), [&](const auto &msg) { send(auth::view(msg)); }, resetInput);
    }
    void displayGate(unsigned serial, unsigned approved) {
        std::lock_guard guard(routeLock);
        multiple = true;
        revision = serial;
        mask = approved;
        routed.clear();
    }
    bool drainDisplays(ad::input::HostInput &owner, unsigned &target, auto permit) {
        for (unsigned n = 0; n < 32; n++) {
            DisplayInput event;
            {
                std::lock_guard guard(routeLock);
                if (routed.empty())
                    break;
                event = std::move(routed.front());
                routed.pop_front();
            }
            target = event.slot;
            incoming.push(event.pointer, event.payload);
            if (!owner.drain(permit))
                return false;
        }
        return true;
    }
    ad::input::Inbox incoming;
    ad::exchange::Clipboard exchange;
    void clipboardReady() {
        exchange.pending.authorize();
        if (!hosting) {
            auto id = rtcCreateDataChannel(pc, "exchange-v1");
            if (id >= 0)
                bind(id);
        }
    }
    bool serviceClipboard(bool active) {
        if (active) {
            int id = clip;
            exchange.tick(id >= 0 && rtcIsOpen(id), [id](ad::transfer::View v) {
                return rtcIsOpen(id) && rtcGetBufferedAmount(id) <= 65536 &&
                       rtcSendMessage(id, reinterpret_cast<const char *>(v.data()), int(v.size())) >= 0;
            });
        }
        if (available()) {
            auto msg = command(Clock::now() + 1s);
            if (msg.at("op") == "relay-update") {
                t::require(budgetRelay && restart);
                pendingIce = ad::media::relayIce(msg.at("ice"));
                ad::media::wipeRelayIce(msg);
                rotationHold = true;
                return false;
            }
            if (active && msg.at("op") == "restart-ice") {
                if (inBandRelay)
                    return false; // KMP rotates SDP on the authenticated control channel.
                // The input and clipboard gates stay suspended until *both*
                // the new path and the replacement picture are confirmed.
                t::require(restart && !pauseForHandoff && (!videoUnavailable || (!hosting && holding)) && alive());
                restart->command(pulse, msg.value("value", ""), [&] { return renewBridge(); });
                return false;
            }
            if (active && hosting && msg.at("op") == "handoff-pause") {
                t::require(pulse.supported());
                pauseForHandoff = msg.at("paused").get<bool>();
                return false;
            }
            if (active && !hosting && msg.at("op") == "focus-view")
                return true;
            if (active && !hosting && msg.at("op") == "background-fps") {
                auto fps = msg.at("fps").get<unsigned>();
                t::require(ad::control::backgroundRate(fps));
                demand.background = fps;
                return false;
            }
#ifdef AD_PATTERN_ONLY
            if (active && !hosting && msg.at("op") == "test-displays") {
                displayRequest = msg.at("mask").get<unsigned>();
                return false;
            }
            if (active && !hosting && msg.at("op") == "test-quality-pressure") {
                pressureFixture = msg.at("pressure").get<bool>();
                displayPressure = msg.value("slot", 0u);
                return false;
            }
            if (active && !hosting && msg.at("op") == "test-window-state") {
                auto slot = msg.value("slot", 0u);
                t::require(slot < 3);
                displayBackground = msg.at("mode") == "inactive";
                if (msg.at("mode") == "minimized")
                    displayHidden |= 1u << slot;
                else
                    displayHidden &= ~(1u << slot);
                return false;
            }
            if (active && msg.at("op") == "test-pulse-loss") {
                losePulse = msg.at("loss").get<bool>();
                return false;
            }
#endif
            if (active && msg.at("op") != "ice")
                exchange.action(msg);
        }
        return false;
    }
    bool sendInput(const ad::input::Frame &f) {
        int id = f.pointer ? pointer.load() : keys.load();
        if (!alive() || id < 0 || !rtcIsOpen(id))
            return false;
        if (rtcGetBufferedAmount(id) > 65536)
            return f.pointer;
        auto payload = pulse.wrap(f.bytes);
        return payload.empty() || rtcSendMessage(id, payload.data(), int(payload.size())) >= 0;
    }
#ifdef AD_PATTERN_ONLY
    fixture::InputProbe probe;
    void sendProbe(bool multi = false, ad::input::KeyTarget target = ad::input::KeyTarget::desktop) {
        auto until = Clock::now() + 4s;
        while (!rtcIsOpen(keys) || !rtcIsOpen(pointer)) {
            t::require(alive() && Clock::now() < until);
            std::this_thread::sleep_for(5ms);
        }
        fixture::InputProbe::send([&](const auto &packet) {
            if (multi) {
                t::require(sendInput(
                    {packet.pointer, ad::control::DisplaySession::inputHeader(0, 0) + packet.bytes}));
                return;
            }
            t::require(sendInput(packet));
        }, target);
    }
#endif
    enum class Mode { file, viewer, host };
    explicit Channel(Mode mode = Mode::file) : desktop(mode != Mode::file), hosting(mode == Mode::host) {}
    int connection() const { return pc; }
    void beganSharing() { streaming = true; }
    bool usingRelay() const { return selectedRelay; }
    bool stoppedByPeer() const { return streaming && remoteStop; }
    bool alive() const { return !invalid && opened && rtcIsOpen(dc); }
    bool pending() override {
        std::lock_guard guard(lock);
        return !packets.empty();
    }
    std::chrono::seconds deadline = 12s;
    void start(Json &init) {
        budgetRelay = desktop && init.value("budgetRelay", false);
        t::require(!budgetRelay || init.at("relay").get<bool>());
        inBandRelay = budgetRelay && init.value("mobile", false);
        if (desktop)
            exchange.configure(init.value("autoClipboard", true), init.value("mobile", false), init.at("relay").get<bool>());
        int route = desktop ? (init.at("relay").get<bool>() ? 2 : 1) : init.at("route").get<int>();
        t::require(route >= 1 && route <= 3);
        if (init.contains("proxy")) {
            tlsProxy = ad::proxy::fromJson(init.at("proxy"));
            ad::proxy::wipeJsonPassword(init);
        }
        if (route == 3)
            t::require(init.at("ice").size() == 1);
        std::vector<std::string> ice;
        for (auto &entry : init.at("ice")) {
            std::string url = entry.at("url");
            if (url.starts_with("turns:")) {
                t::require((desktop || route == 3) && !tls);
#ifdef AD_TEST_ORIGIN
                tlsCertificate = init.at("labTurnCA").get<std::string>();
#endif
                tlsOrigin = url;
                tls = std::make_unique<ad::turn::Relay>(tlsOrigin, tlsCertificate, tlsProxy);
                initialBridgePort = tls->localPort();
                url = tls->url();
            } else if (route == 3) {
                t::require(false);
            } else if (desktop && url.starts_with("stun:")) {
                if (route == 1)
                    ice.push_back(url);
                continue;
            }
            if (!desktop && route == 1) {
                t::require(url.starts_with("stun:"));
                ice.push_back(url);
            } else {
                t::require(url.starts_with("turn:") && url.find("transport=tcp") == url.npos);
                ice.push_back("turn:" + escape(entry.at("username").get<std::string>()) + ":" +
                              escape(entry.at("credential").get<std::string>()) + "@" + url.substr(5));
            }
        }
        std::vector<const char *> list;
        for (auto &s : ice)
            list.push_back(s.c_str());
        rtcConfiguration cfg{};
        cfg.iceServers = list.data();
        cfg.iceServersCount = int(list.size());
        cfg.disableAutoNegotiation = true;
        cfg.forceMediaTransport = desktop;
        if (tls && list.size() == 1 && route != 1)
            cfg.bindAddress = "127.0.0.1";
        if (route != 1) {
            t::require(!list.empty());
            cfg.iceTransportPolicy = RTC_TRANSPORT_POLICY_RELAY;
        }
#ifdef AD_DC_LOOPBACK
        t::require(init.at("loopback").get<bool>());
        cfg.bindAddress = "127.0.0.1";
#endif
        requireRelay = route != 1;
        cfg.maxMessageSize = 65536;
        pc = rtcCreatePeerConnection(&cfg);
        t::require(pc >= 0);
        rtcSetUserPointer(pc, this);
        rtcSetStateChangeCallback(pc, [](int, rtcState state, void *p) {
            if (state == RTC_FAILED || state == RTC_CLOSED)
                self(p).fail();
            if (state == RTC_DISCONNECTED || state == RTC_CONNECTING)
                self(p).disconnected = true;
            if (state == RTC_CONNECTED)
                self(p).disconnected = false;
        });
        rtcSetTrackCallback(pc, [](int, int, void *p) { self(p).fail(); });
        rtcSetGatheringStateChangeCallback(pc, [](int, rtcGatheringState state, void *p) {
            self(p).gathered = state == RTC_GATHERING_COMPLETE;
        });
        rtcSetDataChannelCallback(pc, [](int, int id, void *p) { self(p).bind(id); });
    }
    void close() {
        invalid = true;
        int extra = clip.exchange(-1);
        if (extra >= 0)
            rtcDeleteDataChannel(extra);
        if (keys >= 0)
            rtcDeleteDataChannel(keys);
        if (pointer >= 0)
            rtcDeleteDataChannel(pointer);
        if (dc >= 0)
            rtcDeleteDataChannel(dc);
        if (pc >= 0)
            rtcDeletePeerConnection(pc);
        keys = pointer = pc = -1;
        tls.reset();
        dc = -1;
    }
    ~Channel() { close(); }
    void send(t::View v) override {
        auto until = Clock::now() + 30s;
        while (rtcGetBufferedAmount(dc) >= 512 * 1024) {
            t::require(!invalid && Clock::now() < until);
            std::this_thread::sleep_for(5ms);
        }
        t::require(!invalid && !v.empty() && v.size() <= 16400 &&
                   rtcSendMessage(dc, reinterpret_cast<const char *>(v.data()), int(v.size())) >= 0);
    }
    t::Bytes receive() override {
        std::unique_lock guard(lock);
        t::require(cv.wait_for(guard, deadline, [&] { return invalid || !packets.empty(); }) &&
                   !packets.empty());
        auto msg = std::move(packets.front());
        packets.pop_front();
        return msg;
    }
    std::string local(bool offer) {
        if (offer) {
            bind(rtcCreateDataChannel(pc, labelName()));
            if (desktop) {
                keys = rtcCreateDataChannel(pc, "input");
                rtcDataChannelInit opts{};
                opts.reliability.unordered = opts.reliability.unreliable = true;
                pointer = rtcCreateDataChannelEx(pc, "pointer", &opts);
                t::require(keys >= 0 && pointer >= 0);
            }
        }
        t::require(rtcSetLocalDescription(pc, offer ? "offer" : "answer") >= 0);
        const auto started = Clock::now();
        const ad::control::ice::Gathering policy{desktop, requireRelay};
        char buf[65536]{};
        for (;;) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started);
            t::require(!invalid && elapsed < 8s);
            const bool complete = gathered.load();
            if (complete || requireRelay || elapsed >= 1400ms) {
                const int length = rtcGetLocalDescription(pc, buf, sizeof(buf));
                if (length > 0 && policy.ready(buf, complete, elapsed))
                    break;
                t::require(!complete);
            }
            std::this_thread::sleep_for(10ms);
        }
        std::string text(buf);
#ifdef AD_DC_LOOPBACK
        text = testLink(text);
#endif
        auto fp = auth::dataFingerprint(text);
        t::require(text.find("a=candidate:") != text.npos);
        emit({{"op", "sdp"}, {"value", text}});
        return fp;
    }
    std::string remote(bool offer) {
        auto msg = command(Clock::now() + 16s);
        t::require(msg.at("op") == "sdp");
        auto sdp = msg.at("value").get<std::string>();
        auto fp = auth::dataFingerprint(sdp);
        t::require(rtcSetRemoteDescription(pc, sdp.c_str(), offer ? "offer" : "answer") >= 0);
        return fp;
    }
    bool connect(bool relay) {
        auto until = Clock::now() + (relay ? 14s : 6s);
        while (!opened || !rtcIsOpen(dc)) {
            t::require(!invalid && Clock::now() < until);
            if (!available()) {
                std::this_thread::sleep_for(10ms);
                continue;
            }
            auto msg = command(until);
            t::require(msg.at("op") == "ice" && msg.at("index") == 0);
            rtcAddRemoteCandidate(pc, msg.at("value").get_ref<const std::string &>().c_str(),
                                  msg.at("mid").get_ref<const std::string &>().c_str());
        }
        char a[4096]{}, b[4096]{};
        t::require(rtcGetSelectedCandidatePair(pc, a, sizeof a, b, sizeof b) >= 0);
        const auto localKind = ad::control::ice::candidateType(a);
        const auto remoteKind = ad::control::ice::candidateType(b);
        t::require(!localKind.empty() && !remoteKind.empty());
        if (desktop) {
            t::require(!relay || localKind == "relay");
            selectedRelay = localKind == "relay" || remoteKind == "relay";
            nextPathCheck = Clock::now() + 1500ms;
            return selectedRelay;
        }
        const auto pair = ad::control::ice::filePair(localKind, remoteKind, relay);
        t::require(!pair.empty());
        emit({{"op", "connected"}, {"pair", pair}, {"localType", localKind}, {"remoteType", remoteKind}});
        return pair == "relay";
    }
    void drain(bool waitForPeerClose) {
        auto until = Clock::now() + 4s;
        while (rtcGetBufferedAmount(dc) > 0) {
            t::require(Clock::now() < until);
            std::this_thread::sleep_for(10ms);
        }
        if (waitForPeerClose) {
            auto end = Clock::now() + 1200ms;
            while (rtcIsOpen(dc) && Clock::now() < end)
                std::this_thread::sleep_for(10ms);
        }
    }
};
