#pragma once
#include <atomic>
#include "renewal.hpp"
#include "window_requests.hpp"
#include <chrono>
#include <functional>
#include <string>
#ifdef __APPLE__
#include "key_access.hpp"
#endif
namespace ad {
namespace login {
enum class Status { off, on, needsApproval, notInstalled, conflict, unavailable };
enum class Request { idle, refresh, enable, disable, approval, processing };
} // namespace login
enum class ServiceStatus { off, running, stopped, outdated, unavailable };
enum class ServiceRequest { idle, refresh, install, uninstall, update };
enum class Phase {
    starting,
    signIn,
    registering,
    verify,
    authenticating,
    online,
    retrying,
    denied,
    unavailable,
    stopped,
#ifdef __APPLE__
    keychain
#endif
};
struct State {
    std::atomic<Phase> phase{Phase::starting};
    std::atomic<RenewalCommit> renewal{RenewalCommit::clean};
    std::atomic<bool> quit{false}, logout{false};
    WindowRequests windowRequests;
    bool frontend = false, interactive = false, desktop = false, canHost = false;
    std::atomic_bool sharing{false}, controlling{false}, stopSharing{false};
    std::atomic<unsigned> pongs{0}, sharingEpoch{0};
#ifdef __APPLE__
    KeyGate keyGate;
#endif
    bool loginLaunch = false;
    bool serviceMode = false;
    std::atomic<uint32_t> uiSessionId{0xFFFFFFFFu};
    std::atomic<ServiceStatus> serviceStatus{ServiceStatus::unavailable};
    std::atomic<ServiceRequest> serviceRequest{ServiceRequest::idle};
    std::atomic_bool serviceHandoffRequested{false};
    std::atomic_bool servicePauseSignaling{false};
    std::atomic<int> serviceExportState{0}; // 0=idle, 1=requested, 2=exported, 3=none/failed
    std::atomic<login::Status> loginStatus{login::Status::unavailable};
    std::atomic<login::Request> loginRequest{login::Request::idle};
    std::atomic_bool upgradeAllowed{false};
    std::atomic_bool proxyReload{false};
};
#if defined(_WIN32) && !defined(AD_TEST_ORIGIN)
bool registeredLoginLaunch();
#endif
int tray(State &state, std::function<void()> work);
} // namespace ad
