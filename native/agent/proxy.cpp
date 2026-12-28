#include "proxy.hpp"
#include "transport.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <system_error>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ad::proxy {
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

int hexValue(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

bool percentDecode(std::string_view in, std::string &out) {
    out.clear();
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%') {
            if (i + 2 >= in.size())
                return false;
            int hi = hexValue(in[i + 1]);
            int lo = hexValue(in[i + 2]);
            if (hi < 0 || lo < 0)
                return false;
            char ch = char((hi << 4) | lo);
            if (ch == '\0' || ch == '\r' || ch == '\n')
                return false;
            out.push_back(ch);
            i += 2;
        } else {
            if (in[i] == '\0' || in[i] == '\r' || in[i] == '\n')
                return false;
            out.push_back(in[i]);
        }
    }
    return true;
}

bool parsePort(std::string_view text, uint16_t &port) {
    if (text.empty() || text.size() > 5)
        return false;
    unsigned n = 0;
    auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
    if (ec != std::errc{} || end != text.data() + text.size() || n == 0 || n > 65535)
        return false;
    port = uint16_t(n);
    return true;
}

fs::path configFilePath(const fs::path &dir) { return dir / "proxy.json"; }

bool writePrivateFile(const fs::path &path, const std::string &content) {
    auto tmp = path;
    tmp += ".tmp";
#ifdef _WIN32
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(content.data(), std::streamsize(content.size()));
    out.flush();
    if (!out)
        return false;
    out.close();
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(path, ec);
        ec.clear();
        fs::rename(tmp, path, ec);
    }
    return !ec;
#else
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0)
        return false;
    size_t off = 0;
    while (off < content.size()) {
        ssize_t n = ::write(fd, content.data() + off, content.size() - off);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            ::close(fd);
            std::error_code ec;
            fs::remove(tmp, ec);
            return false;
        }
        off += size_t(n);
    }
    bool ok = ::fsync(fd) == 0;
    ::close(fd);
    if (!ok) {
        std::error_code ec;
        fs::remove(tmp, ec);
        return false;
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
#endif
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.remove_suffix(1);
    return s;
}

size_t discardBody(char *, size_t size, size_t nmemb, void *) noexcept { return size * nmemb; }

WireProxy toWire(const Config &cfg, std::string_view targetUrl) {
    if (cfg.mode == Mode::Direct)
        return {};
    if (cfg.mode == Mode::System)
        return resolveSystemProxy(targetUrl);
    if (!cfg.manual() || !validHostChars(cfg.host) || cfg.port == 0)
        return {};
    return WireProxy{cfg.mode, cfg.host, cfg.port, cfg.username, cfg.password};
}

} // namespace

std::optional<Config> parseUri(std::string_view raw, Mode fallbackMode) {
    std::string_view s = trim(raw);
    if (s.empty() || s.size() > 1024)
        return std::nullopt;
    for (unsigned char c : s) {
        if (c == '\0' || c == '\r' || c == '\n')
            return std::nullopt;
    }

    Mode mode = fallbackMode == Mode::Socks5 ? Mode::Socks5 : Mode::Http;
    size_t schemePos = s.find("://");
    if (schemePos != std::string_view::npos) {
        auto scheme = s.substr(0, schemePos);
        std::string lower;
        lower.reserve(scheme.size());
        for (char c : scheme)
            lower.push_back(char(std::tolower(static_cast<unsigned char>(c))));
        if (lower == "http")
            mode = Mode::Http;
        else if (lower == "socks5" || lower == "socks5h")
            mode = Mode::Socks5;
        else
            return std::nullopt;
        s.remove_prefix(schemePos + 3);
    }

    // Strip any path/query/fragment suffix.
    if (size_t cut = s.find_first_of("/?#"); cut != std::string_view::npos)
        s = s.substr(0, cut);
    if (s.empty())
        return std::nullopt;

    Config out;
    out.mode = mode;

    // Split optional user[:pass]@ using the last '@'.
    if (size_t at = s.rfind('@'); at != std::string_view::npos) {
        std::string_view creds = s.substr(0, at);
        s.remove_prefix(at + 1);
        std::string_view rawUser = creds;
        std::string_view rawPass;
        if (size_t colon = creds.find(':'); colon != std::string_view::npos) {
            rawUser = creds.substr(0, colon);
            rawPass = creds.substr(colon + 1);
        }
        if (!percentDecode(rawUser, out.username) || !percentDecode(rawPass, out.password))
            return std::nullopt;
        if (!validCredChars(out.username) || !validCredChars(out.password))
            return std::nullopt;
        out.hasPassword = !out.password.empty();
    }

    std::string_view hostPart;
    std::string_view portPart;
    if (!s.empty() && s.front() == '[') {
        size_t close = s.find(']');
        if (close == std::string_view::npos || close == 1)
            return std::nullopt;
        hostPart = s.substr(1, close - 1);
        std::string_view rest = s.substr(close + 1);
        if (rest.empty() || rest.front() != ':')
            return std::nullopt;
        portPart = rest.substr(1);
    } else {
        size_t colon = s.rfind(':');
        if (colon == std::string_view::npos)
            return std::nullopt;
        hostPart = s.substr(0, colon);
        portPart = s.substr(colon + 1);
    }

    uint16_t port = 0;
    if (!validHostChars(hostPart) || !parsePort(portPart, port))
        return std::nullopt;
    out.host = std::string(hostPart);
    out.port = port;
    return out;
}

