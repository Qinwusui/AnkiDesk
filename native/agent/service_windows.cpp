#ifdef _WIN32
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "service_windows.hpp"
#include "child.hpp"
#include "../ui/menu_windows.hpp"
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winsvc.h>
#include <nlohmann/json.hpp>
#include <sodium.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace ad::service {
namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

constexpr auto serviceTrayClass = L"AnkiDesk.Tray";
constexpr UINT trayCallback = WM_APP + 17;
constexpr UINT trayReopen = WM_APP + 18;
constexpr UINT menuOpen = 102;
constexpr UINT menuStopSharing = 104;
constexpr UINT menuCloseTray = 106;
constexpr size_t maxPipeLine = 131072;

struct HandleGuard {
    HANDLE h = nullptr;
    HandleGuard() = default;
    explicit HandleGuard(HANDLE v) : h(v) {}
    HandleGuard(const HandleGuard &) = delete;
    HandleGuard &operator=(const HandleGuard &) = delete;
    HandleGuard(HandleGuard &&o) noexcept : h(o.h) { o.h = nullptr; }
    HandleGuard &operator=(HandleGuard &&o) noexcept {
        if (this != &o) {
            reset();
            h = o.h;
            o.h = nullptr;
        }
        return *this;
    }
    ~HandleGuard() { reset(); }
    void reset(HANDLE v = nullptr) noexcept {
        if (h && h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
        h = v;
    }
    bool valid() const noexcept { return h && h != INVALID_HANDLE_VALUE; }
};

struct ScmGuard {
    SC_HANDLE h = nullptr;
    ScmGuard() = default;
    explicit ScmGuard(SC_HANDLE v) : h(v) {}
    ScmGuard(const ScmGuard &) = delete;
    ~ScmGuard() {
        if (h)
            CloseServiceHandle(h);
    }
    explicit operator bool() const noexcept { return h != nullptr; }
};

struct SecurityDesc {
    SECURITY_ATTRIBUTES sa{};
    PSECURITY_DESCRIPTOR sd = nullptr;
    explicit SecurityDesc(const wchar_t *sddl) {
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = FALSE;
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, nullptr))
            sa.lpSecurityDescriptor = sd;
    }
    SecurityDesc(const SecurityDesc &) = delete;
    ~SecurityDesc() {
        if (sd)
            LocalFree(sd);
    }
    SECURITY_ATTRIBUTES *get() noexcept { return sd ? &sa : nullptr; }
};

void applyDacl(const fs::path &path, const wchar_t *sddl) noexcept {
    SecurityDesc sec(sddl);
    if (!sec.sd)
        return;
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = nullptr;
    if (GetSecurityDescriptorDacl(sec.sd, &present, &dacl, &defaulted) && present) {
        SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT,
                              DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr,
                              nullptr, dacl, nullptr);
    }
}

void applyTreeDacl(const fs::path &root, const wchar_t *sddl) noexcept {
    applyDacl(root, sddl);
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec)
            break;
        if (!it->is_symlink(ec))
            applyDacl(it->path(), sddl);
    }
}

bool isElevated() noexcept {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw))
        return false;
    HandleGuard tok(raw);
    TOKEN_ELEVATION elev{};
    DWORD len = 0;
    return GetTokenInformation(tok.h, TokenElevation, &elev, sizeof(elev), &len) && elev.TokenIsElevated != 0;
}

fs::path knownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &raw)) || !raw)
        return {};
    fs::path p(raw);
    CoTaskMemFree(raw);
    return p;
}

std::wstring wideFromUtf8(const std::string &s) {
    if (s.empty() || s.find('\0') != s.npos)
        return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring out(size_t(n), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), out.data(), n) != n)
        return {};
    return out;
}

bool filesEqual(const fs::path &a, const fs::path &b) noexcept {
    std::error_code ec;
    auto sa = fs::file_size(a, ec);
    if (ec || sa == 0 || sa > 4 * 1024 * 1024)
        return false;
    auto sb = fs::file_size(b, ec);
    if (ec || sb != sa)
        return false;
    std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
    if (!fa || !fb)
        return false;
    std::vector<char> ba(static_cast<size_t>(sa)), bb(static_cast<size_t>(sb));
    return bool(fa.read(ba.data(), ba.size())) && bool(fb.read(bb.data(), bb.size())) && ba == bb;
}

bool isRegularNonReparse(const fs::path &p) noexcept {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

bool isDirNonReparse(const fs::path &p) noexcept {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) &&
           !(a & FILE_ATTRIBUTE_REPARSE_POINT);
}

bool validateSourceDir(const fs::path &src) noexcept {
    if (!isDirNonReparse(src))
        return false;
    const wchar_t *required[] = {
        L"AnkiDesk.exe",
        L"qt\\AnkiDeskQt.exe",
        L"transfer\\AnkiDeskHost.exe",
        L"transfer\\AnkiDeskViewer.exe",
        L"transfer\\AnkiDeskTransfer.exe",
        L"transfer\\datachannel.dll",
    };
    for (auto *rel : required)
        if (!isRegularNonReparse(src / rel))
            return false;
    return true;
}

