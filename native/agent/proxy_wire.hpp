#pragma once
// Header-only proxy wire representation shared by AnkiDeskAgent and media workers.
// Avoids linking platform Keychain/DPAPI/CFNetwork/WinHTTP code into workers.
#include <curl/curl.h>
#include <sodium.h>
#include <cstdint>
#include <string>
#include <string_view>

namespace ad::proxy {

enum class Mode { Direct = 0, System = 1, Http = 2, Socks5 = 3 };

inline const char *modeName(Mode m) {
    switch (m) {
    case Mode::Direct:
        return "direct";
    case Mode::System:
        return "system";
    case Mode::Http:
        return "http";
    case Mode::Socks5:
        return "socks5";
    }
    return "direct";
}

inline Mode parseMode(std::string_view raw) {
    if (raw == "system")
        return Mode::System;
    if (raw == "http")
        return Mode::Http;
    if (raw == "socks5" || raw == "socks5h")
        return Mode::Socks5;
    return Mode::Direct;
}

inline bool isValidModeName(std::string_view raw) {
    return raw == "direct" || raw == "system" || raw == "http" || raw == "socks5" || raw == "socks5h";
}

inline void wipeString(std::string &s) {
    if (!s.empty()) {
        sodium_memzero(s.data(), s.size());
        s.clear();
    }
}

struct WireProxy {
    Mode mode = Mode::Direct;
    std::string host;
    uint16_t port = 0;
    std::string username;
    std::string password;

    WireProxy() = default;
    WireProxy(Mode m, std::string h, uint16_t p, std::string u = {}, std::string pw = {})
        : mode(m), host(std::move(h)), port(p), username(std::move(u)), password(std::move(pw)) {}
    WireProxy(const WireProxy &) = default;
    WireProxy &operator=(const WireProxy &o) {
        if (this != &o) {
            wipeString(password);
            mode = o.mode;
            host = o.host;
            port = o.port;
            username = o.username;
            password = o.password;
        }
        return *this;
    }
    WireProxy(WireProxy &&o) noexcept
        : mode(o.mode),
          host(std::move(o.host)),
          port(o.port),
          username(std::move(o.username)),
          password(std::move(o.password)) {
        o.mode = Mode::Direct;
        o.port = 0;
    }
    WireProxy &operator=(WireProxy &&o) noexcept {
        if (this != &o) {
            wipeString(password);
            mode = o.mode;
            host = std::move(o.host);
            port = o.port;
            username = std::move(o.username);
            password = std::move(o.password);
            o.mode = Mode::Direct;
            o.port = 0;
        }
        return *this;
    }
    ~WireProxy() { wipeString(password); }

    bool active() const { return (mode == Mode::Http || mode == Mode::Socks5) && !host.empty() && port != 0; }
};

inline bool validHostChars(std::string_view host) {
    if (host.empty() || host.size() > 253)
        return false;
    for (unsigned char c : host) {
        if (c <= 32 || c >= 127 || c == '/' || c == '\\' || c == '@' || c == '?' || c == '#')
            return false;
    }
    return true;
}

inline bool validCredChars(std::string_view s) {
    if (s.size() > 256)
        return false;
    for (unsigned char c : s) {
        if (c == '\0' || c == '\r' || c == '\n')
            return false;
    }
    return true;
}

inline std::string formatHostPort(const WireProxy &p) {
    if (p.host.find(':') != std::string::npos && p.host.front() != '[')
        return "[" + p.host + "]:" + std::to_string(p.port);
    return p.host + ":" + std::to_string(p.port);
}

// Applies proxy settings to a CURL handle. Always resets proxy options explicitly
// so environment variables (HTTP_PROXY/ALL_PROXY) can never leak in unexpectedly.
inline CURLcode applyCurlProxy(CURL *c, const WireProxy &p) {
    CURLcode rc = curl_easy_setopt(c, CURLOPT_NOPROXY, "");
    if (rc != CURLE_OK)
        return rc;
    if (!p.active()) {
        return curl_easy_setopt(c, CURLOPT_PROXY, "");
    }
    std::string hp = formatHostPort(p);
    rc = curl_easy_setopt(c, CURLOPT_PROXY, hp.c_str());
    if (rc != CURLE_OK)
        return rc;
    if (p.mode == Mode::Http) {
        rc = curl_easy_setopt(c, CURLOPT_PROXYTYPE, long(CURLPROXY_HTTP));
        if (rc != CURLE_OK)
            return rc;
        rc = curl_easy_setopt(c, CURLOPT_HTTPPROXYTUNNEL, 1L);
        if (rc != CURLE_OK)
            return rc;
        rc = curl_easy_setopt(c, CURLOPT_PROXYAUTH, long(CURLAUTH_BASIC | CURLAUTH_DIGEST | CURLAUTH_NTLM));
        if (rc != CURLE_OK)
            return rc;
    } else if (p.mode == Mode::Socks5) {
        // Remote DNS resolution via proxy avoids local DNS failures and IP/DNS leaks.
        rc = curl_easy_setopt(c, CURLOPT_PROXYTYPE, long(CURLPROXY_SOCKS5_HOSTNAME));
        if (rc != CURLE_OK)
            return rc;
    }
    if (!p.username.empty() || !p.password.empty()) {
        rc = curl_easy_setopt(c, CURLOPT_PROXYUSERNAME, p.username.c_str());
        if (rc != CURLE_OK)
            return rc;
        rc = curl_easy_setopt(c, CURLOPT_PROXYPASSWORD, p.password.c_str());
        if (rc != CURLE_OK)
            return rc;
    } else {
        curl_easy_setopt(c, CURLOPT_PROXYUSERNAME, nullptr);
        curl_easy_setopt(c, CURLOPT_PROXYPASSWORD, nullptr);
    }
    return CURLE_OK;
}

} // namespace ad::proxy