Config loadConfig(const fs::path &dir) {
    Config cfg;
    if (dir.empty())
        return cfg;
    std::error_code ec;
    const auto path = configFilePath(dir);
    if (!fs::is_regular_file(path, ec) || fs::is_symlink(path, ec) || fs::file_size(path, ec) > 8192)
        return cfg;
    std::ifstream in(path);
    if (!in)
        return cfg;
    Json j = Json::parse(in, nullptr, false);
    if (!j.is_object())
        return cfg;
    const auto modeStr = j.value("mode", "direct");
    if (!isValidModeName(modeStr))
        return cfg;
    cfg.mode = parseMode(modeStr);
    if (!cfg.manual())
        return cfg;
    const auto host = j.value("host", "");
    const int port = j.value("port", 0);
    const auto user = j.value("username", "");
    if (!validHostChars(host) || port <= 0 || port > 65535 || !validCredChars(user)) {
        cfg = Config{};
        return cfg;
    }
    cfg.host = host;
    cfg.port = uint16_t(port);
    cfg.username = user;
    cfg.hasPassword = j.value("hasPassword", false);
    if (cfg.hasPassword) {
        auto pw = loadStoredPassword(dir);
        if (pw && validCredChars(*pw)) {
            cfg.password = std::move(*pw);
            cfg.hasPassword = !cfg.password.empty();
        } else {
            cfg.hasPassword = false;
        }
    }
    return cfg;
}

bool saveConfig(const fs::path &dir, const Config &draft, bool keepSavedPassword, Config *savedOut) {
    if (dir.empty())
        return false;
    const auto path = configFilePath(dir);
    std::error_code ec;

    if (draft.mode == Mode::Direct) {
        clearStoredPassword(dir);
        fs::remove(path, ec);
        if (savedOut)
            *savedOut = Config{};
        return true;
    }

    if (draft.mode == Mode::System) {
        clearStoredPassword(dir);
        Json j{{"v", 1}, {"mode", "system"}};
        if (!writePrivateFile(path, j.dump()))
            return false;
        if (savedOut) {
            Config out;
            out.mode = Mode::System;
            *savedOut = std::move(out);
        }
        return true;
    }

    if (!validHostChars(draft.host) || draft.port == 0 || !validCredChars(draft.username) ||
        !validCredChars(draft.password))
        return false;

    std::string finalPass;
    bool hasPassword = false;
    if (!draft.password.empty()) {
        if (!storePassword(dir, draft.password))
            return false;
        finalPass = draft.password;
        hasPassword = true;
    } else if (keepSavedPassword) {
        auto existing = loadStoredPassword(dir);
        if (existing && !existing->empty() && validCredChars(*existing)) {
            finalPass = std::move(*existing);
            hasPassword = true;
        } else {
            clearStoredPassword(dir);
        }
    } else {
        clearStoredPassword(dir);
    }

    Json j{{"v", 1},
           {"mode", modeName(draft.mode)},
           {"host", draft.host},
           {"port", draft.port},
           {"username", draft.username},
           {"hasPassword", hasPassword}};
    const bool ok = writePrivateFile(path, j.dump());
    if (ok && savedOut) {
        Config out;
        out.mode = draft.mode;
        out.host = draft.host;
        out.port = draft.port;
        out.username = draft.username;
        out.password = std::move(finalPass);
        out.hasPassword = hasPassword;
        *savedOut = std::move(out);
    } else {
        wipeString(finalPass);
    }
    return ok;
}

std::string classifyCurlProxyError(CURLcode code, long httpConnectCode, long httpStatus,
                                   const WireProxy &used) {
    if (!used.active())
        return {};
    if (httpConnectCode == 407 || httpStatus == 407)
        return "proxy-auth-failed";
    if (code == CURLE_COULDNT_RESOLVE_PROXY)
        return "proxy-unreachable";
    if (code == CURLE_PROXY) {
        // libcurl returns CURLE_PROXY for both SOCKS5 auth rejection and CONNECT errors.
        return "proxy-auth-failed";
    }
    if (httpConnectCode >= 400 && httpConnectCode < 600)
        return "proxy-unreachable";
    if (code == CURLE_COULDNT_CONNECT || code == CURLE_OPERATION_TIMEDOUT || code == CURLE_SEND_ERROR ||
        code == CURLE_RECV_ERROR) {
        // Once HTTP CONNECT succeeded (200), a timeout or reset is upstream, not proxy.
        if (used.mode == Mode::Http && httpConnectCode == 200)
            return {};
        return code == CURLE_OPERATION_TIMEDOUT ? "proxy-timeout" : "proxy-unreachable";
    }
    return {};
}