bool copyDirectorySafe(const fs::path &src, const fs::path &dst) noexcept {
    std::error_code ec;
    if (!fs::create_directories(dst, ec) && !isDirNonReparse(dst))
        return false;
    for (const auto &entry : fs::directory_iterator(src, fs::directory_options::skip_permission_denied, ec)) {
        if (ec)
            return false;
        const auto name = entry.path().filename();
        if (name == L".installer-test" || name == L"device.sealed" || name == L"device.lock" ||
            name == L"render.log" || name == L"host.log" || name == L"viewer.log" ||
            name == L"transfer.log" || name == L"proxy.json")
            continue;
        DWORD attr = GetFileAttributesW(entry.path().c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT))
            return false;
        auto target = dst / name;
        if (attr & FILE_ATTRIBUTE_DIRECTORY) {
            if (!copyDirectorySafe(entry.path(), target))
                return false;
        } else {
            if (!CopyFileW(entry.path().c_str(), target.c_str(), FALSE))
                return false;
        }
    }
    return true;
}

void removeDirectorySafe(const fs::path &dir) noexcept {
    std::error_code ec;
    if (!fs::exists(dir, ec))
        return;
    fs::remove_all(dir, ec);
}

void enableSoftwareSasPolicy() noexcept {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                        0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    DWORD value = 0, type = 0, size = sizeof(value);
    LONG r = RegQueryValueExW(key, L"SoftwareSASGeneration", nullptr, &type, reinterpret_cast<BYTE *>(&value),
                              &size);
    DWORD next = 1;
    if (r == ERROR_SUCCESS && type == REG_DWORD) {
        if (value == 1 || value == 3) {
            RegCloseKey(key);
            return;
        }
        next = (value == 2) ? 3u : 1u;
    }
    RegSetValueExW(key, L"SoftwareSASGeneration", 0, REG_DWORD, reinterpret_cast<const BYTE *>(&next),
                   sizeof(next));
    RegCloseKey(key);
}

bool waitServiceState(SC_HANDLE svc, DWORD wanted, DWORD timeoutMs) noexcept {
    const ULONGLONG until = GetTickCount64() + timeoutMs;
    SERVICE_STATUS_PROCESS ssp{};
    DWORD needed = 0;
    while (GetTickCount64() < until) {
        if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE *>(&ssp), sizeof(ssp),
                                  &needed))
            return false;
        if (ssp.dwCurrentState == wanted)
            return true;
        if (wanted == SERVICE_RUNNING && ssp.dwCurrentState == SERVICE_STOPPED)
            return false;
        Sleep(150);
    }
    return false;
}

bool stopServiceIfRunning(SC_HANDLE svc) noexcept {
    SERVICE_STATUS_PROCESS ssp{};
    DWORD needed = 0;
    if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE *>(&ssp), sizeof(ssp),
                              &needed))
        return false;
    if (ssp.dwCurrentState == SERVICE_STOPPED)
        return true;
    SERVICE_STATUS status{};
    ControlService(svc, SERVICE_CONTROL_STOP, &status);
    return waitServiceState(svc, SERVICE_STOPPED, 15000);
}

const char *phaseString(Phase p) noexcept {
    switch (p) {
    case Phase::signIn:
        return "login";
    case Phase::verify:
        return "verify";
    case Phase::denied:
        return "denied";
    case Phase::unavailable:
        return "unavailable";
    case Phase::online:
        return "online";
    case Phase::retrying:
        return "retrying";
    default:
        return "starting";
    }
}

struct ServiceContext {
    State *state = nullptr;
    std::function<void()> work;
    SERVICE_STATUS_HANDLE statusHandle = nullptr;
    SERVICE_STATUS status{};
    std::mutex mutex;
};

ServiceContext gService;

void reportServiceStatus(DWORD currentState, DWORD exitCode = NO_ERROR, DWORD waitHint = 0) noexcept {
    std::lock_guard lock(gService.mutex);
    gService.status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    gService.status.dwCurrentState = currentState;
    gService.status.dwControlsAccepted =
        (currentState == SERVICE_RUNNING)
            ? (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE)
            : 0;
    gService.status.dwWin32ExitCode = exitCode;
    gService.status.dwWaitHint = waitHint;
    if (currentState == SERVICE_START_PENDING || currentState == SERVICE_STOP_PENDING)
        gService.status.dwCheckPoint++;
    else
        gService.status.dwCheckPoint = 0;
    if (gService.statusHandle)
        SetServiceStatus(gService.statusHandle, &gService.status);
}

