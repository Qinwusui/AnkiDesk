#include "../endpoint.hpp"
#include "platform.hpp"
#include "profile.hpp"
#ifdef __APPLE__
#include "key_recovery.hpp"
#endif
#ifndef _WIN32
#include <sys/stat.h>
#endif
#include "frontend.hpp"
#include "account_error.hpp"
#include "files.hpp"
#include "desktop.hpp"
#include "transport.hpp"
#include "identity.hpp"
#ifdef _WIN32
#include "service_windows.hpp"
#endif
#if defined(AD_TEST_ORIGIN) || defined(AD_SIGNED_UPGRADE)
#include "upgrade.hpp"
#endif
#include <sodium.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <future>
#include <thread>
#include <utility>
using namespace std::chrono_literals;
namespace ad {
using Json = nlohmann::json;
namespace fs = std::filesystem;
static_assert(std::atomic_bool::is_always_lock_free);
static std::atomic_bool requested{false};
static void interrupt(int) { requested.store(true, std::memory_order_relaxed); }

// The test launcher is deliberately separate from the installed application and its profiles.
struct Config {
    Endpoint endpoint;
    std::string email, password;
    std::string storage, frontend;
    Clock::time_point end = Clock::time_point::max();
    bool interactive = false;
    SignIn::Kind action = SignIn::Kind::login;
#ifdef AD_TEST_ORIGIN
    bool lockBaseline = false, loginFixture = false, upgradeFixture = false;
#endif
};
#ifdef AD_TEST_ORIGIN
static bool testOrigin(const std::string &url) {
    constexpr std::string_view prefix = "https://";
    if (!url.starts_with(prefix))
        return false;
    auto colon = url.find(':', prefix.size());
    if (colon == std::string::npos)
        return false;
    auto host = url.substr(prefix.size(), colon - prefix.size());
    if (host != "127.0.0.1") {
        constexpr std::string_view subnet = "192.0.2.";
        if (!host.starts_with(subnet))
            return false;
        unsigned last = 0;
        auto parsed = std::from_chars(host.data() + subnet.size(), host.data() + host.size(), last);
        if (parsed.ec != std::errc{} || parsed.ptr != host.data() + host.size() || !last || last >= 255)
            return false;
    }
    unsigned port = 0;
    auto n = std::from_chars(url.data() + colon + 1, url.data() + url.size(), port);
    return n.ec == std::errc{} && n.ptr == url.data() + url.size() && port > 1023 && port <= 65535;
}
static Config readConfig(const fs::path &file) {
    if (file.filename() != "test.json" || fs::is_symlink(file) || !fs::is_regular_file(file) ||
        fs::file_size(file) > 8192)
        throw Denied("invalid lab input");
    std::ifstream f(file);
    Json j = Json::parse(f);
    Config cfg{{j.at("serverUrl").get<std::string>(), "ca.pem"},
               j.value("email", ""),
               j.value("password", ""),
               j.value("identityStore", ""),
               j.value("frontend", ""),
               {}};
#ifdef __APPLE__
    // A lab config must never select the user's Keychain.
    if (!cfg.storage.empty() && cfg.storage != "test-fd")
        throw Denied("invalid lab key source");
#endif
    cfg.interactive = j.value("interactive", false);
    cfg.loginFixture = j.value("testLoginItem", false);
    if (cfg.loginFixture && !cfg.interactive)
        throw Denied("login item fixture requires interactive mode");
    cfg.lockBaseline = j.value("lockBaseline", false);
    cfg.upgradeFixture = j.value("testUpgrade", false);
    if (cfg.upgradeFixture && (!cfg.interactive || cfg.loginFixture ||
                               !cfg.endpoint.origin.starts_with("https://127.0.0.1:")))
        throw Denied("invalid upgrade fixture");
    int seconds = j.at("labSeconds");
    if ((!cfg.frontend.empty() && cfg.frontend != "qt") || !testOrigin(cfg.endpoint.origin) || seconds < 1 ||
        seconds > 30000 ||
        (cfg.interactive
             ? (cfg.frontend != "qt" || !cfg.email.empty() || !cfg.password.empty() || cfg.storage.empty())
             : (!cfg.email.ends_with("@example.invalid") || (cfg.password.empty() && cfg.storage.empty()))))
        throw Denied("invalid lab input");
    if (!fs::is_regular_file(file.parent_path() / "ca.pem") || fs::is_symlink(file.parent_path() / "ca.pem"))
        throw Denied("missing lab CA");
#ifdef _WIN32
    // The separate ARM64 Qt test runs on the private Windows lab subnet.
    // Do not extend testUpgrade to LAN origins. This opt-in is restricted
    // to the staged, offscreen account fixture and a fresh synthetic profile.
    if (j.value("testWindowsAdoption", false)) {
        const auto root = file.parent_path();
        auto tagged = [](std::string name, std::string_view prefix) {
            return name.size() == prefix.size() + 10 && name.starts_with(prefix) &&
                   name.find_first_not_of("0123456789abcdef", prefix.size()) == std::string::npos;
        };
        auto marker = [&](const char *name) {
            return fs::symlink_status(root / name).type() == fs::file_type::regular;
        };
        if (cfg.upgradeFixture || cfg.loginFixture || !cfg.interactive || cfg.storage != "system" ||
            seconds > 150 || !cfg.endpoint.origin.starts_with("https://192.0.2.") ||
            !tagged(root.filename().string(), "run") || !tagged(root.parent_path().filename().string(), "AdeskM0") ||
            !fs::equivalent(root, executableDirectory()) || !marker("fixture-only") ||
            !marker("fixture-review-logout") || !marker("qt-arm64/Qt6Test.dll") ||
            !marker("qt-arm64/plugins/platforms/qoffscreen.dll") || !marker("ui-origin") ||
            fs::file_size(root / "ui-origin") != cfg.endpoint.origin.size() ||
            fs::symlink_status(root / "device.sealed").type() != fs::file_type::not_found)
            throw Denied("invalid Windows adoption fixture");
        std::ifstream input(root / "ui-origin");
        std::string expected;
        if (!std::getline(input, expected) || expected != cfg.endpoint.origin)
            throw Denied("incorrect Windows adoption origin");
        cfg.upgradeFixture = true;
    }
#endif
    cfg.end = Clock::now() + std::chrono::seconds(seconds);
    return cfg;
}
#endif
static void wipe(std::string &s) {
    sodium_memzero(s.data(), s.size());
    s.clear();
}
struct DeviceKey {
    std::array<unsigned char, crypto_sign_PUBLICKEYBYTES> pub{};
    std::array<unsigned char, crypto_sign_SECRETKEYBYTES> secret{};
    void derive(const Identity &id) {
        if (crypto_sign_seed_keypair(pub.data(), secret.data(), id.seed.data()))
            throw Failure("device key generation");
    }
    DeviceKey() = default;
    DeviceKey(const DeviceKey &) = delete;
    ~DeviceKey() { sodium_memzero(secret.data(), secret.size()); }
    std::string base64() const {
        std::array<char,
                   sodium_base64_ENCODED_LEN(crypto_sign_PUBLICKEYBYTES, sodium_base64_VARIANT_ORIGINAL)>
            out{};
        sodium_bin2base64(out.data(), out.size(), pub.data(), pub.size(), sodium_base64_VARIANT_ORIGINAL);
        return out.data();
    }
    std::string sign(std::string_view nonce) const {
        std::string signature(crypto_sign_BYTES, '\0');
        if (nonce.size() != 32 ||
            crypto_sign_detached(reinterpret_cast<unsigned char *>(signature.data()), nullptr,
                                 reinterpret_cast<const unsigned char *>(nonce.data()), nonce.size(),
                                 secret.data()))
            throw Denied("invalid device challenge");
        return signature;
    }
};
static void event(const char *msg) { std::cout << msg << std::endl; }
static void marker(const char *name) {
#ifdef AD_TEST_ORIGIN
    std::ofstream f(name);
    if (!f)
        throw Failure("marker write failed");
    f << "1\n";
#else
    (void)name;
#endif
}
class Presence {
    State &state;
    Config cfg;
    Frontend &ui;
    DeviceKey keys;
    Identity identity;
    Vault *vault;
    std::string token;
    std::string &refresh = identity.refresh, &device = identity.device, &user = identity.user;
    Clock::time_point rotate{}, grantUntil{}, saveDue{};
    unsigned saveDelay = 2;
    void publishRenewal() {
        const auto commit = vault ? vault->renewalState() : RenewalCommit::clean;
        if (commit != RenewalCommit::clean && saveDue == Clock::time_point{})
            saveDue = Clock::now() + std::chrono::seconds(saveDelay);
        if (commit == RenewalCommit::clean) {
            saveDue = {};
            saveDelay = 2;
        }
        if (state.renewal.exchange(commit) != commit) {
            ui.invalidate();
            event(commit == RenewalCommit::clean ? "renewal-saved" :
                  commit == RenewalCommit::journal ? "renewal-pending" : "renewal-unsaved");
        }
    }
    void retryLocalSave(bool final = false) {
        if (!vault || saveDue == Clock::time_point{} || state.logout)
            return;
        // Other settings and checkpoints may have committed the latest
        // refresh in the meantime. Do not issue another HTTP refresh here.
        if (vault->renewalState() != RenewalCommit::clean) {
            if (!final && Clock::now() < saveDue)
                return;
            vault->saveRenewal(identity);
            saveDelay = std::min(30u, saveDelay * 2);
            saveDue = {};
        }
        publishRenewal();
    }
    bool stopping() const {
#ifdef AD_TEST_ORIGIN
        if (fs::exists("stop") || Clock::now() >= cfg.end)
            return true;
#endif
        return requested.load(std::memory_order_relaxed) || state.quit || state.logout;
    }
    // The raw request and successful token response must not survive parsing,
    // including when transport or JSON parsing raises an exception.
    Json accountRequest(const char *path, Json &payload) {
        struct Clear {
            std::string value;
            ~Clear() { wipe(value); }
        };
        Clear body{payload.dump()};
        for (const auto *field : {"password", "code", "refresh_token", "captcha_token"})
            if (payload.contains(field))
                wipe(payload[field].get_ref<std::string &>());
        Clear result{post(cfg.endpoint, path, body.value)};
        return Json::parse(result.value);
    }
    void authorize(bool renewal) {
        const bool verify = !renewal && cfg.action == SignIn::Kind::verification;
        auto payload = renewal ? Json{{"refresh_token", refresh}}
                               : Json{{"email", cfg.email}, {verify ? "code" : "password", cfg.password}};
        auto path = renewal ? "/v1/auth/refresh" : verify ? "/v1/auth/verify-email" : "/v1/auth/login";
        auto tokens = accountRequest(path, payload);
        const auto &owner = tokens.at("user");
        const auto &id = owner.at("id").get_ref<const std::string &>();
        const auto &ttlValue = tokens.at("expires_in");
        if (!owner.at("email_verified").get<bool>() || !auth::uuid(id) || (renewal && id != user))
            throw Denied("account changed or unverified");
        auto &access = tokens.at("access_token").get_ref<std::string &>();
        auto &renew = tokens.at("refresh_token").get_ref<std::string &>();
        auto valid = [](const std::string &s) {
            return !s.empty() && s.size() <= 8192 &&
                   std::all_of(s.begin(), s.end(), [](unsigned char c) { return c > 32 && c < 127; });
        };
        if (!ttlValue.is_number_unsigned() || ttlValue < 2 || ttlValue > 86400 ||
            tokens.at("token_type") != "Bearer" || !valid(access) || !valid(renew))
            throw Denied("bad grant");
        const int ttl = ttlValue.get<int>();
        user = id;
        wipe(token);
        wipe(refresh);
        wipe(cfg.password);
        token.swap(access);
        refresh.swap(renew);
        grantUntil = Clock::now() + std::chrono::seconds(ttl);
        rotate = Clock::now() + std::chrono::seconds(ttl - std::min(ttl / 2, 60));
        if (!renewal)
            event("signed-in");
    }
    void invalidateRefresh() {
        if (refresh.empty())
            return;
        std::string body = Json{{"refresh_token", refresh}}.dump();
        try {
            post(cfg.endpoint, "/v1/auth/logout", body);
        } catch (const Failure &) {
            event("logout-offline");
        }
        wipe(body);
        wipe(refresh);
    }
    void renew() {
        try {
            authorize(true);
        } catch (const Denied &) {
            if (vault)
                vault->clear();
            throw;
        }
        // A valid server rotation is irreversible. A local I/O failure is
        // neither an authentication denial nor a reason to repeat the POST.
        if (vault) {
            vault->saveRenewal(identity);
            saveDue = {};
            saveDelay = 2;
            publishRenewal();
        }
        if (state.phase == Phase::online)
            ui.online(token, device);
        event("refreshed");
    }
    void enroll() {
#ifdef _WIN32
        constexpr auto platform = "windows";
#else
        constexpr auto platform = "macos";
#endif
        Json body{{"name", "AnkiDesk"},
                  {"platform", platform},
                  {"public_key", keys.base64()}};
        auto response = Json::parse(post(cfg.endpoint, "/v1/devices", body.dump(), token));
        device = response.at("id");
        if (!auth::uuid(device))
            throw Denied("invalid device");
    }
    std::string required(Socket &socket) {
        auto packet = socket.receive(Clock::now() + 8s);
        if (!packet)
            throw Failure("authentication timeout");
        return std::move(*packet);
    }
    struct Connection {
        std::unique_ptr<Socket> socket;
        std::chrono::seconds cadence;
        std::set<std::string> keep;
    };
    Connection authenticate(const Claims &claims) {
        auto channel = std::make_unique<Socket>(cfg.endpoint);
        auto &socket = *channel;
        auto challenge = required(socket);
        auto proof = keys.sign(wire::challenge(challenge));
        auto hello = wire::hello(token, device, proof);
        auto fields = std::string(wire::single(hello, 2).bytes);
        wipe(hello);
        fields += wire::number(4, 1) + wire::number(8, 1) + wire::number(9, ui.proxyActive());
        if (ui.canHost())
            fields += wire::number(6, 1) + wire::number(7, 1);
        fields += claims.fields;
        hello = wire::data(1, fields);
        wipe(fields);
        try {
            socket.send(hello);
        } catch (...) {
            wipe(hello);
            throw;
        }
        wipe(hello);
        auto reply = required(socket);
        if (wire::single(reply, 2).tag == 11)
            throw Denied("signal hello rejected");
        return {std::move(channel), std::chrono::seconds(wire::interval(reply)), claims.accepted(reply)};
    }
#if defined(AD_TEST_ORIGIN) || defined(AD_SIGNED_UPGRADE)
    // Keep the source installation and its startup credentials untouched.
    // The old process cannot be active during review or while this identity
    // is online. The only authorization used here is a new interactive login.
    std::unique_ptr<upgrade::Source> previous;
    void abandonAttempt() {
        previous.reset();
        invalidateRefresh();
        wipe(token);
        wipe(cfg.password);
        device.clear();
        user.clear();
        identity.adopted = false;
        sodium_memzero(identity.seed.data(), identity.seed.size());
        sodium_memzero(keys.secret.data(), keys.secret.size());
        keys.pub.fill(0);
    }
    Connection adopt() {
        upgrade::check(state.upgradeAllowed && cfg.interactive && vault && !stopping() &&
                       fs::symlink_status("device.sealed").type() == fs::file_type::not_found);
        previous = std::make_unique<upgrade::Source>();
        upgrade::Record source;
        previous->read(cfg.endpoint.origin, source);
        upgrade::check(source.user == user);
        auto eligible = [&] {
#ifdef _WIN32
            constexpr auto platform = "windows";
#else
            constexpr auto platform = "macos";
#endif
            auto devices = Json::parse(getDevices(cfg.endpoint, token));
            upgrade::check(upgrade::eligible(devices.at("devices"), source.device, platform));
        };
        eligible();
        const auto expiry = std::min(Clock::now() + 60s, rotate);
        if (!ui.reviewUpgrade(source.device, expiry))
            throw SignInRejection(SignInIssue::sourceCancelled);
        while (true) {
            auto answer = ui.upgradeDecision();
            if (stopping() || Clock::now() >= expiry || (answer && !*answer))
                throw SignInRejection(SignInIssue::sourceCancelled);
            if (answer)
                break;
            std::this_thread::sleep_for(40ms);
        }
        auto recheck = [&] {
            upgrade::Record current;
            previous->read(cfg.endpoint.origin, current);
            if (!auth::equal(current.digest.data, source.digest.data) || stopping() || Clock::now() >= expiry ||
                fs::symlink_status("device.sealed").type() != fs::file_type::not_found)
                throw SignInRejection(SignInIssue::sourceChanged);
        };
        eligible();
        recheck();
#ifdef __APPLE__
        vault->prepareEnrollment();
        recheck();
#endif
        device = source.device;
        identity.seed = source.seed.data;
        keys.derive(identity);
        // Never POST /devices here: that endpoint can also create a device.
        // The live service checks account ownership, revocation and an Ed25519
        // challenge for the exact ID. Reuse that socket, not a second hello.
        auto verified = authenticate(Claims{});
        recheck();
        identity.adopted = true;
        vault->save(identity, true);
        event("upgrade-committed");
        return verified;
    }
    bool tryUpgrade(Connection &connection) {
        SignInIssue issue = SignInIssue::sourceInvalid;
        unsigned retry = 0;
        try {
            authorize(false);
            connection = adopt();
            return true;
        } catch (const SignInRejection &e) {
            // A login verification challenge cannot implicitly change an
            // upgrade into registration or automatically enrol a new device.
            issue = e.issue == SignInIssue::verification ? SignInIssue::sourceInvalid : e.issue;
            retry = e.seconds;
        } catch (const upgrade::Busy &) {
            issue = SignInIssue::sourceBusy;
        } catch (const Denied &) {
        } catch (const Failure &) {
            issue = SignInIssue::unavailable;
        } catch (const upgrade::Refused &) {
        } catch (const wire::Invalid &) {
        } catch (const Json::exception &) {
        } catch (const fs::filesystem_error &) {
        }
        abandonAttempt();
        ui.signInResult(issue, {}, retry);
        return false;
    }
#endif
    void connected(Connection &connection, FileSessions &files, DesktopSessions &desktop) {
        auto &socket = *connection.socket;
        const auto cadence = connection.cadence;
        ui.online(token, device);
        state.phase = Phase::online;
        marker("online");
        event("online");
        auto pingAt = Clock::now();
        uint64_t nonce = 0;
        bool expecting = false;
        while (!stopping()) {
            if (state.proxyReload.load(std::memory_order_relaxed))
                return;
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
            if (state.serviceExportState.load() == 1) {
                const auto handoff = fs::current_path() / L"migrate.handoff";
                const proxy::Config px =
                    cfg.endpoint.proxy ? cfg.endpoint.proxy->config() : proxy::Config{};
                state.serviceExportState = exportServiceHandoff(identity, px, handoff) ? 2 : 3;
            }
            if (state.servicePauseSignaling.load()) {
                std::this_thread::sleep_for(50ms);
                continue;
            }
#endif
            auto now = Clock::now();
#if defined(AD_TEST_ORIGIN) && defined(__APPLE__)
            // Advance only the schedule, never synthesize a token or alter
            // validation. Limited to the private pipe-key loopback fixture.
            if (cfg.storage == "test-fd" && cfg.endpoint.origin.starts_with("https://127.0.0.1:") &&
                fs::is_regular_file("renew-once-fixture") && fs::remove("renew-once-fixture"))
                rotate = now;
#endif
            if (now >= rotate)
                renew();
            retryLocalSave();
            if (now >= pingAt) {
                if (expecting)
                    throw Failure("missing heartbeat");
                socket.send(wire::ping(++nonce));
                expecting = true;
                pingAt = now + cadence;
            }
            const bool fileActive = files.tick();
            const bool viewActive = desktop.tick();
            auto packet =
                socket.receive(std::min(pingAt, Clock::now() + ((fileActive || viewActive) ? 15ms : 500ms)));
            if (!packet)
                continue;
            struct ClearPacket {
                std::string &value;
                ~ClearPacket() { wipe(value); }
            } clearPacket{*packet};
            auto envelope = wire::single(*packet, 2);
            if (desktop.signal(envelope) || files.signal(envelope)) {
                wipe(*packet);
                continue;
            }
            switch (envelope.tag) {
            case 3: {
                auto received = wire::single(envelope.bytes, 0, 1).value;
                if (!expecting || nonce != received)
                    throw wire::Invalid{};
                expecting = false;
                ++state.pongs;
                event("pong");
                break;
            }
            case 4:
            case 5:
                ui.invalidate();
                break;
            case 6:
            case 13: {
                auto id = wire::single(envelope.bytes, 2, 1).bytes;
                if (id.size() != 36)
                    throw wire::Invalid{};
                // Unavailable workers must never grant access.
                socket.send(wire::decline(id));
                event(envelope.tag == 6 ? "remote-declined" : "file-declined");
                break;
            }
            case 7:
            case 8:
            case 9:
            case 10:
            case 11:
            case 14:
            case 15:
            case 16: // A late relay update for an already closed desktop.
                break;
            case 12: {
                auto why = wire::single(envelope.bytes, 0, 1).value;
                if (why == 3) {
                    renew();
                    throw Failure("renewed");
                }
                if (why == 1 && vault)
                    vault->clear();
                throw Denied("device authorization lost");
            }
            default:
                throw wire::Invalid{};
            }
        }
    }

