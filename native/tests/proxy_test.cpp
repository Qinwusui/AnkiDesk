// Unit & loopback integration tests for ad::proxy (URI parsing, persistence,
// password wipe, HTTP CONNECT 407/auth, SOCKS5h RFC 1928/1929 auth + remote DNS,
// error classification, and runtime auto-degrade without degrading on API 401).
#include "../agent/proxy.hpp"
#include "../agent/transport.hpp"
#include "../agent/proxy_json.hpp"
#include <arpa/inet.h>
#include <atomic>
#include <cassert>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <netinet/in.h>
#include <poll.h>
#include <sodium.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;
using namespace ad::proxy;

namespace {

int listenLoopback(uint16_t &portOut) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(::bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0);
    assert(::listen(fd, 8) == 0);
    socklen_t len = sizeof(addr);
    assert(::getsockname(fd, reinterpret_cast<sockaddr *>(&addr), &len) == 0);
    portOut = ntohs(addr.sin_port);
    return fd;
}

bool recvExact(int fd, void *buf, size_t n) {
    auto *p = static_cast<unsigned char *>(buf);
    while (n > 0) {
        ssize_t r = ::recv(fd, p, n, 0);
        if (r <= 0)
            return false;
        p += r;
        n -= size_t(r);
    }
    return true;
}

void sendAll(int fd, const void *buf, size_t n) {
    auto *p = static_cast<const unsigned char *>(buf);
    while (n > 0) {
        ssize_t w = ::send(fd, p, n, 0);
        if (w <= 0)
            return;
        p += w;
        n -= size_t(w);
    }
}

void testParseUri() {
    auto a = parseUri("http://alice:p%40ss@127.0.0.1:8080");
    assert(a && a->mode == Mode::Http && a->host == "127.0.0.1" && a->port == 8080 &&
           a->username == "alice" && a->password == "p@ss" && a->hasPassword);

    auto b = parseUri("socks5://bob:secret@[::1]:1080/ignored?x=1");
    assert(b && b->mode == Mode::Socks5 && b->host == "::1" && b->port == 1080 &&
           b->username == "bob" && b->password == "secret");

    auto c = parseUri("socks5h://proxy.example.com:1081");
    assert(c && c->mode == Mode::Socks5 && c->host == "proxy.example.com" && c->port == 1081 &&
           c->username.empty() && c->password.empty() && !c->hasPassword);

    auto d = parseUri("192.0.2.123:3128", Mode::Http);
    assert(d && d->mode == Mode::Http && d->host == "192.0.2.123" && d->port == 3128);

    assert(!parseUri("ftp://127.0.0.1:21"));
    assert(!parseUri("http://127.0.0.1:0"));
    assert(!parseUri("http://127.0.0.1:70000"));
    assert(!parseUri("http://127.0.0.1"));
    assert(!parseUri("http://bad.invalid host:8080"));
    assert(!parseUri("http://user:bad\r\npass@127.0.0.1:8080"));
    std::cout << "PASS parseUri\n";
}

void testPersistenceAndWipe() {
    fs::path dir = fs::temp_directory_path() / ("ankidesk-proxy-test-" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);

    Config initial = loadConfig(dir);
    assert(initial.mode == Mode::Direct && !initial.hasPassword);

    Config httpCfg;
    httpCfg.mode = Mode::Http;
    httpCfg.host = "127.0.0.1";
    httpCfg.port = 8888;
    httpCfg.username = "u1";
    httpCfg.password = "pw-secret";
    Config saved;
    assert(saveConfig(dir, httpCfg, false, &saved));
    assert(saved.mode == Mode::Http && saved.hasPassword && saved.password == "pw-secret");

    Config loaded = loadConfig(dir);
    assert(loaded.mode == Mode::Http && loaded.host == "127.0.0.1" && loaded.port == 8888 &&
           loaded.username == "u1" && loaded.hasPassword && loaded.password == "pw-secret");

    // Save keeping existing password when draft password is empty.
    Config keepDraft;
    keepDraft.mode = Mode::Socks5;
    keepDraft.host = "127.0.0.1";
    keepDraft.port = 1080;
    keepDraft.username = "u2";
    assert(saveConfig(dir, keepDraft, true, &saved));
    assert(saved.hasPassword && saved.password == "pw-secret");

    // Switch to System -> must immediately delete stored password.
    Config sys;
    sys.mode = Mode::System;
    assert(saveConfig(dir, sys, true, &saved));
    assert(saved.mode == Mode::System && !saved.hasPassword && saved.password.empty());
    assert(!loadStoredPassword(dir).has_value());

    // Re-save password then switch to Direct -> must remove proxy.json & password.
    assert(saveConfig(dir, httpCfg, false, &saved));
    assert(loadStoredPassword(dir).has_value());
    Config direct;
    direct.mode = Mode::Direct;
    assert(saveConfig(dir, direct, true, &saved));
    assert(!loadStoredPassword(dir).has_value());
    assert(!fs::exists(dir / "proxy.json"));

    fs::remove_all(dir);
    std::cout << "PASS persistence and password wipe\n";
}