DWORD WINAPI serviceControlHandler(DWORD control, DWORD, LPVOID, LPVOID) noexcept {
    switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        reportServiceStatus(SERVICE_STOP_PENDING, NO_ERROR, 10000);
        if (gService.state)
            gService.state->quit = true;
        return NO_ERROR;
    case SERVICE_CONTROL_SESSIONCHANGE:
        return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
        return NO_ERROR;
    default:
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

void WINAPI serviceMain(DWORD, LPWSTR *) noexcept {
    gService.statusHandle =
        RegisterServiceCtrlHandlerExW(serviceName, serviceControlHandler, nullptr);
    if (!gService.statusHandle)
        return;
    reportServiceStatus(SERVICE_START_PENDING, NO_ERROR, 10000);
    std::thread worker([&] {
        if (gService.work)
            gService.work();
    });
    reportServiceStatus(SERVICE_RUNNING);
    worker.join();
    if (gService.state)
        gService.state->quit = true;
    reportServiceStatus(SERVICE_STOPPED);
}

} // namespace

fs::path serviceInstallDirectory() {
    auto pf = knownFolder(FOLDERID_ProgramFiles);
    if (pf.empty())
        return {};
    return pf / L"AnkiDesk";
}

fs::path serviceProfileDirectory() {
    auto pd = knownFolder(FOLDERID_ProgramData);
    if (pd.empty())
        return {};
#if defined(AD_SIGNED_UPGRADE) && !defined(AD_TEST_ORIGIN)
    return pd / L"io.github.ankidesk.desktop.signed";
#else
    return pd / L"io.github.ankidesk.desktop";
#endif
}

ServiceStatus queryStatus(const fs::path &userBinDir) {
    ScmGuard scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!scm)
        return ServiceStatus::unavailable;
    ScmGuard svc(OpenServiceW(scm.h, serviceName, SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG));
    if (!svc) {
        if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST)
            return ServiceStatus::off;
        return ServiceStatus::unavailable;
    }
    SERVICE_STATUS_PROCESS ssp{};
    DWORD needed = 0;
    if (!QueryServiceStatusEx(svc.h, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE *>(&ssp), sizeof(ssp),
                              &needed))
        return ServiceStatus::unavailable;
    if (ssp.dwCurrentState != SERVICE_RUNNING && ssp.dwCurrentState != SERVICE_START_PENDING)
        return ServiceStatus::stopped;
    const auto userManifest = userBinDir / L"manifest.json";
    const auto svcManifest = serviceInstallDirectory() / L"manifest.json";
    if (isRegularNonReparse(userManifest) && isRegularNonReparse(svcManifest) &&
        !filesEqual(userManifest, svcManifest))
        return ServiceStatus::outdated;
    return ServiceStatus::running;
}

bool isServicePipeAvailable() {
    if (WaitNamedPipeW(servicePipeName, 120))
        return true;
    const DWORD err = GetLastError();
    if (err == ERROR_PIPE_BUSY)
        return true;
    // Also detect a running service whose pipe is transiently re-arming.
    ScmGuard scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!scm)
        return false;
    ScmGuard svc(OpenServiceW(scm.h, serviceName, SERVICE_QUERY_STATUS));
    if (!svc)
        return false;
    SERVICE_STATUS_PROCESS ssp{};
    DWORD needed = 0;
    return QueryServiceStatusEx(svc.h, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE *>(&ssp), sizeof(ssp),
                                &needed) &&
           (ssp.dwCurrentState == SERVICE_RUNNING || ssp.dwCurrentState == SERVICE_START_PENDING);
}

bool launchElevated(const fs::path &exe, const std::wstring &args, unsigned long &exitCode) {
    exitCode = 1;
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess)
        return false;
    HandleGuard proc(sei.hProcess);
    WaitForSingleObject(proc.h, 90000);
    DWORD code = 1;
    if (!GetExitCodeProcess(proc.h, &code))
        return false;
    exitCode = code;
    return code == 0;
}

