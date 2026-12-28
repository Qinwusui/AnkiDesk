#pragma once
#include "proxy_wire.hpp"
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace ad {
struct Endpoint;
}

namespace ad::proxy {

struct Config {
    Mode mode = Mode::Direct;
    std::string host;
    uint16_t port = 0;
    std::string username;
    std::string password;
    bool hasPassword = false;

    Config() = default;
    Config(const Config &) = default;
    Config &operator=(const Config &o) {
        if (this != &o) {
            wipeString(password);
            mode = o.mode;
            host = o.host;
            port = o.port;
            username = o.username;
            password = o.password;
            hasPassword = o.hasPassword;
        }
        return *this;
    }
    Config(Config &&o) noexcept
        : mode(o.mode),
          host(std::move(o.host)),
          port(o.port),
          username(std::move(o.username)),
          password(std::move(o.password)),
          hasPassword(o.hasPassword) {
        o.mode = Mode::Direct;
        o.port = 0;
        o.hasPassword = false;
    }
    Config &operator=(Config &&o) noexcept {
        if (this != &o) {
            wipeString(password);
            mode = o.mode;
            host = std::move(o.host);
            port = o.port;
            username = std::move(o.username);
            password = std::move(o.password);
            hasPassword = o.hasPassword;
            o.mode = Mode::Direct;
            o.port = 0;
            o.hasPassword = false;
        }
        return *this;
    }
    ~Config() { wipeString(password); }

    bool manual() const { return mode == Mode::Http || mode == Mode::Socks5; }
};

struct TestResult {
    bool controlOk = false;
    int controlMs = 0;
    std::string controlError;
    bool relayOk = false;
    int relayMs = 0;
    std::string relayError;
};

struct Snapshot {
    Mode mode = Mode::Direct;
    std::string host;
    uint16_t port = 0;
    std::string username;
    bool hasPassword = false;
    Mode activeMode = Mode::Direct;
    bool degraded = false;
    std::string degradedReason;
};

// Parses proxy URIs ("http://user:pass@proxy.example:8080", "socks5://...", "socks5h://...",
// or bare "[::1]:port" / "host:port"). Returns nullopt on invalid syntax or bounds.
std::optional<Config> parseUri(std::string_view raw, Mode fallbackMode = Mode::Http);

// Platform-backed secret storage (macOS Keychain / Windows DPAPI).
std::optional<std::string> loadStoredPassword(const std::filesystem::path &dir);
bool storePassword(const std::filesystem::path &dir, const std::string &password);
void clearStoredPassword(const std::filesystem::path &dir);

// Device-level persistence independent of device.sealed so proxy works pre-login
// and survives logout. Switching to Direct/System immediately deletes stored password.
Config loadConfig(const std::filesystem::path &dir);
bool saveConfig(const std::filesystem::path &dir, const Config &cfg, bool keepSavedPassword,
                Config *savedOut = nullptr);

// System static proxy + PAC resolver (2.5s timeout).
WireProxy resolveSystemProxy(std::string_view targetUrl);

// Maps libcurl error codes + HTTP response code into a proxy error reason if and
// only if the error belongs to the proxy layer (returns empty string otherwise).
std::string classifyCurlProxyError(CURLcode code, long httpConnectCode, long httpStatus,
                                   const WireProxy &used);

// Dual-layer connectivity probe:
//  1) HTTPS GET <ep.origin>/v1/version (checks proxy reachability + auth)
//  2) TLS connect to turn.cloudflare.com:443 (or ep.origin under AD_TEST_ORIGIN)
TestResult testProxy(const Endpoint &ep, const Config &draft);

// Thread-safe live proxy runtime owned by Agent and referenced by Endpoint.
class Runtime {
    mutable std::mutex mutex;
    Config saved;
    bool degradedFlag = false;
    std::string degradedReason;
    std::filesystem::path dir;

  public:
    Runtime() = default;
    explicit Runtime(std::filesystem::path profileDir, Config initial = {})
        : saved(std::move(initial)), dir(std::move(profileDir)) {}

    std::filesystem::path profileDir() const {
        std::lock_guard lock(mutex);
        return dir;
    }

    Config config() const {
        std::lock_guard lock(mutex);
        return saved;
    }

    void update(Config next, bool clearDegraded = true) {
        std::lock_guard lock(mutex);
        saved = std::move(next);
        if (clearDegraded) {
            degradedFlag = false;
            degradedReason.clear();
        }
    }

    bool degraded() const {
        std::lock_guard lock(mutex);
        return degradedFlag;
    }

    void degrade(std::string reason) {
        std::lock_guard lock(mutex);
        if (saved.mode == Mode::Direct)
            return;
        degradedFlag = true;
        degradedReason = std::move(reason);
    }

    void recover() {
        std::lock_guard lock(mutex);
        degradedFlag = false;
        degradedReason.clear();
    }

    // Resolves the proxy to use for targetUrl right now (returns Direct if degraded).
    WireProxy resolve(std::string_view targetUrl) const;

    Snapshot snapshot() const;
};

} // namespace ad::proxy
