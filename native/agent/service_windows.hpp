#pragma once
#include "platform.hpp"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace ad::service {

inline constexpr wchar_t serviceName[] = L"AnkiDeskService";
inline constexpr wchar_t serviceDisplayName[] = L"AnkiDesk Unattended Access Service";
inline constexpr wchar_t servicePipeName[] = L"\\\\.\\pipe\\AnkiDesk.Service.UI.v1";

inline const char *statusLabel(ServiceStatus status) {
    switch (status) {
    case ServiceStatus::off:
        return "off";
    case ServiceStatus::running:
        return "running";
    case ServiceStatus::stopped:
        return "stopped";
    case ServiceStatus::outdated:
        return "outdated";
    default:
        return "unavailable";
    }
}

#ifdef _WIN32
std::filesystem::path serviceInstallDirectory();
std::filesystem::path serviceProfileDirectory();
ServiceStatus queryStatus(const std::filesystem::path &userBinDir);
bool isServicePipeAvailable();
bool launchElevated(const std::filesystem::path &exe, const std::wstring &args, unsigned long &exitCode);
bool launchInteractiveClient(const std::filesystem::path &exe);
int installService(const std::filesystem::path &sourceDir, const std::filesystem::path &migrateFile);
int uninstallService(bool purgeData);
int runWindowsService(State &state, std::function<void()> work);
int runServiceClient(const std::filesystem::path &bin, bool loginLaunch);

struct ElevateCommand {
    std::string action;
    std::string sourceDir;
};

class ServiceUiServer {
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    explicit ServiceUiServer(State &state);
    ~ServiceUiServer();
    ServiceUiServer(const ServiceUiServer &) = delete;
    bool clientConnected() const;
    bool uiAttached() const;
    bool takeAttachRequest();
    bool takeDetachRequest();
    bool writable() const;
    void send(std::string line);
    std::string poll();
    void flush();
    void pushStatus(Phase phase, bool sharing, bool controlling);
    void sendElevate(const std::string &action, const std::string &sourceDir = {});
    void resetUi();
    void wait(int timeoutMs);
};
#endif

} // namespace ad::service