bool launchInteractiveClient(const fs::path &exe) {
    std::wstring cmd = L"\"" + exe.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        exe.parent_path().c_str(), &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

int installService(const fs::path &sourceDir, const fs::path &migrateFile) {
    if (!isElevated())
        return 5;
    if (!validateSourceDir(sourceDir))
        return 2;
    const auto installDir = serviceInstallDirectory();
    const auto profileDir = serviceProfileDirectory();
    if (installDir.empty() || profileDir.empty())
        return 3;

    // Stop existing service before replacing binaries.
    ScmGuard scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE | SC_MANAGER_CONNECT));
    if (!scm)
        return 4;
    {
        ScmGuard existing(OpenServiceW(scm.h, serviceName,
                                       SERVICE_QUERY_STATUS | SERVICE_STOP | SERVICE_CHANGE_CONFIG));
        if (existing) {
            if (!stopServiceIfRunning(existing.h))
                return ERROR_SERVICE_REQUEST_TIMEOUT;
        } else if (const DWORD error = GetLastError(); error != ERROR_SERVICE_DOES_NOT_EXIST) {
            return int(error);
        }
    }

    std::error_code ec;
    const bool sameDir = fs::exists(installDir, ec) && fs::equivalent(sourceDir, installDir, ec);
    if (!sameDir) {
        const auto stageDir = installDir.parent_path() / L"AnkiDesk.installing";
        const auto backupDir = installDir.parent_path() / L"AnkiDesk.old";
        removeDirectorySafe(stageDir);
        removeDirectorySafe(backupDir);
        if (!copyDirectorySafe(sourceDir, stageDir)) {
            removeDirectorySafe(stageDir);
            return 6;
        }
        applyTreeDacl(stageDir, L"D:P(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)(A;OICI;GRGX;;;BU)");
        bool hadOld = fs::exists(installDir, ec);
        if (hadOld && !MoveFileExW(installDir.c_str(), backupDir.c_str(), MOVEFILE_WRITE_THROUGH)) {
            removeDirectorySafe(stageDir);
            return 7;
        }
        if (!MoveFileExW(stageDir.c_str(), installDir.c_str(), MOVEFILE_WRITE_THROUGH)) {
            if (hadOld)
                MoveFileExW(backupDir.c_str(), installDir.c_str(), MOVEFILE_WRITE_THROUGH);
            removeDirectorySafe(stageDir);
            return 8;
        }
        removeDirectorySafe(backupDir);
    }

    for (auto sub : {profileDir, profileDir / L"home", profileDir / L"tmp"}) {
        fs::create_directories(sub, ec);
        if (!isDirNonReparse(sub))
            return 9;
        applyDacl(sub, L"D:P(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)");
    }

    if (!migrateFile.empty() && isRegularNonReparse(migrateFile)) {
        const auto dest = profileDir / L"migrate.handoff";
        if (CopyFileW(migrateFile.c_str(), dest.c_str(), FALSE)) {
            applyDacl(dest, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
            DeleteFileW(migrateFile.c_str());
        }
    }

    enableSoftwareSasPolicy();

    const std::wstring binaryPath = L"\"" + (installDir / L"AnkiDesk.exe").wstring() + L"\" --service";
    ScmGuard svc(OpenServiceW(scm.h, serviceName, SERVICE_ALL_ACCESS));
    if (!svc) {
        svc.h = CreateServiceW(scm.h, serviceName, serviceDisplayName, SERVICE_ALL_ACCESS,
                               SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                               binaryPath.c_str(), nullptr, nullptr, nullptr, L"LocalSystem", nullptr);
        if (!svc)
            return 10;
    } else {
        if (!ChangeServiceConfigW(svc.h, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                                  binaryPath.c_str(), nullptr, nullptr, nullptr, L"LocalSystem", nullptr,
                                  serviceDisplayName))
            return 11;
    }

    SERVICE_DESCRIPTIONW desc{};
    desc.lpDescription = const_cast<LPWSTR>(
        L"AnkiDesk unattended remote access service (Console session, Lock Screen and UAC support).");
    ChangeServiceConfig2W(svc.h, SERVICE_CONFIG_DESCRIPTION, &desc);

    SC_ACTION actions[3] = {
        {SC_ACTION_RESTART, 3000},
        {SC_ACTION_RESTART, 5000},
        {SC_ACTION_RESTART, 10000},
    };
    SERVICE_FAILURE_ACTIONSW fa{};
    fa.dwResetPeriod = 86400;
    fa.cActions = 3;
    fa.lpsaActions = actions;
    ChangeServiceConfig2W(svc.h, SERVICE_CONFIG_FAILURE_ACTIONS, &fa);

    if (!StartServiceW(svc.h, 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
        return 12;
    if (!waitServiceState(svc.h, SERVICE_RUNNING, 15000))
        return 13;
    return 0;
}

int uninstallService(bool purgeData) {
    if (!isElevated())
        return 5;
    ScmGuard scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!scm)
        return int(GetLastError());
    {
        ScmGuard svc(OpenServiceW(scm.h, serviceName, SERVICE_QUERY_STATUS | SERVICE_STOP | DELETE));
        if (svc) {
            if (!stopServiceIfRunning(svc.h))
                return ERROR_SERVICE_REQUEST_TIMEOUT;
            if (!DeleteService(svc.h))
                return int(GetLastError());
        } else if (const DWORD error = GetLastError(); error != ERROR_SERVICE_DOES_NOT_EXIST) {
            return int(error);
        }
    }
    // DeleteService only marks the entry. An open handle can keep it alive.
    // Never delete binaries while the registration can still be queried.
    const ULONGLONG until = GetTickCount64() + 5000;
    for (;;) {
        {
            ScmGuard pending(OpenServiceW(scm.h, serviceName, SERVICE_QUERY_STATUS));
            if (!pending) {
                const DWORD error = GetLastError();
                if (error == ERROR_SERVICE_DOES_NOT_EXIST)
                    break;
                if (error != ERROR_SERVICE_MARKED_FOR_DELETE)
                    return int(error);
            }
        }
        if (GetTickCount64() >= until)
            return ERROR_SERVICE_MARKED_FOR_DELETE;
        Sleep(100);
    }
    auto removeTree = [](const fs::path &dir) -> int {
        if (dir.empty())
            return ERROR_PATH_NOT_FOUND;
        std::error_code ec;
        if (!fs::exists(dir, ec))
            return ec.value();
        if (!isDirNonReparse(dir))
            return ERROR_ACCESS_DENIED;
        fs::remove_all(dir, ec);
        return ec.value();
    };
    if (int error = removeTree(serviceInstallDirectory()))
        return error;
    if (purgeData)
        return removeTree(serviceProfileDirectory());
    return 0;
}

int runWindowsService(State &state, std::function<void()> work) {
    gService.state = &state;
    gService.work = std::move(work);
    SERVICE_TABLE_ENTRYW table[] = {
        {const_cast<LPWSTR>(serviceName), serviceMain},
        {nullptr, nullptr},
    };
    if (!StartServiceCtrlDispatcherW(table))
        return int(GetLastError());
    return 0;
}

struct ServiceUiServer::Impl {
    State &state;
    HandleGuard pipe, connectEvent, writeEvent;
    OVERLAPPED connectOv{}, writeOv{};
    bool pendingConnect = false, connected = false, pendingWrite = false;
    bool attached = false, attachReq = false, detachReq = false;
    std::string input, outgoing;
    std::deque<std::string> controlOut;
    std::string lastStatusJson;

    explicit Impl(State &s) : state(s) {
        connectEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        writeEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        createPipe();
    }

    ~Impl() { closeClient(); }

    void createPipe() {
        SecurityDesc sec(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)(A;;GRGW;;;S-1-5-14)");
        pipe.reset(CreateNamedPipeW(
            servicePipeName, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
            DWORD(maxPipeLine), DWORD(maxPipeLine), 0, sec.get()));
        connected = false;
        pendingConnect = false;
        pendingWrite = false;
        attached = false;
        input.clear();
        outgoing.clear();
        controlOut.clear();
        lastStatusJson.clear();
        state.uiSessionId = 0xFFFFFFFFu;
        if (!pipe.valid())
            return;
        ResetEvent(connectEvent.h);
        connectOv = {};
        connectOv.hEvent = connectEvent.h;
        if (ConnectNamedPipe(pipe.h, &connectOv)) {
            onClientConnected();
        } else {
            DWORD err = GetLastError();
            if (err == ERROR_PIPE_CONNECTED)
                onClientConnected();
            else if (err == ERROR_IO_PENDING)
                pendingConnect = true;
        }
    }

    void onClientConnected() {
        connected = true;
        pendingConnect = false;
        ULONG pid = 0;
        DWORD sid = 0xFFFFFFFFu;
        if (GetNamedPipeClientProcessId(pipe.h, &pid) && ProcessIdToSessionId(pid, &sid))
            state.uiSessionId = sid;
        lastStatusJson.clear();
    }

    void closeClient() {
        if (pendingConnect && pipe.valid())
            CancelIoEx(pipe.h, &connectOv);
        if (pendingWrite && pipe.valid())
            CancelIoEx(pipe.h, &writeOv);
        if (connected && pipe.valid())
            DisconnectNamedPipe(pipe.h);
        connected = false;
        pendingConnect = false;
        pendingWrite = false;
        if (attached)
            detachReq = true;
        attached = false;
        sodium_memzero(input.data(), input.size());
        input.clear();
        sodium_memzero(outgoing.data(), outgoing.size());
        outgoing.clear();
        controlOut.clear();
        state.uiSessionId = 0xFFFFFFFFu;
    }

    void reconnect() {
        closeClient();
        pipe.reset();
        createPipe();
    }

    void serviceConnect() {
        if (!pipe.valid()) {
            createPipe();
            return;
        }
        if (pendingConnect && WaitForSingleObject(connectEvent.h, 0) == WAIT_OBJECT_0) {
            DWORD unused = 0;
            if (GetOverlappedResult(pipe.h, &connectOv, &unused, FALSE))
                onClientConnected();
            else
                reconnect();
        }
    }

    void queueRaw(std::string line) {
        if (!connected)
            return;
        if (line.empty() || line.back() != '\n')
            line.push_back('\n');
        controlOut.push_back(std::move(line));
        flush();
    }

    void flush() {
        if (!connected || !pipe.valid())
            return;
        if (pendingWrite) {
            DWORD written = 0;
            if (GetOverlappedResult(pipe.h, &writeOv, &written, FALSE)) {
                pendingWrite = false;
                sodium_memzero(outgoing.data(), std::min<size_t>(written, outgoing.size()));
                outgoing.erase(0, std::min<size_t>(written, outgoing.size()));
            } else if (GetLastError() != ERROR_IO_INCOMPLETE) {
                reconnect();
                return;
            } else {
                return;
            }
        }
        if (outgoing.empty() && !controlOut.empty()) {
            outgoing = std::move(controlOut.front());
            controlOut.pop_front();
        }
        if (outgoing.empty())
            return;
        ResetEvent(writeEvent.h);
        writeOv = {};
        writeOv.hEvent = writeEvent.h;
        DWORD written = 0;
        if (WriteFile(pipe.h, outgoing.data(), DWORD(outgoing.size()), &written, &writeOv)) {
            sodium_memzero(outgoing.data(), std::min<size_t>(written, outgoing.size()));
            outgoing.erase(0, std::min<size_t>(written, outgoing.size()));
        } else {
            DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                pendingWrite = true;
            } else {
                reconnect();
            }
        }
    }

    std::string poll() {
        serviceConnect();
        if (!connected)
            return {};
        flush();
        if (!connected)
            return {};
        for (;;) {
            auto nl = input.find('\n');
            if (nl != std::string::npos) {
                std::string line = input.substr(0, nl);
                sodium_memzero(input.data(), nl);
                input.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                if (line.empty())
                    continue;
                auto obj = Json::parse(line, nullptr, false);
                if (obj.is_object() && obj.value("v", 0) == 1) {
                    const auto op = obj.value("op", "");
                    if (op == "ui-attach") {
                        attached = true;
                        attachReq = true;
                        continue;
                    }
                    if (op == "ui-detach") {
                        if (attached)
                            detachReq = true;
                        attached = false;
                        continue;
                    }
                    if (op == "stop-sharing") {
                        state.stopSharing = true;
                        continue;
                    }
                }
                return line;
            }
            DWORD avail = 0;
            if (!PeekNamedPipe(pipe.h, nullptr, 0, nullptr, &avail, nullptr)) {
                reconnect();
                return {};
            }
            if (!avail)
                return {};
            char buf[8192];
            DWORD read = 0;
            if (!ReadFile(pipe.h, buf, std::min<DWORD>(sizeof(buf), avail), &read, nullptr)) {
                DWORD err = GetLastError();
                if (err != ERROR_IO_PENDING && err != ERROR_MORE_DATA)
                    reconnect();
                return {};
            }
            if (input.size() + read > maxPipeLine + 8192) {
                sodium_memzero(buf, read);
                reconnect();
                return {};
            }
            input.append(buf, read);
            sodium_memzero(buf, read);
        }
    }
};