TestResult testProxy(const Endpoint &ep, const Config &draft) {
    TestResult res;
    if (draft.manual() && (!validHostChars(draft.host) || draft.port == 0 || !validCredChars(draft.username) ||
                           !validCredChars(draft.password))) {
        res.controlError = "invalid-proxy";
        res.relayError = "invalid-proxy";
        return res;
    }

    auto configureCommon = [&](CURL *c, const std::string &url, const WireProxy &p, long timeoutMs) {
        curl_easy_setopt(c, CURLOPT_URL, url.c_str());
        curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
        curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, timeoutMs);
        curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, timeoutMs);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
        curl_easy_setopt(c, CURLOPT_SSLVERSION, long(CURL_SSLVERSION_TLSv1_2));
        if (!ep.ca.empty()) {
            curl_easy_setopt(c, CURLOPT_CAINFO, ep.ca.c_str());
#if defined(_WIN32) && defined(AD_TEST_ORIGIN)
            curl_easy_setopt(c, CURLOPT_SSL_OPTIONS, long(CURLSSLOPT_REVOKE_BEST_EFFORT));
#endif
        }
        applyCurlProxy(c, p);
    };

    // Probe 1: Control API (/v1/version)
    {
        const std::string controlUrl = ep.origin + "/v1/version";
        WireProxy p = toWire(draft, controlUrl);
        Handle h(curl_easy_init(), curl_easy_cleanup);
        if (!h) {
            res.controlError = "proxy-unreachable";
        } else {
            auto t0 = std::chrono::steady_clock::now();
            configureCommon(h.get(), controlUrl, p, 6000L);
            curl_easy_setopt(h.get(), CURLOPT_WRITEFUNCTION, &discardBody);
            CURLcode rc = curl_easy_perform(h.get());
            auto t1 = std::chrono::steady_clock::now();
            res.controlMs = int(std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count());
            long status = 0, connectCode = 0;
            curl_easy_getinfo(h.get(), CURLINFO_RESPONSE_CODE, &status);
            curl_easy_getinfo(h.get(), CURLINFO_HTTP_CONNECTCODE, &connectCode);
            if (rc == CURLE_OK && status >= 200 && status < 300) {
                res.controlOk = true;
            } else if (status == 407 || connectCode == 407) {
                res.controlError = "proxy-auth-failed";
            } else if (auto perr = classifyCurlProxyError(rc, connectCode, status, p); !perr.empty()) {
                res.controlError = std::move(perr);
            } else if (rc == CURLE_OPERATION_TIMEDOUT) {
                res.controlError = "proxy-timeout";
            } else {
                res.controlError = "server-unreachable";
            }
        }
    }

    // Probe 2: TURN/TLS relay reachability
    {
#ifdef AD_TEST_ORIGIN
        const std::string relayUrl = ep.origin;
#else
        const std::string relayUrl = "https://turn.cloudflare.com:443";
#endif
        WireProxy p = toWire(draft, relayUrl);
        Handle h(curl_easy_init(), curl_easy_cleanup);
        if (!h) {
            res.relayError = "relay-unreachable";
        } else {
            auto t0 = std::chrono::steady_clock::now();
            configureCommon(h.get(), relayUrl, p, 5000L);
            curl_easy_setopt(h.get(), CURLOPT_CONNECT_ONLY, 1L);
            curl_easy_setopt(h.get(), CURLOPT_SSL_ENABLE_ALPN, 0L);
            CURLcode rc = curl_easy_perform(h.get());
            auto t1 = std::chrono::steady_clock::now();
            res.relayMs = int(std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count());
            long connectCode = 0;
            curl_easy_getinfo(h.get(), CURLINFO_HTTP_CONNECTCODE, &connectCode);
            if (rc == CURLE_OK) {
                res.relayOk = true;
            } else if (connectCode == 407) {
                res.relayError = "proxy-auth-failed";
            } else if (auto perr = classifyCurlProxyError(rc, connectCode, 0, p); !perr.empty()) {
                res.relayError = std::move(perr);
            } else if (rc == CURLE_OPERATION_TIMEDOUT) {
                res.relayError = "relay-timeout";
            } else {
                res.relayError = "relay-unreachable";
            }
        }
    }

    return res;
}

WireProxy Runtime::resolve(std::string_view targetUrl) const {
    Config copy;
    {
        std::lock_guard lock(mutex);
        if (degradedFlag || saved.mode == Mode::Direct)
            return {};
        copy = saved;
    }
    return toWire(copy, targetUrl);
}

Snapshot Runtime::snapshot() const {
    std::lock_guard lock(mutex);
    Snapshot s;
    s.mode = saved.mode;
    s.host = saved.host;
    s.port = saved.port;
    s.username = saved.username;
    s.hasPassword = saved.hasPassword;
    s.degraded = degradedFlag;
    s.degradedReason = degradedReason;
    s.activeMode = degradedFlag ? Mode::Direct : saved.mode;
    return s;
}

} // namespace ad::proxy