void testJsonRoundtripAndWipe() {
    WireProxy wp{Mode::Socks5, "127.0.0.1", 1080, "alice", "top-secret"};
    auto j = toJson(wp);
    auto decoded = fromJson(j);
    assert(decoded.active() && decoded.mode == Mode::Socks5 && decoded.host == "127.0.0.1" &&
           decoded.port == 1080 && decoded.username == "alice" && decoded.password == "top-secret");
    nlohmann::json wrap{{"proxy", j}};
    wipeJsonPassword(wrap);
    assert(!wrap["proxy"].contains("password"));
    std::cout << "PASS proxy_json roundtrip and wipe\n";
}

void testErrorClassificationAndRuntime() {
    WireProxy http{Mode::Http, "127.0.0.1", 8080};
    WireProxy direct;
    assert(classifyCurlProxyError(CURLE_RECV_ERROR, 407, 407, http) == "proxy-auth-failed");
    assert(classifyCurlProxyError(CURLE_COULDNT_CONNECT, 0, 0, http) == "proxy-unreachable");
    assert(classifyCurlProxyError(CURLE_OPERATION_TIMEDOUT, 0, 0, http) == "proxy-timeout");
    assert(classifyCurlProxyError(CURLE_PROXY, 0, 0, http) == "proxy-auth-failed");
    // Once CONNECT succeeded (200), upstream timeout/401 is NOT a proxy error.
    assert(classifyCurlProxyError(CURLE_OK, 200, 401, http).empty());
    assert(classifyCurlProxyError(CURLE_OPERATION_TIMEDOUT, 200, 0, http).empty());
    // Direct connections never classify as proxy errors.
    assert(classifyCurlProxyError(CURLE_COULDNT_CONNECT, 0, 0, direct).empty());

    Config cfg;
    cfg.mode = Mode::Http;
    cfg.host = "127.0.0.1";
    cfg.port = 1;
    Runtime rt("", cfg);
    assert(rt.resolve("https://example.invalid").active());
    rt.degrade("proxy-unreachable");
    assert(rt.degraded());
    assert(!rt.resolve("https://example.invalid").active());
    assert(rt.snapshot().mode == Mode::Http && rt.snapshot().activeMode == Mode::Direct);
    rt.recover();
    assert(!rt.degraded() && rt.resolve("https://example.invalid").active());
    std::cout << "PASS error classification and runtime degradation\n";
}

void testMockHttpConnectProxy() {
    uint16_t proxyPort = 0;
    int listenFd = listenLoopback(proxyPort);
    std::atomic_bool stop{false};
    std::atomic_int sawAuth{0}, sawNoAuth{0};

    std::thread server([&] {
        // Basic base64 for "alice:secret" -> "YWxpY2U6c2VjcmV0"
        const std::string expected = "Proxy-Authorization: Basic YWxpY2U6c2VjcmV0";
        while (!stop.load()) {
            pollfd p{listenFd, POLLIN, 0};
            if (::poll(&p, 1, 100) <= 0)
                continue;
            int cli = ::accept(listenFd, nullptr, nullptr);
            if (cli < 0)
                continue;
            std::string req;
            char buf[2048];
            while (req.find("\r\n\r\n") == std::string::npos && req.size() < 8192) {
                ssize_t n = ::recv(cli, buf, sizeof(buf), 0);
                if (n <= 0)
                    break;
                req.append(buf, size_t(n));
            }
            if (req.find(expected) != std::string::npos) {
                sawAuth.fetch_add(1);
                const char *ok = "HTTP/1.1 200 Connection Established\r\n\r\n";
                sendAll(cli, ok, std::strlen(ok));
                // Close immediately (no upstream TLS target needed; proxy auth succeeded).
            } else {
                sawNoAuth.fetch_add(1);
                const char *deny =
                    "HTTP/1.1 407 Proxy Authentication Required\r\n"
                    "Proxy-Authenticate: Basic realm=\"test\"\r\n"
                    "Content-Length: 0\r\nConnection: close\r\n\r\n";
                sendAll(cli, deny, std::strlen(deny));
            }
            ::close(cli);
        }
    });

    // Wrong credentials -> proxy-auth-failed
    {
        ad::Endpoint ep;
        ep.origin = "https://unresolvable.invalid:9443";
        Config bad;
        bad.mode = Mode::Http;
        bad.host = "127.0.0.1";
        bad.port = proxyPort;
        bad.username = "alice";
        bad.password = "wrong";
        auto res = testProxy(ep, bad);
        assert(!res.controlOk && res.controlError == "proxy-auth-failed");
        assert(sawNoAuth.load() >= 1);
    }

    // Valid credentials -> HTTP CONNECT accepted (so NOT proxy-auth-failed; server-unreachable because mock closes tunnel).
    {
        ad::Endpoint ep;
        ep.origin = "https://unresolvable.invalid:9443";
        Config good;
        good.mode = Mode::Http;
        good.host = "127.0.0.1";
        good.port = proxyPort;
        good.username = "alice";
        good.password = "secret";
        auto res = testProxy(ep, good);
        if (res.controlOk || res.controlError != "server-unreachable") {
            std::cerr << "good HTTP CONNECT got controlOk=" << res.controlOk
                      << " controlError=" << res.controlError
                      << " sawAuth=" << sawAuth.load() << "\n";
        }
        assert(!res.controlOk && res.controlError == "server-unreachable");
        assert(sawAuth.load() >= 1);
    }

    stop = true;
    server.join();
    ::close(listenFd);
    std::cout << "PASS mock HTTP CONNECT proxy (407 auth fail -> auth accepted)\n";
}