ServiceUiServer::ServiceUiServer(State &state) : impl(std::make_unique<Impl>(state)) {}
ServiceUiServer::~ServiceUiServer() = default;
bool ServiceUiServer::clientConnected() const { return impl->connected; }
bool ServiceUiServer::uiAttached() const { return impl->connected && impl->attached; }
bool ServiceUiServer::takeAttachRequest() { return std::exchange(impl->attachReq, false); }
bool ServiceUiServer::takeDetachRequest() { return std::exchange(impl->detachReq, false); }
bool ServiceUiServer::writable() const { return impl->connected && impl->outgoing.empty() && impl->controlOut.empty(); }
void ServiceUiServer::send(std::string line) {
    if (!impl->connected || !impl->attached)
        return;
    impl->queueRaw(std::move(line));
}
std::string ServiceUiServer::poll() { return impl->poll(); }
void ServiceUiServer::flush() { impl->flush(); }
void ServiceUiServer::pushStatus(Phase phase, bool sharing, bool controlling) {
    if (!impl->connected)
        return;
    std::string payload = Json{{"v", 1},
                               {"op", "service-status"},
                               {"phase", phaseString(phase)},
                               {"sharing", sharing},
                               {"controlling", controlling}}
                              .dump();
    if (payload == impl->lastStatusJson)
        return;
    impl->lastStatusJson = payload;
    impl->queueRaw(std::move(payload));
}
void ServiceUiServer::sendElevate(const std::string &action, const std::string &sourceDir) {
    if (!impl->connected)
        return;
    Json payload{{"v", 1}, {"op", "elevate-service"}, {"action", action}};
    if (!sourceDir.empty())
        payload["sourceDir"] = sourceDir;
    impl->queueRaw(payload.dump());
}
void ServiceUiServer::resetUi() {
    impl->attached = false;
    impl->attachReq = false;
    impl->detachReq = false;
}
void ServiceUiServer::wait(int timeoutMs) {
    if (impl->connected)
        Sleep(DWORD(std::clamp(timeoutMs, 1, 100)));
    else if (impl->connectEvent.valid())
        WaitForSingleObject(impl->connectEvent.h, DWORD(std::clamp(timeoutMs, 10, 200)));
    else
        Sleep(50);
}

