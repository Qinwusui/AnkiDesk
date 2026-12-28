#pragma once
#include "../endpoint.hpp"
// One approved native WebRTC file session, one loopback socket, one pinned
// TURN origin. TLS transports TURN datagrams, not a general TCP forwarder.
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include "../agent/proxy_wire.hpp"
#include <curl/curl.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ad::turn {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Bytes = std::vector<unsigned char>;
inline void check(bool ok) {
    if (!ok)
        throw std::runtime_error("TURN/TLS unavailable");
}
inline std::string origin(std::string_view url) {
    constexpr std::string_view prefix = "turns:", suffix = "?transport=tcp";
    check(url.starts_with(prefix) && url.ends_with(suffix) && url.size() < 300);
    url.remove_prefix(prefix.size());
    url.remove_suffix(suffix.size());
    auto sep = url.find(':');
    check(sep != url.npos && sep > 0 && sep <= 253);
    auto host = url.substr(0, sep), port = url.substr(sep + 1);
    unsigned n = 0;
    auto [end, error] = std::from_chars(port.data(), port.data() + port.size(), n);
    check(!port.empty() && port.size() <= 5 && error == std::errc() && end == port.data() + port.size() &&
          n && n <= 65535);
#ifdef AD_TEST_ORIGIN
    if (host != "127.0.0.1") {
        check(host.starts_with("192.0.2."));
        auto last = host.substr(std::string_view("192.0.2.").size());
        unsigned octet = 0;
        auto [p, ec] = std::from_chars(last.data(), last.data() + last.size(), octet);
        check(ec == std::errc() && p == last.data() + last.size() && octet > 0 && octet < 255 &&
              last == std::to_string(octet));
    }
#else
    check((host == AD_ENDPOINT_HOST && port == AD_ENDPOINT_PORT) || (host == "turn.cloudflare.com" && port == "443"));
#endif
    return "https://" + std::string(url);
}

// Return zero for a partial header. The ChannelData length omits padding;
// a stream includes it, whereas a datagram may omit the trailing zeroes.
inline size_t length(const unsigned char *data, size_t count) {
    if (count < 4)
        return 0;
    size_t n = (size_t(data[2]) << 8) | data[3];
    if ((data[0] & 0xc0) == 0x40) {
        check(n > 0 && n <= 65503);
        return n + 4;
    }
    check(!(data[0] & 0xc0) && !(n % 4) && n <= 65487);
    if (count < 20)
        return 0;
    check(data[4] == 0x21 && data[5] == 0x12 && data[6] == 0xa4 && data[7] == 0x42);
    return n + 20;
}
inline size_t padded(size_t n) { return (n + 3) & ~size_t(3); }
inline bool allocate(const unsigned char *data, size_t n) {
    return n >= 20 && !data[0] && data[1] == 3 && length(data, n) == n;
}
class Stream {
    Bytes pending;

