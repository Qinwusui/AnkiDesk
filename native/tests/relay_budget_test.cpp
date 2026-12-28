#include "../agent/relay_budget.hpp"
#include "../agent/session_signal.hpp"
#include "../agent/proxy_json.hpp"
#include "../session/control.hpp"
#include "../session/video_profile.hpp"
#include <cassert>
#include <iostream>
using namespace ad;
using namespace ad::relayBudget;
static constexpr auto sid = "00000000-0000-4000-8000-000000000001";
static std::string frame(uint64_t seq = 1, uint64_t state = 1, uint64_t valid = 60000,
                         uint64_t expires = 160000, uint64_t bps = 5000000) {
    return wire::data(1, sid) + wire::number(2, seq) + wire::data(3, "grant") + wire::number(4, state) +
           wire::number(5, expires) + wire::number(6, valid) + wire::number(8, bps);
}
static void reject(auto fn) {
    bool rejected = false;
    try { fn(); } catch (const wire::Invalid &) { rejected = true; }
    assert(rejected);
}
static void mobileRestartInterop() {
    for (bool budgetRelay : {false, true}) {
        // Even a contradictory desktop hint must never negotiate the desktop
        // extension with a known mobile peer. The worker flag is independent.
        for (bool desktopHint : {false, true}) {
            control::VideoProfile profile;
            profile.restartIce = desktopRestart(desktopHint, true, true);
            assert(!profile.restartIce);
            assert(workerRestart(budgetRelay, profile.restartIce) == budgetRelay);
            assert(!control::VideoProfile::parse(profile.encode()).restartIce);
        }
    }
    assert(desktopRestart(true, false, true));
    assert(!desktopRestart(true, false, false));
    assert(!desktopRestart(false, false, true));
    assert(workerRestart(false, true)); // Existing direct desktop extension.

    const std::string controllerId = "00000000-0000-4000-8000-000000000002";
    const std::string hostId = "00000000-0000-4000-8000-000000000003";
    std::string controllerFp = "00", hostFp = "11";
    for (unsigned i = 1; i < 32; ++i) {
        controllerFp += ":22";
        hostFp += ":33";
    }
    auth::Binding binding(auth::Binding::Purpose::desktop, sid, controllerId, hostId, controllerFp, hostFp);
    auth::Secret<32> account;
    randombytes_buf(account.data.data(), account.data.size());
    // Exercise both authentication choices and both directions of a Kotlin-
    // compatible proof: neither offer nor answer contains restart tag 8.
    for (bool password : {false, true}) {
        for (bool mobileController : {false, true}) {
            auto make = [&](auth::Role role) {
                if (password)
                    return std::make_unique<control::Handshake>(role, binding, auth::view("test-password"), 0);
                auth::Secret<32> peerSecret;
                peerSecret.data = account.data;
                return std::make_unique<control::Handshake>(role, binding, peerSecret);
            };
            auto client = make(auth::Role::initiator), server = make(auth::Role::responder);
            control::VideoProfile profile;
            profile.autoDisplays = mobileController;
            profile.restartIce = desktopRestart(!mobileController, true, true);
            auto hello = client->clientHello(mobileController, profile.encode());
            const auto offered = control::raw(control::associated(control::body(hello, 1)));
            assert(!control::VideoProfile::parse(offered).restartIce);
            const auto response = server->serverHello(hello); // Kotlin sends no restart echo.
            assert(control::associated(control::body(response, 2)).empty());
            const auto proof = client->clientProof(response);
            server->verifyClient(proof);
            // Agent final proof reply must preserve init.restartIce=true for
            // worker-owned in-band rotation, without exporting a path key.
            assert(workerRestart(true, profile.restartIce));
        }
    }
}
int main() {
    assert(sodium_init() >= 0);
    mobileRestartInterop();
    const auto raw = frame();
    Update initial(raw);
    Lease lease;
    // Ordinary direct sessions reject even a fresh grant on tag 16.
    assert(!lease.accept(initial, false, true, 1000, 100000));
    assert(lease.accept(initial, true, true, 1000, 100000));
    assert(lease.deadline == 61000 && lease.renewAt == 21000 && lease.requested == 1);
    assert(!lease.expired(60999, 159999));
    assert(lease.expired(61000, 100000)); // sleep with the wall clock moved back
    assert(lease.expired(1001, 160000)); // wall deadline wins independently
    assert(!lease.accept(initial, true, true, 1001, 100001));
    assert(!lease.accept(initial, false, true, 2000, 101000));
    assert(lease.deadline == 61000); // duplicates cannot extend the lease

    const auto renewed = frame(2, 1, 60000, 180000);
    Update renewal(renewed);
    assert(!lease.accept(renewal, false, true, 21000, 120000)); // unsolicited sequence
    lease.requested = 2;
    assert(lease.accept(renewal, false, true, 21000, 120000));
    assert(lease.deadline == 81000 && lease.renewAt == 41000);
    assert(!lease.accept(initial, false, true, 22000, 121000));
    const auto later = frame(3, 1, 60000, 240000);
    Update fresh(later);
    lease.requested = 3;
    assert(!lease.accept(fresh, false, true, 81000, 179000)); // never revive after sleep
    assert(lease.deadline == 81000);
    lease.active = false;
    assert(!lease.accept(fresh, false, true, 82000, 180000)); // never revive after STOP

    Lease host;
    assert(host.accept(initial, true, false, 1000, 100000));
    assert(host.accept(renewal, false, false, 21000, 120000)); // host never sends RENEW
    const auto stop = frame(2, 3);
    assert(host.terminal(Update(stop))); // STOP may equal most recent GRANTED sequence
    const auto staleStop = frame(1, 3);
    assert(!host.terminal(Update(staleStop)));
    const auto wrongStop = wire::data(1, sid) + wire::number(2, 2) + wire::data(3, "other") + wire::number(4, 3);
    assert(!host.terminal(Update(wrongStop)));
    const auto deny = wire::data(1, sid) + wire::number(2, 3) + wire::number(4, 2);
    assert(host.terminal(Update(deny)));

    Lease shortLease;
    const auto shortRaw = frame(1, 1, 60000, 100900);
    assert(shortLease.accept(Update(shortRaw), true, true, 1000, 100000));
    assert(shortLease.deadline == 1900); // earlier absolute expiry clamps duration
    for (auto bad : {frame(1, 1, 60001), frame(1, 1, 0), frame(1, 1, 60000, 100000),
                     frame(1, 1, 60000, 160000, 5000001), frame(1, 1, 60000, 160000, 0)}) {
        reject([&] { Lease l; l.accept(Update(bad), true, true, 1000, 100000); });
    }
    reject([&] { Update u(raw + wire::number(2, 2)); });
    reject([&] { Update u(raw + wire::data(6, "wrong-type")); });
    reject([&] { Update u(frame(0)); });
    reject([&] { Update u(frame(1, 4)); });
    reject([&] { Update u(frame(1, 1, 60, UINT64_MAX)); });
    assert(continuousMs() <= continuousMs());

    auto iceServer = wire::data(1, "stun:stun.example:3478") +
                     wire::data(1, "turn:turn.example:3478?transport=udp") +
                     wire::data(1, "turns:turn.example:443?transport=tcp") +
                     wire::data(2, "ephemeral-user") + wire::data(3, "ephemeral-secret");
    auto embedded = raw + wire::data(7, iceServer);
    auto tls = sessionSignal::servers(embedded, 3, false, 7);
    assert(tls.size() == 1 && tls[0]["url"] == "turns:turn.example:443?transport=tcp");
    assert(tls[0]["credential"] == "ephemeral-secret");
    auto udp = sessionSignal::servers(embedded, 2, false, 7);
    assert(udp.size() == 1 && udp[0]["url"].get<std::string>().starts_with("turn:"));
    auto direct = sessionSignal::servers(wire::data(2, iceServer), 1, false);
    assert(direct.size() == 1 && direct[0]["username"] == "" && direct[0]["credential"] == "");
    assert(sessionSignal::servers(raw, 3, false, 7).empty()); // renewal without ICE
    nlohmann::json init{{"ice", tls}, {"proxy", {{"password", "proxy-secret"}}}};
    proxy::wipeWorkerJson(init);
    for (auto field : {"url", "username", "credential"}) {
        const auto &value = init["ice"][0][field].get_ref<const std::string &>();
        assert(std::all_of(value.begin(), value.end(), [](char c) { return c == 0; }));
    }
    const auto &password = init["proxy"]["password"].get_ref<const std::string &>();
    assert(std::all_of(password.begin(), password.end(), [](char c) { return c == 0; }));
    proxy::wipeWorkerJson(tls);
    proxy::wipeWorkerJson(udp);
    std::cout << "PASS mobile proof without restart echo, worker restart policy, relay lease, replay, deadlines, STOP, TLS filtering and zeroing\n";
}