namespace {

struct ClientState {
    std::atomic_bool quit{false};
    std::atomic_bool connected{false};
    std::atomic_bool openUi{false};
    std::atomic_bool stopSharing{false};
    std::atomic_bool sharing{false};
    std::atomic_bool controlling{false};
    std::mutex statusMutex;
    std::string phase = "starting";
    HWND trayHwnd = nullptr;
};

LRESULT CALLBACK clientTrayProc(HWND window, UINT msg, WPARAM w, LPARAM l) {
    auto *cs = reinterpret_cast<ClientState *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!cs)
        return DefWindowProcW(window, msg, w, l);
    if (msg == trayReopen) {
        cs->openUi = true;
        return 0;
    }
    if (msg == WM_CLOSE) {
        cs->quit = true;
        PostQuitMessage(0);
        return 0;
    }
    if (msg == trayCallback && l == WM_LBUTTONUP) {
        cs->openUi = true;
        return 0;
    }
    if (msg == trayCallback && l == WM_RBUTTONUP) {
        POINT p{};
        GetCursorPos(&p);
        HMENU menu = CreatePopupMenu();
        std::wstring tip;
        if (!cs->connected)
            tip = L"AnkiDesk · 正在连接系统服务…";
        else if (cs->controlling)
            tip = L"AnkiDesk · 无人值守服务 · 远程控制中";
        else if (cs->sharing)
            tip = L"AnkiDesk · 无人值守服务 · 正在共享";
        else {
            std::string ph;
            {
                std::lock_guard lock(cs->statusMutex);
                ph = cs->phase;
            }
            if (ph == "login" || ph == "verify" || ph == "denied")
                tip = L"AnkiDesk · 无人值守服务 · 等待登录";
            else if (ph == "retrying")
                tip = L"AnkiDesk · 无人值守服务 · 重连中";
            else
                tip = L"AnkiDesk · 无人值守服务运行中";
        }
        AppendMenuW(menu, MF_STRING | MF_DISABLED, 0, tip.c_str());
        if (cs->sharing)
            AppendMenuW(menu, MF_STRING, menuStopSharing, L"立即停止共享");
        AppendMenuW(menu, MF_STRING, menuOpen, L"打开 AnkiDesk");
        AppendMenuW(menu, MF_STRING, menuCloseTray, L"关闭托盘界面（后台服务继续运行）");
        SetForegroundWindow(window);
        auto choice = ad::fluent::Menu::tray(window, menu, p);
        if (choice == menuStopSharing)
            cs->stopSharing = true;
        else if (choice == menuOpen)
            cs->openUi = true;
        else if (choice == menuCloseTray) {
            cs->quit = true;
            PostQuitMessage(0);
        }
        DestroyMenu(menu);
        return 0;
    }
    if (msg == WM_TIMER && cs->quit) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, msg, w, l);
}