  public:
    Presence(State &status, Config c, Frontend &frontend, Vault *store)
        : state(status), cfg(std::move(c)), ui(frontend), vault(store) {}
    ~Presence() {
        wipe(cfg.password);
        wipe(token);
        wipe(refresh);
    }
    void run() {
#ifdef AD_TEST_ORIGIN
        // Fixed-load acceptance is explicit in the disposable fixture; production defaults to smart.
        if (cfg.lockBaseline)
            identity.quality = {};
#endif
        Connection initial;
        bool restoring = vault && vault->load(identity, cfg.interactive);
#ifdef __APPLE__
        if (stopping())
            return;
#endif
        if (restoring) {
            if (identity.adopted) {
#if defined(AD_TEST_ORIGIN) || defined(AD_SIGNED_UPGRADE)
#ifdef AD_TEST_ORIGIN
                if (!cfg.upgradeFixture)
                    throw Denied("upgrade context unavailable");
#endif
                try {
                    previous = std::make_unique<upgrade::Source>();
                } catch (...) {
                    // Do not renew, enrol, or release the existing vault if the
                    // source cannot be locked after a restart.
                    throw Denied("source installation unavailable");
                }
#else
                throw Denied("upgrade context unavailable");
#endif
            }
            wipe(cfg.password);
            keys.derive(identity);
            // Initial refresh shares the signed reconnect backoff below. A network
            // outage must neither erase the saved identity nor trigger enrollment.
        } else {
            if (cfg.interactive) {
                ui.signInResult(SignInIssue::none);
                while (!stopping()) {
                    auto attempt = ui.takeSignIn();
                    if (!attempt) {
                        std::this_thread::sleep_for(50ms);
                        continue;
                    }
                    cfg.email = attempt->email;
                    cfg.password = attempt->secret;
                    cfg.action = attempt->kind;
                    std::string captchaTok = std::move(attempt->captchaToken);
                    attempt.reset();
#if defined(AD_TEST_ORIGIN) || defined(AD_SIGNED_UPGRADE)
                    if (cfg.action == SignIn::Kind::upgrade) {
                        wipe(captchaTok);
                        if (tryUpgrade(initial))
                            break;
                        continue;
                    }
#endif
                    try {
                        if (cfg.action == SignIn::Kind::registration) {
                            Json request{
                                {"email", cfg.email}, {"password", cfg.password}, {"locale", "zh-CN"}};
                            if (!captchaTok.empty())
                                request["captcha_token"] = captchaTok;
                            wipe(captchaTok);
                            auto result = accountRequest("/v1/auth/register", request);
                            if (!result.is_object() || result.value("status", "") != "verification_required")
                                throw Failure("unexpected registration response");
                            ui.signInResult(SignInIssue::verification, cfg.email);
                        } else {
                            wipe(captchaTok);
                            authorize(false);
#ifdef __APPLE__
                            // Ensure storage before enrolling a new device.
                            // Authorization may expire while waiting for the
                            // local menu. Never replay a submitted password.
                            if (vault) {
                                try {
                                    vault->prepareEnrollment();
                                } catch (...) {
                                    invalidateRefresh();
                                    wipe(token);
                                    throw;
                                }
                            }
                            if (stopping() || Clock::now() >= grantUntil) {
                                invalidateRefresh();
                                wipe(token);
                                if (stopping())
                                    return;
                                ui.signInResult(SignInIssue::none);
                                continue;
                            }
#endif
                            break;
                        }
                    } catch (const SignInRejection &e) {
                        ui.signInResult(e.issue, cfg.email, e.seconds);
                    } catch (const Denied &) {
                        ui.signInResult(SignInIssue::denied);
                    } catch (const Failure &) {
                        ui.signInResult(SignInIssue::unavailable);
                    } catch (const Json::exception &) {
                        ui.signInResult(SignInIssue::unavailable);
                    }
                    wipe(cfg.password);
                }
                if (stopping())
                    return;
            } else if (cfg.password.empty())
                throw Denied("sign in required");
            if (!initial.socket) {
                randombytes_buf(identity.seed.data(), identity.seed.size());
                keys.derive(identity);
                if (!cfg.interactive)
                    authorize(false);
                enroll();
                if (vault)
                    vault->save(identity);
            }
        }
        ui.bindIdentity(device, user, identity.adopted);
        SessionLink link;
        FileSessions files(ui, link, identity, vault);
        DesktopSessions desktop(ui, link, identity, vault);
        Clock::time_point cutoff{};
        unsigned backoff = 1;
        bool retained = false;
        auto service = [&] {
            if (!retained)
                return;
            if (stopping() || Clock::now() >= cutoff) {
                desktop.closeAll();
                files.closeAll();
                retained = false;
                event("continuity-ended");
                return;
            }
            bool active = desktop.tick();
            retained = files.tick() || active;
        };
        while (!stopping()) {
            auto count = state.pongs.load();
            try {
                service();
                // Do not block an active data session on renewal. Expiry of
                // the current credential is a hard bound while disconnected.
                if (restoring || (!retained && Clock::now() >= rotate)) {
                    renew();
                    if (restoring) {
                        event("restored");
                        restoring = false;
                    }
                }
                Claims claims;
                files.claims(claims);
                desktop.claims(claims);
                Connection connection;
                try {
                    if (initial.socket)
                        connection = std::move(initial);
                    else if (!retained)
                        connection = authenticate(claims);
                    else {
                        // Socket/hello are isolated from all worker state. The
                        // Agent keeps polling stop, receipts and expiry during DNS,
                        // TLS and challenge waits. Only this thread mutates leases.
                        auto pending = std::async(std::launch::async, [&] { return authenticate(claims); });
                        while (pending.wait_for(15ms) != std::future_status::ready)
                            service();
                        service();
                        connection = pending.get();
                    }
                } catch (const Denied &) {
                    if (vault)
                        vault->clear();
                    throw;
                }
                if (stopping())
                    break;
                service();
                // A successful WebSocket upgrade alone never restarts the grace
                // clock. Missing, wrong-owner and expired claims all fail closed.
                desktop.revalidate(connection.keep);
                files.revalidate(connection.keep);
                if (!claims.sessions.empty()) {
                    Claims remaining;
                    desktop.claims(remaining);
                    files.claims(remaining);
                    for (auto &sid : connection.keep)
                        if (!remaining.sessions.contains(sid))
                            connection.socket->send(wire::data(7, wire::data(1, sid)));
                    event(remaining.sessions.empty() ? "continuity-refused" : "continuity-restored");
                }
                retained = false;
                cutoff = {};
                link.current = connection.socket.get();
                connected(connection, files, desktop);
                desktop.closeAll();
                files.closeAll();
                link.current = nullptr;
                if (state.proxyReload.exchange(false)) {
                    retained = false;
                    cutoff = {};
                    backoff = 1;
                    event("proxy-reloaded");
                    continue;
                }
            } catch (const Denied &) {
                link.current = nullptr;
                throw;
            } catch (const Failure &) {
                link.current = nullptr;
                if (stopping())
                    break;
                if (state.proxyReload.exchange(false)) {
                    desktop.closeAll();
                    files.closeAll();
                    retained = false;
                    cutoff = {};
                    backoff = 1;
                    event("proxy-reloaded");
                    continue;
                }
                if (cutoff == Clock::time_point{}) {
                    auto grace = 300s;
#ifdef AD_TEST_ORIGIN
                    if (fs::exists("short-signal-grace"))
                        grace = 6s;
#endif
                    cutoff = std::min(Clock::now() + grace, grantUntil);
                }
                state.phase = Phase::retrying;
                ui.invalidate();
                const bool wasActive = retained;
                retained = desktop.detach();
                retained = files.detach() || retained;
                if (retained && !wasActive)
                    event("continuity-holding");
                event("retrying");
                if (state.pongs.load() != count)
                    backoff = 1;
                auto until = Clock::now() + std::chrono::seconds(backoff);
                while (Clock::now() < until && !stopping()) {
                    retryLocalSave();
                    service();
                    std::this_thread::sleep_for(retained ? 15ms : 100ms);
                }
                backoff = std::min(16u, backoff * 2);
            }
        }
        link.current = nullptr;
        desktop.closeAll();
        files.closeAll();
        if (vault && !state.logout) {
            retryLocalSave(true);
            state.phase = Phase::stopped;
            return;
        }
        if (vault) {
            try {
                vault->clear();
            } catch (const std::exception &) {
                // A blocked local tombstone must not prevent the requested
                // server sign-out of the currently active token family.
                invalidateRefresh();
                throw;
            }
        }
        invalidateRefresh();
        state.phase = state.serviceMode && !state.quit ? Phase::signIn : Phase::stopped;
    }
};
static int app(int argc, char **argv) {
#ifndef _WIN32
    umask(0077);
#endif
#ifdef AD_TEST_ORIGIN
    if (argc != 3 || std::string_view(argv[1]) != "--lab-config")
        return 64;
#elif defined(_WIN32)
    bool loginLaunch = false, serviceLaunch = false, doInstall = false, doUninstall = false, purgeData = false;
    std::filesystem::path migratePath;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--login-item")
            loginLaunch = true;
        else if (arg == "--service")
            serviceLaunch = true;
        else if (arg == "--install-service")
            doInstall = true;
        else if (arg == "--uninstall-service")
            doUninstall = true;
        else if (arg == "--purge")
            purgeData = true;
        else if (arg == "--migrate" && i + 1 < argc)
            migratePath = argv[++i];
        else
            return 64;
    }
    if ((loginLaunch + serviceLaunch + doInstall + doUninstall) > 1)
        return 64;
#else
    if (argc != 1)
        return 64;
    (void)argv;
#endif
    if (sodium_init() < 0 || curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
        return 70;
    std::signal(SIGTERM, interrupt);
    std::signal(SIGINT, interrupt);
    int status = 1;
    try {
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
        auto bin = executableDirectory();
        if (doInstall) {
            int rc = service::installService(bin, migratePath);
            curl_global_cleanup();
            return rc;
        }
        if (doUninstall) {
            int rc = service::uninstallService(purgeData);
            curl_global_cleanup();
            return rc;
        }
        if (serviceLaunch) {
            setServiceProfileMode(true);
        } else if (service::isServicePipeAvailable()) {
            fs::current_path(profileDirectory());
            int rc = service::runServiceClient(bin, loginLaunch);
            curl_global_cleanup();
            return rc;
        } else if (loginLaunch && !registeredLoginLaunch()) {
            curl_global_cleanup();
            return 64;
        }
#else
        auto bin = executableDirectory();
#endif
#ifdef AD_TEST_ORIGIN
        auto file = fs::absolute(argv[2]);
        auto cfg = readConfig(file);
        fs::current_path(file.parent_path());
#else
        fs::current_path(profileDirectory());
        Config cfg;
        cfg.endpoint.origin = AD_ENDPOINT_ORIGIN;
        cfg.frontend = "qt";
        cfg.interactive = true;
        cfg.storage = "system";
#endif
        cfg.endpoint.proxy =
            std::make_shared<proxy::Runtime>(fs::current_path(), proxy::loadConfig(fs::current_path()));
        State state;
        state.frontend = !cfg.frontend.empty();
#ifdef __APPLE__
        state.desktop = state.frontend && fs::is_regular_file(bin / "AnkiDeskViewer") &&
                        fs::is_regular_file(bin / "AnkiDeskHost");
        state.canHost = state.desktop;
#elif defined(_WIN32)
        state.desktop = state.frontend && fs::is_regular_file(bin / "transfer" / "AnkiDeskViewer.exe");
        state.canHost = state.desktop && fs::is_regular_file(bin / "transfer" / "AnkiDeskHost.exe");
#endif
        state.interactive = cfg.interactive;
#ifdef AD_TEST_ORIGIN
        state.loginLaunch = cfg.loginFixture;
        state.upgradeAllowed = cfg.upgradeFixture;
#elif defined(_WIN32)
        state.loginLaunch = loginLaunch;
        state.serviceMode = serviceLaunch;
        state.serviceStatus = serviceLaunch ? ServiceStatus::running : service::queryStatus(bin);
#endif
        int outcome = 0;
        auto runBody = [&] {
            try {
                std::unique_ptr<Vault> store;
#if defined(AD_SIGNED_UPGRADE) && !defined(AD_TEST_ORIGIN)
                constexpr auto interactiveScope = "native-installed-v1";
#else
                constexpr auto interactiveScope = "native-interactive-v1";
#endif
                if (!cfg.storage.empty())
                    store = std::make_unique<Vault>(cfg.endpoint.origin,
                                                    cfg.interactive ? interactiveScope : cfg.email, cfg.storage);
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
                if (state.serviceMode && store) {
                    const auto handoff = fs::current_path() / L"migrate.handoff";
                    if (fs::exists(handoff)) {
                        Identity migrated;
                        if (importServiceHandoff(*store, migrated, handoff, fs::current_path())) {
                            if (cfg.endpoint.proxy)
                                cfg.endpoint.proxy->update(proxy::loadConfig(fs::current_path()));
                            event("service-migration-imported");
                        }
                    }
                }
#endif
#if defined(AD_SIGNED_UPGRADE) && !defined(AD_TEST_ORIGIN)
                state.upgradeAllowed = cfg.interactive;
#endif
                // A signed-out marker is not a fresh install. Never use a prior
                // identity as a way to undo a sign-out or device revocation.
                if (state.upgradeAllowed && fs::symlink_status("device.sealed").type() != fs::file_type::not_found)
                    state.upgradeAllowed = false;
#if defined(__APPLE__) && !defined(AD_TEST_ORIGIN)
                if (store && cfg.interactive)
                    store->recoverKey = [&](KeyResult problem) {
                        return awaitKey(state, problem, [] { return requested.load(std::memory_order_relaxed); });
                    };
#endif
                Frontend ui(state, cfg.endpoint, bin);
                if (!cfg.interactive) {
                    Presence(state, std::move(cfg), ui, store.get()).run();
                } else
                    for (;;) {
                        try {
                            Presence(state, cfg, ui, store.get()).run();
                            if (state.serviceMode && state.logout && !state.quit) {
                                state.logout = false;
                                state.renewal = RenewalCommit::clean;
                                ui.forgetAccount();
                                event("service-signed-out");
                                continue;
                            }
                            break;
                        } catch (const Denied &) {
                            if (state.quit || !store || !store->signedOut())
                                throw;
                            state.renewal = RenewalCommit::clean;
                            ui.forgetAccount();
                            event("reauth-required");
                            if (!state.serviceMode)
                                state.windowRequests.request();
                        }
                    }
            } catch (const Denied &) {
                event("denied");
                state.phase = Phase::denied;
                outcome = 3;
            } catch (const wire::Invalid &) {
                event("invalid-signal");
                outcome = 4;
            } catch (const Failure &e) {
                std::cerr << "network: " << e.what() << std::endl;
                outcome = 5;
            } catch (...) {
                event("startup-failed");
                outcome = 6;
            }
            if (!state.serviceMode)
                state.quit = true;
        };
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
        status = state.serviceMode ? service::runWindowsService(state, runBody) : tray(state, runBody);
        if (state.serviceHandoffRequested)
            service::launchInteractiveClient(bin / L"AnkiDesk.exe");
#else
        status = tray(state, runBody);
#endif
        if (status == 0)
            status = outcome;
        if (status == 0) {
            marker("finished");
            event("finished");
        }
    } catch (...) {
        event("configuration-error");
    }
    curl_global_cleanup();
    return status;
}
} // namespace ad
int main(int argc, char **argv) { return ad::app(argc, argv); }
