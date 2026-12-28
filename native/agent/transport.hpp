#pragma once
#include "signal.hpp"
#include "proxy.hpp"
#include <chrono>
#include <curl/curl.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <stdexcept>

namespace ad {
using Clock = std::chrono::steady_clock;
struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct Denied : Failure {
    using Failure::Failure;
};
struct ProxyFailure : Failure {
    std::string reason;
    ProxyFailure(std::string reasonCode, const std::string &msg)
        : Failure(msg), reason(std::move(reasonCode)) {}
};
struct Endpoint {
    std::string origin, ca;
    std::shared_ptr<proxy::Runtime> proxy;
};
using Handle = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;
void revokeDevice(const Endpoint &, const std::string &bearer, const std::string &id);
std::string rotateConnectCode(const Endpoint &, const std::string &bearer, const std::string &id);
std::string setAllowCodeConnect(const Endpoint &, const std::string &bearer, const std::string &id, bool allow);
std::string getDevices(const Endpoint &, const std::string &bearer);
std::string post(const Endpoint &, const char *path, const std::string &body, const std::string &bearer = {});
class Socket {
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers{nullptr, curl_slist_free_all};
    Handle curl;
    curl_socket_t fd = CURL_SOCKET_BAD;
    std::string pending;
    bool wait(bool writing, Clock::time_point until);

  public:
    explicit Socket(const Endpoint &);
    void send(std::string_view message);
    std::optional<std::string> receive(Clock::time_point until);
};
} // namespace ad