  public:
    void consume(const unsigned char *p, size_t size, auto receive) {
        check(size && size <= 65536 && pending.size() <= 65536);
        pending.insert(pending.end(), p, p + size);
        size_t pos = 0;
        while (pos < pending.size()) {
            size_t n = length(pending.data() + pos, pending.size() - pos);
            if (!n || pending.size() - pos < padded(n))
                break;
            receive(pending.data() + pos, n);
            pos += padded(n);
        }
        pending.erase(pending.begin(), pending.begin() + pos);
    }
};
class Relay {
    // The UDP endpoint is private to this worker. It is pinned to the first
    // local Allocate sender; neither it nor a peer can choose the upstream.
    curl_socket_t udp = CURL_SOCKET_BAD;
    std::atomic_bool done{false};
    std::thread thread;
    std::string upstream;
    ad::proxy::WireProxy proxy;
    unsigned port = 0;
#ifdef AD_TEST_ORIGIN
    std::string ca;
#endif
#ifdef _WIN32
    using PollFd = WSAPOLLFD;
    static void closeFd(curl_socket_t fd) { closesocket(fd); }
    static int pollFds(PollFd *fds, int n, int timeout) { return WSAPoll(fds, n, timeout); }
#else
    using PollFd = pollfd;
    static void closeFd(curl_socket_t fd) { close(fd); }
    static int pollFds(PollFd *fds, int n, int timeout) { return poll(fds, n, timeout); }
#endif
    static int progress(void *self, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
        return static_cast<Relay *>(self)->done ? 1 : 0;
    }
    static void nonblocking(curl_socket_t fd) {
#ifdef _WIN32
        u_long one = 1;
        check(ioctlsocket(fd, FIONBIO, &one) == 0);
#else
        check(fcntl(fd, F_SETFL, O_NONBLOCK) == 0);
#endif
    }
    void run() {
        std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> client(curl_easy_init(), curl_easy_cleanup);
        check(bool(client));
        auto c = client.get();
        auto set = [&](CURLoption key, auto value) { check(curl_easy_setopt(c, key, value) == CURLE_OK); };
        set(CURLOPT_URL, upstream.c_str());
        set(CURLOPT_PROTOCOLS_STR, "https");
        set(CURLOPT_CONNECT_ONLY, 1L);
        set(CURLOPT_NOSIGNAL, 1L);
        check(ad::proxy::applyCurlProxy(c, proxy) == CURLE_OK);
        set(CURLOPT_SSL_ENABLE_ALPN, 0L); // shared edge detects TURN from the Allocate header
        set(CURLOPT_SSL_VERIFYPEER, 1L);
        set(CURLOPT_SSL_VERIFYHOST, 2L);
        set(CURLOPT_SSLVERSION, long(CURL_SSLVERSION_TLSv1_2));
        set(CURLOPT_CONNECTTIMEOUT_MS, 4500L);
        set(CURLOPT_XFERINFOFUNCTION, &Relay::progress);
        set(CURLOPT_XFERINFODATA, this);
        set(CURLOPT_NOPROGRESS, 0L);
#ifdef AD_TEST_ORIGIN
        check(!ca.empty());
        set(CURLOPT_CAINFO, ca.c_str());
#ifdef _WIN32
        set(CURLOPT_SSL_OPTIONS, long(CURLSSLOPT_REVOKE_BEST_EFFORT));
#endif
#endif
        auto loop = htonl(INADDR_LOOPBACK);
        sockaddr_in peer{};
        Stream stream;
        curl_socket_t tcp = CURL_SOCKET_BAD;
        Bytes packet(65536), incoming(32768);
        size_t size = 0, off = 0;
        auto deadline = Clock::now() + 20s;
        while (!done && Clock::now() < deadline) {
            if (tcp != CURL_SOCKET_BAD) {
                for (int i = 0; i < 12 && !done; i++) {
                    size_t n = 0;
                    auto rc = curl_easy_recv(c, incoming.data(), incoming.size(), &n);
                    if (rc == CURLE_AGAIN)
                        break;
                    check(rc == CURLE_OK && n);
                    stream.consume(incoming.data(), n, [&](const unsigned char *msg, size_t count) {
                        auto sent = sendto(udp, reinterpret_cast<const char *>(msg), int(count), 0,
                                           reinterpret_cast<sockaddr *>(&peer), sizeof(peer));
                        check(sent == int(count));
                    });
                    deadline = Clock::now() + 120s;
                }
            }
            if (size == off) {
                PollFd fds[] = {{udp, POLLIN, 0}, {tcp, POLLIN, 0}};
                auto rc = pollFds(fds, tcp == CURL_SOCKET_BAD ? 1 : 2, 40);
                if (rc < 0) {
#ifndef _WIN32
                    if (errno == EINTR)
                        continue;
#endif
                    break;
                }
                if (!(fds[0].revents & POLLIN))
                    continue;
                sockaddr_in addr{};
                socklen_t len = sizeof(addr);
                auto n = recvfrom(udp, reinterpret_cast<char *>(packet.data()), int(packet.size()), 0,
                                  reinterpret_cast<sockaddr *>(&addr), &len);
                if (n < 4 || addr.sin_addr.s_addr != loop ||
                    (peer.sin_port && peer.sin_port != addr.sin_port))
                    continue;
                size_t expected = 0;
                try {
                    expected = length(packet.data(), size_t(n));
                } catch (const std::runtime_error &) {
                    continue;
                }
                if (!expected || (size_t(n) != expected && size_t(n) != padded(expected)))
                    continue;
                if (tcp == CURL_SOCKET_BAD) {
                    if (!allocate(packet.data(), size_t(n)))
                        continue;
                    peer = addr;
                    auto handshake = curl_easy_perform(c);
                    check(handshake == CURLE_OK);
                    check(curl_easy_getinfo(c, CURLINFO_ACTIVESOCKET, &tcp) == CURLE_OK &&
                          tcp != CURL_SOCKET_BAD);
                }
                size = padded(expected);
                std::fill(packet.begin() + expected, packet.begin() + size, 0);
                off = 0;
            }
            size_t sent = 0;
            auto rc = curl_easy_send(c, packet.data() + off, size - off, &sent);
            if (rc == CURLE_AGAIN) {
                PollFd out{tcp, POLLOUT, 0};
                pollFds(&out, 1, 20);
                continue;
            }
            check(rc == CURLE_OK && sent);
            off += sent;
            deadline = Clock::now() + 120s;
        }
    }

  public:
    Relay(const Relay &) = delete;
    explicit Relay(std::string_view url, const std::string &certificate = {},
                   ad::proxy::WireProxy wireProxy = {})
        : upstream(origin(url)), proxy(std::move(wireProxy)) {
#ifdef AD_TEST_ORIGIN
        ca = certificate;
#else
        check(certificate.empty());
#endif
        check(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK);
        try {
            udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            check(udp != CURL_SOCKET_BAD);
            sockaddr_in local{};
            local.sin_family = AF_INET;
            local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            socklen_t len = sizeof(local);
            check(bind(udp, reinterpret_cast<sockaddr *>(&local), len) == 0);
            check(getsockname(udp, reinterpret_cast<sockaddr *>(&local), &len) == 0);
            nonblocking(udp);
            port = ntohs(local.sin_port);
            thread = std::thread([this] {
                try {
                    run();
                } catch (...) { /* No plaintext fallback. ICE will time out. */
                }
            });
        } catch (...) {
            if (udp != CURL_SOCKET_BAD)
                closeFd(udp);
            curl_global_cleanup();
            throw;
        }
    }
    ~Relay() {
        done = true;
        if (thread.joinable())
            thread.join();
        closeFd(udp);
        curl_global_cleanup();
    }
    unsigned localPort() const { return port; }
    std::string url() const { return "turn:127.0.0.1:" + std::to_string(port) + "?transport=udp"; }
};
} // namespace ad::turn