bool writeAllPipe(HANDLE pipe, const std::string &data) noexcept {
    size_t offset = 0;
    while (offset < data.size()) {
        DWORD written = 0;
        if (!WriteFile(pipe, data.data() + offset, DWORD(data.size() - offset), &written, nullptr) ||
            !written)
            return false;
        offset += written;
    }
    return true;
}

} // namespace

int runServiceClient(const fs::path &bin, bool loginLaunch) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = clientTrayProc;
    wc.lpszClassName = serviceTrayClass;
    if (auto other = FindWindowW(serviceTrayClass, L"AnkiDesk")) {
        DWORD pid = 0;
        GetWindowThreadProcessId(other, &pid);
        HandleGuard proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        if (proc.valid()) {
            std::array<wchar_t, 32768> path{}, self{};
            DWORD len = DWORD(path.size());
            bool same = QueryFullProcessImageNameW(proc.h, 0, path.data(), &len) &&
                        GetModuleFileNameW(nullptr, self.data(), DWORD(self.size())) &&
                        CompareStringOrdinal(path.data(), -1, self.data(), -1, TRUE) == CSTR_EQUAL;
            if (same && (loginLaunch || PostMessageW(other, trayReopen, 0, 0)))
                return 0;
        }
    }
    if (!RegisterClassW(&wc))
        return 2;
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"AnkiDesk", 0, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance,
                              nullptr);
    if (!hwnd)
        return 2;
    ClientState cs;
    cs.trayHwnd = hwnd;
    if (!loginLaunch)
        cs.openUi = true;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&cs));

    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = hwnd;
    icon.uID = 1;
    icon.uCallbackMessage = trayCallback;
    icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
    if (!icon.hIcon)
        icon.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    lstrcpynW(icon.szTip, L"AnkiDesk · 无人值守服务运行中", 128);
    Shell_NotifyIconW(NIM_ADD, &icon);
    SetTimer(hwnd, 1, 250, nullptr);

    std::atomic_bool elevating{false};
    std::thread elevateThread;
    std::thread relay([&] {
        HandleGuard pipe;
        std::unique_ptr<Child> qt;
        std::string pipeIn;
        std::deque<std::string> toQt;
        bool attached = false;
        while (!cs.quit) {
            if (!pipe.valid()) {
                HANDLE h = CreateFileW(servicePipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                       OPEN_EXISTING, 0, nullptr);
                if (h != INVALID_HANDLE_VALUE) {
                    pipe.reset(h);
                    cs.connected = true;
                    attached = false;
                    pipeIn.clear();
                    toQt.clear();
                    if (qt) {
                        attached = writeAllPipe(pipe.h, R"({"v":1,"op":"ui-attach"})" "\n");
                    }
                } else {
                    cs.connected = false;
                    Sleep(200);
                    continue;
                }
            }
            if (cs.stopSharing.exchange(false)) {
                if (!writeAllPipe(pipe.h, R"({"v":1,"op":"stop-sharing"})" "\n")) {
                    pipe.reset();
                    cs.connected = false;
                    continue;
                }
            }
            if (cs.openUi.exchange(false)) {
                if (!qt || qt->exited()) {
                    try {
                        qt = std::make_unique<Child>(bin, ChildKind::frontend);
                        toQt.clear();
                        attached = writeAllPipe(pipe.h, R"({"v":1,"op":"ui-attach"})" "\n");
                    } catch (...) {
                        qt.reset();
                    }
                }
            }
            if (qt && qt->exited()) {
                qt.reset();
                toQt.clear();
                if (attached) {
                    writeAllPipe(pipe.h, R"({"v":1,"op":"ui-detach"})" "\n");
                    attached = false;
                }
            }
            if (qt) {
                try {
                    auto fromQt = qt->poll();
                    if (!fromQt.empty()) {
                        fromQt.push_back('\n');
                        if (!writeAllPipe(pipe.h, fromQt)) {
                            pipe.reset();
                            cs.connected = false;
                            continue;
                        }
                        sodium_memzero(fromQt.data(), fromQt.size());
                    }
                    while (!toQt.empty() && qt->writable()) {
                        auto next = std::move(toQt.front());
                        toQt.pop_front();
                        qt->send(std::move(next));
                    }
                } catch (...) {
                    qt.reset();
                    toQt.clear();
                    if (attached) {
                        writeAllPipe(pipe.h, R"({"v":1,"op":"ui-detach"})" "\n");
                        attached = false;
                    }
                }
            }
            // Read messages from the service pipe.
            DWORD avail = 0;
            if (!PeekNamedPipe(pipe.h, nullptr, 0, nullptr, &avail, nullptr)) {
                pipe.reset();
                cs.connected = false;
                Sleep(150);
                continue;
            }
            if (avail > 0) {
                char buf[8192];
                DWORD read = 0;
                if (!ReadFile(pipe.h, buf, std::min<DWORD>(sizeof(buf), avail), &read, nullptr)) {
                    pipe.reset();
                    cs.connected = false;
                    continue;
                }
                if (pipeIn.size() + read > maxPipeLine + 8192) {
                    sodium_memzero(buf, read);
                    pipe.reset();
                    cs.connected = false;
                    continue;
                }
                pipeIn.append(buf, read);
                sodium_memzero(buf, read);
            }
            while (!cs.quit) {
                auto nl = pipeIn.find('\n');
                if (nl == std::string::npos)
                    break;
                std::string line = pipeIn.substr(0, nl);
                sodium_memzero(pipeIn.data(), nl);
                pipeIn.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                if (line.empty())
                    continue;
                auto obj = Json::parse(line, nullptr, false);
                if (obj.is_object() && obj.value("v", 0) == 1) {
                    const auto op = obj.value("op", "");
                    if (op == "service-status") {
                        cs.sharing = obj.value("sharing", false);
                        cs.controlling = obj.value("controlling", false);
                        std::lock_guard lock(cs.statusMutex);
                        cs.phase = obj.value("phase", "starting");
                        continue;
                    }
                    if (op == "elevate-service" && !elevating.exchange(true)) {
                        const auto action = obj.value("action", "");
                        const auto srcUtf8 = obj.value("sourceDir", "");
                        if (elevateThread.joinable())
                            elevateThread.join();
                        elevateThread = std::thread([&, action, srcUtf8] {
                            unsigned long code = 1;
                            if (action == "uninstall") {
                                if (launchElevated(bin / L"AnkiDesk.exe", L"--uninstall-service", code)) {
                                    // Re-launch user-mode AnkiDesk from the local install if present.
                                    auto localApp = knownFolder(FOLDERID_LocalAppData);
                                    auto userExe = localApp / L"Programs" / L"AnkiDesk" / L"AnkiDesk.exe";
                                    if (isRegularNonReparse(userExe))
                                        launchInteractiveClient(userExe);
                                    cs.quit = true;
                                }
                            } else if (action == "update") {
                                fs::path src = srcUtf8.empty() ? bin : fs::path(wideFromUtf8(srcUtf8));
                                if (isRegularNonReparse(src / L"AnkiDesk.exe"))
                                    launchElevated(src / L"AnkiDesk.exe", L"--install-service", code);
                            }
                            elevating = false;
                        });
                        continue;
                    }
                }
                if (qt) {
                    if (qt->writable() && toQt.empty()) {
                        try {
                            qt->send(std::move(line));
                        } catch (...) {
                            qt.reset();
                            toQt.clear();
                        }
                    } else if (toQt.size() < 8) {
                        toQt.push_back(std::move(line));
                    }
                }
                sodium_memzero(line.data(), line.size());
            }
            Sleep(12);
        }
        if (pipe.valid() && attached)
            writeAllPipe(pipe.h, R"({"v":1,"op":"ui-detach"})" "\n");
        toQt.clear();
        qt.reset();
    });

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    cs.quit = true;
    relay.join();
    if (elevateThread.joinable())
        elevateThread.join();
    Shell_NotifyIconW(NIM_DELETE, &icon);
    KillTimer(hwnd, 1);
    DestroyWindow(hwnd);
    return 0;
}

} // namespace ad::service
#endif