void testMockSocks5hProxy() {
    uint16_t proxyPort = 0;
    int listenFd = listenLoopback(proxyPort);
    std::atomic_bool stop{false};
    std::atomic_bool sawDomainAtyp{false};
    std::atomic_bool sawValidAuth{false};
    std::atomic_bool sawBadAuth{false};

    std::thread server([&] {
        while (!stop.load()) {
            pollfd p{listenFd, POLLIN, 0};
            if (::poll(&p, 1, 100) <= 0)
                continue;
            int cli = ::accept(listenFd, nullptr, nullptr);
            if (cli < 0)
                continue;
            unsigned char hdr[2];
            if (!recvExact(cli, hdr, 2) || hdr[0] != 5) {
                ::close(cli);
                continue;
            }
            std::vector<unsigned char> methods(hdr[1]);
            if (!recvExact(cli, methods.data(), methods.size())) {
                ::close(cli);
                continue;
            }
            unsigned char sel[2] = {5, 2}; // Username/password RFC 1929
            sendAll(cli, sel, 2);

            unsigned char aver[2];
            if (!recvExact(cli, aver, 2) || aver[0] != 1) {
                ::close(cli);
                continue;
            }
            std::string user(aver[1], '\0');
            if (!recvExact(cli, user.data(), user.size())) {
                ::close(cli);
                continue;
            }
            unsigned char plen = 0;
            if (!recvExact(cli, &plen, 1)) {
                ::close(cli);
                continue;
            }
            std::string pass(plen, '\0');
            if (!recvExact(cli, pass.data(), pass.size())) {
                ::close(cli);
                continue;
            }
            if (user != "bob" || pass != "pw123") {
                sawBadAuth = true;
                unsigned char fail[2] = {1, 1};
                sendAll(cli, fail, 2);
                ::close(cli);
                continue;
            }
            sawValidAuth = true;
            unsigned char okAuth[2] = {1, 0};
            sendAll(cli, okAuth, 2);

            unsigned char req[4];
            if (!recvExact(cli, req, 4) || req[0] != 5 || req[1] != 1) {
                ::close(cli);
                continue;
            }
            // Verify ATYP == 0x03 (domain name -> remote DNS / socks5h!)
            if (req[3] == 3) {
                unsigned char dlen = 0;
                if (recvExact(cli, &dlen, 1)) {
                    std::string host(dlen, '\0');
                    unsigned char portBytes[2];
                    if (recvExact(cli, host.data(), dlen) && recvExact(cli, portBytes, 2)) {
                        if (host == "unresolvable.invalid")
                            sawDomainAtyp = true;
                    }
                }
            }
            // Reply general failure (0x01) or host unreachable (0x04) since no real upstream exists.
            unsigned char rep[10] = {5, 4, 0, 1, 0, 0, 0, 0, 0, 0};
            sendAll(cli, rep, sizeof(rep));
            ::close(cli);
        }
    });

    // Bad SOCKS5 auth
    {
        ad::Endpoint ep;
        ep.origin = "https://unresolvable.invalid:9443";
        Config bad;
        bad.mode = Mode::Socks5;
        bad.host = "127.0.0.1";
        bad.port = proxyPort;
        bad.username = "bob";
        bad.password = "nope";
        auto res = testProxy(ep, bad);
        assert(!res.controlOk && res.controlError == "proxy-auth-failed");
        assert(sawBadAuth.load());
    }

    // Valid SOCKS5h auth + domain forwarded verbatim (ATYP=0x03)
    {
        ad::Endpoint ep;
        ep.origin = "https://unresolvable.invalid:9443";
        Config good;
        good.mode = Mode::Socks5;
        good.host = "127.0.0.1";
        good.port = proxyPort;
        good.username = "bob";
        good.password = "pw123";
        auto res = testProxy(ep, good);
        assert(!res.controlOk);
        assert(sawValidAuth.load() && sawDomainAtyp.load());
    }

    stop = true;
    server.join();
    ::close(listenFd);
    std::cout << "PASS mock SOCKS5h proxy (RFC 1929 auth + ATYP=0x03 remote DNS)\n";
}

} // namespace

int main() {
    assert(sodium_init() >= 0);
    assert(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK);
    testParseUri();
    testPersistenceAndWipe();
    testJsonRoundtripAndWipe();
    testErrorClassificationAndRuntime();
    testMockHttpConnectProxy();
    testMockSocks5hProxy();
    curl_global_cleanup();
    std::cout << "ALL DESKTOP PROXY TESTS PASSED\n";
    return 0;
}
