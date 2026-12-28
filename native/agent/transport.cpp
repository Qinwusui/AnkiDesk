#include "transport.hpp"
#include "account_error.hpp"
#include "../session/cpace.hpp"
#include <algorithm>
#include <array>
#ifdef _WIN32
#include <winsock2.h>
#else
#include <poll.h>
#endif
using namespace std::chrono_literals;
namespace ad {
static void check(CURLcode code) {
    if (code != CURLE_OK)
        throw Failure(curl_easy_strerror(code));
}
template <class T> static void set(CURL *c, CURLoption opt, T value) {
    check(curl_easy_setopt(c, opt, value));
}
static Handle open_url(const Endpoint &ep, const std::string &url, bool useProxy, proxy::WireProxy &usedOut) {
    Handle h(curl_easy_init(), curl_easy_cleanup);
    if (!h)
        throw Failure("curl init");
    auto c = h.get();
    set(c, CURLOPT_URL, url.c_str());
    set(c, CURLOPT_PROTOCOLS_STR, "https,wss");
    set(c, CURLOPT_FOLLOWLOCATION, 0L);
    set(c, CURLOPT_NOSIGNAL, 1L);
    set(c, CURLOPT_CONNECTTIMEOUT_MS, 4500L);
    set(c, CURLOPT_TIMEOUT_MS, 9000L);
    set(c, CURLOPT_SSL_VERIFYPEER, 1L);
    set(c, CURLOPT_SSL_VERIFYHOST, 2L);
    set(c, CURLOPT_SSLVERSION, long(CURL_SSLVERSION_TLSv1_2));
    usedOut = (useProxy && ep.proxy) ? ep.proxy->resolve(url) : proxy::WireProxy{};
    check(proxy::applyCurlProxy(c, usedOut));
    if (!ep.ca.empty()) {
        set(c, CURLOPT_CAINFO, ep.ca.c_str());
#if defined(_WIN32) && defined(AD_TEST_ORIGIN)
        // The disposable lab CA does not distribute CRLs. Still validate chain,
        // certificate period, server name and any available revocation status.
        set(c, CURLOPT_SSL_OPTIONS, long(CURLSSLOPT_REVOKE_BEST_EFFORT));
#endif
    }
    return h;
}
static size_t append(char *p, size_t size, size_t count, void *dest) noexcept {
    auto &body = *static_cast<std::string *>(dest);
    if (size != 1 || count > wire::limit - body.size())
        return 0;
    try {
        body.append(p, count);
        return count;
    } catch (...) {
        return 0;
    }
}
static std::string request(const Endpoint &ep, const char *path, const std::string *body,
                           const std::string &bearer, const char *method = nullptr, bool allowProxyFallback = true) {
    const std::string url = ep.origin + path;
    proxy::WireProxy used;
    auto h = open_url(ep, url, allowProxyFallback, used);
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(nullptr, curl_slist_free_all);
    auto add = [&](const std::string &line) {
        auto *updated = curl_slist_append(headers.get(), line.c_str());
        if (!updated)
            throw Failure("headers");
        headers.release();
        headers.reset(updated);
    };
    add("Content-Type: application/json");
    if (!bearer.empty()) {
        if (bearer.find_first_of("\r\n") != std::string::npos || bearer.find('\0') != std::string::npos)
            throw Denied("invalid bearer");
        add("Authorization: Bearer " + bearer);
    }
    std::string result;
    auto c = h.get();
    set(c, CURLOPT_HTTPHEADER, headers.get());
    if (body) {
        set(c, CURLOPT_POSTFIELDS, body->data());
        set(c, CURLOPT_POSTFIELDSIZE, long(body->size()));
    } else {
        set(c, CURLOPT_TIMEOUT_MS, used.active() ? 4500L : 2500L);
    }
    if (method) {
        std::string_view m(method);
        if (bearer.empty() || (m == "DELETE" ? body != nullptr : body == nullptr))
            throw Failure("invalid device request");
        set(c, CURLOPT_CUSTOMREQUEST, method);
    }
    set(c, CURLOPT_WRITEFUNCTION, &append);
    set(c, CURLOPT_WRITEDATA, &result);
    CURLcode rc = curl_easy_perform(c);
    long status = 0, connectCode = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_getinfo(c, CURLINFO_HTTP_CONNECTCODE, &connectCode);
    if (used.active() && allowProxyFallback && ep.proxy) {
        std::string proxyErr = proxy::classifyCurlProxyError(rc, connectCode, status, used);
        if (!proxyErr.empty()) {
            ep.proxy->degrade(proxyErr);
            return request(ep, path, body, bearer, method, false);
        }
    }
    check(rc);
    if (body && bearer.empty() && status >= 400 && status < 500) {
        curl_off_t retry = 0;
        if (status == 429)
            check(curl_easy_getinfo(c, CURLINFO_RETRY_AFTER, &retry));
        checkAccountStatus(path, status, result, retry);
    }
    if (status == 401 || status == 403)
        throw Denied("authentication denied");
    if (status < 200 || status >= 300)
        throw Failure("HTTP " + std::to_string(status));
    return result;
}
std::string post(const Endpoint &ep, const char *path, const std::string &body, const std::string &bearer) {
    return request(ep, path, &body, bearer);
}
void revokeDevice(const Endpoint &ep, const std::string &bearer, const std::string &id) {
    if (!auth::uuid(id))
        throw Failure("invalid device id");
    request(ep, ("/v1/devices/" + id).c_str(), nullptr, bearer, "DELETE");
}
std::string rotateConnectCode(const Endpoint &ep, const std::string &bearer, const std::string &id) {
    if (!auth::uuid(id))
        throw Failure("invalid device id");
    const std::string body = "{}";
    return request(ep, ("/v1/devices/" + id + "/connect-code/rotate").c_str(), &body, bearer, "POST");
}
std::string setAllowCodeConnect(const Endpoint &ep, const std::string &bearer, const std::string &id,
                                bool allow) {
    if (!auth::uuid(id))
        throw Failure("invalid device id");
    const std::string body = allow ? R"({"allow_code_connect":true})" : R"({"allow_code_connect":false})";
    return request(ep, ("/v1/devices/" + id + "/connect-code").c_str(), &body, bearer, "PATCH");
}
std::string getDevices(const Endpoint &ep, const std::string &bearer) {
    return request(ep, "/v1/devices", nullptr, bearer);
}
static Handle connectSocket(const Endpoint &ep, const std::string &url,
                            std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> &headers,
                            curl_socket_t &fd, bool allowProxyFallback) {
    proxy::WireProxy used;
    Handle curl = open_url(ep, url, allowProxyFallback, used);
    auto c = curl.get();
    headers.reset(curl_slist_append(nullptr, "X-AnkiDesk-Transfer-Slots: 5"));
    if (!headers || !curl_slist_append(headers.get(), "X-AnkiDesk-Cloudflare-TLS: 1"))
        throw Failure("unable to allocate signaling headers");
    set(c, CURLOPT_HTTPHEADER, headers.get());
    set(c, CURLOPT_CONNECT_ONLY, 2L);
    CURLcode rc = curl_easy_perform(c);
    long status = 0, connectCode = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_getinfo(c, CURLINFO_HTTP_CONNECTCODE, &connectCode);
    if (used.active() && allowProxyFallback && ep.proxy) {
        std::string proxyErr = proxy::classifyCurlProxyError(rc, connectCode, status, used);
        if (!proxyErr.empty()) {
            ep.proxy->degrade(proxyErr);
            return connectSocket(ep, url, headers, fd, false);
        }
    }
    check(rc);
    check(curl_easy_getinfo(c, CURLINFO_ACTIVESOCKET, &fd));
    if (fd == CURL_SOCKET_BAD)
        throw Failure("socket unavailable");
    return curl;
}
Socket::Socket(const Endpoint &ep) : curl(nullptr, curl_easy_cleanup) {
    const std::string wsUrl = "wss" + ep.origin.substr(5) + "/v1/signal";
    curl = connectSocket(ep, wsUrl, headers, fd, true);
}
bool Socket::wait(bool writing, Clock::time_point until) {
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - Clock::now()).count();
    if (left <= 0)
        return false;
    int timeout = static_cast<int>(std::min<int64_t>(left, 10000));
#ifdef _WIN32
    WSAPOLLFD p{fd, short(writing ? POLLWRNORM : POLLRDNORM), 0};
    auto n = WSAPoll(&p, 1, timeout);
#else
    pollfd p{fd, short(writing ? POLLOUT : POLLIN), 0};
    auto n = poll(&p, 1, timeout);
    if (n < 0 && errno == EINTR)
        return false;
#endif
    if (n < 0)
        throw Failure("socket wait");
    return n > 0;
}
void Socket::send(std::string_view msg) {
    auto deadline = Clock::now() + 4s;
    while (!msg.empty()) {
        size_t sent = 0;
        auto rc = curl_ws_send(curl.get(), msg.data(), msg.size(), &sent, 0, CURLWS_BINARY);
        msg.remove_prefix(sent);
        if (rc != CURLE_AGAIN)
            check(rc);
        if (!msg.empty() && !wait(true, deadline))
            throw Failure("write timeout");
    }
}
std::optional<std::string> Socket::receive(Clock::time_point until) {
    std::array<char, 8192> buf;
    while (Clock::now() < until) {
        size_t n = 0;
        const curl_ws_frame *frame = nullptr;
        auto rc = curl_ws_recv(curl.get(), buf.data(), buf.size(), &n, &frame);
        if (rc == CURLE_AGAIN) {
            if (!wait(false, until))
                return std::nullopt;
            continue;
        }
        check(rc);
        if (!frame || (frame->flags & CURLWS_CLOSE))
            throw Failure("channel closed");
        if (frame->flags & (CURLWS_PING | CURLWS_PONG))
            continue;
        if (!(frame->flags & CURLWS_BINARY) || n > wire::limit - pending.size())
            throw wire::Invalid{};
        pending.append(buf.data(), n);
        if (!frame->bytesleft && !(frame->flags & CURLWS_CONT)) {
            std::string out;
            out.swap(pending);
            return out;
        }
    }
    return std::nullopt;
}
} // namespace ad
