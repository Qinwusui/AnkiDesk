#include "child.hpp"
#include <sodium.h>
#include <stdexcept>
#include <algorithm>
#include <chrono>
#include <thread>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <sddl.h>
#include <userenv.h>
#include <wtsapi32.h>
#else
#include <Availability.h>
#include <libproc.h>
#include <poll.h>
#include <sys/socket.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <spawn.h>
#include <fcntl.h>
#endif
using namespace std::chrono_literals;
namespace ad {
namespace fs = std::filesystem;
static void check(bool ok) {
    if (!ok)
        throw std::runtime_error("UI child unavailable");
}
#ifdef _WIN32
struct HandleGuard {
    HANDLE h = nullptr;
    ~HandleGuard() {
        if (h && h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
};
struct Child::Impl {
    HandleGuard reader, writer, process, job;
    DWORD pid{};
    Impl(const fs::path &bin, ChildKind kind, uint32_t targetSessionId) {
        check(kind == ChildKind::frontend || kind == ChildKind::transfer || kind == ChildKind::viewer ||
              kind == ChildKind::host);
        const bool crossSessionViewer = kind == ChildKind::viewer && targetSessionId != 0xFFFFFFFFu;
        HandleGuard userToken;
        PSECURITY_DESCRIPTOR pipeSd = nullptr;
        struct SdGuard {
            PSECURITY_DESCRIPTOR *p;
            ~SdGuard() {
                if (*p)
                    LocalFree(*p);
            }
        } sdGuard{&pipeSd};
        SECURITY_ATTRIBUTES sec{sizeof(sec), nullptr, TRUE};
        if (crossSessionViewer) {
            HANDLE rawTok = nullptr;
            check(WTSQueryUserToken(targetSessionId, &rawTok) != FALSE);
            userToken.h = rawTok;
            DWORD len = 0;
            GetTokenInformation(userToken.h, TokenUser, nullptr, 0, &len);
            check(len > 0 && len <= 4096);
            std::vector<unsigned char> sidBuf(len);
            check(GetTokenInformation(userToken.h, TokenUser, sidBuf.data(), len, &len) != FALSE);
            auto *tu = reinterpret_cast<TOKEN_USER *>(sidBuf.data());
            LPWSTR sidStr = nullptr;
            check(ConvertSidToStringSidW(tu->User.Sid, &sidStr) != FALSE);
            std::wstring sddl = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;";
            sddl += sidStr;
            sddl += L")";
            LocalFree(sidStr);
            check(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1,
                                                                     &pipeSd, nullptr) != FALSE);
            sec.lpSecurityDescriptor = pipeSd;
        }
        HandleGuard in, out, err;
        check(CreatePipe(&in.h, &writer.h, &sec, kind == ChildKind::frontend ? 131072 : 262144) &&
              CreatePipe(&reader.h, &out.h, &sec, 4096));
        check(SetHandleInformation(writer.h, HANDLE_FLAG_INHERIT, 0) &&
              SetHandleInformation(reader.h, HANDLE_FLAG_INHERIT, 0));
        // Keep renderer diagnostics in the owner-only lab directory, never on the IPC stream.
        // Viewers can coexist. Use an append-only diagnostic handle instead of
        // denying the second launch or truncating the first worker's messages.
        err.h = CreateFileW(kind == ChildKind::frontend ? L"render.log"
                            : kind == ChildKind::host   ? L"host.log"
                            : kind == ChildKind::viewer ? L"viewer.log"
                                                        : L"transfer.log",
                            kind != ChildKind::frontend ? FILE_APPEND_DATA : GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, &sec,
                            kind != ChildKind::frontend ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                            nullptr);
        check(err.h != INVALID_HANDLE_VALUE);
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = in.h;
        si.StartupInfo.hStdOutput = out.h;
        si.StartupInfo.hStdError = err.h;
        if (crossSessionViewer)
            si.StartupInfo.lpDesktop = const_cast<LPWSTR>(L"winsta0\\default");
        // Use the OS architecture, not the emulated Agent's machine type.
        // Keep Qt out of the resident process, including during startup.
        const wchar_t *qtFolder = L"qt";
        if (kind == ChildKind::frontend) {
            USHORT processMachine = 0, nativeMachine = 0;
            if (IsWow64Process2(GetCurrentProcess(), &processMachine, &nativeMachine) &&
                nativeMachine == IMAGE_FILE_MACHINE_ARM64)
                qtFolder = L"qt-arm64";
        }
        auto exe = kind == ChildKind::frontend ? bin / qtFolder / "AnkiDeskQt.exe"
                                               : bin / "transfer" /
                                                     (kind == ChildKind::viewer ? "AnkiDeskViewer.exe"
                                                      : kind == ChildKind::host ? "AnkiDeskHost.exe"
                                                                                : "AnkiDeskTransfer.exe");
        std::wstring cmd = L"\"" + exe.wstring() + L"\"";
        HANDLE allowed[] = {in.h, out.h, err.h};
        SIZE_T n = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &n);
        std::vector<unsigned char> buf(n);
        si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buf.data());
        check(InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &n));
        // Closing the Agent (including a crash during the local prompt) must
        // terminate the independent Host/Viewer before it can send another frame.
        bool media = kind == ChildKind::host || kind == ChildKind::viewer;
        if (media) {
            job.h = CreateJobObjectW(nullptr, nullptr);
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION policy{};
            policy.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            check(job.h &&
                  SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &policy, sizeof(policy)));
        }
        PROCESS_INFORMATION pi{};
        LPVOID envBlock = nullptr;
        struct EnvGuard {
            LPVOID *e;
            ~EnvGuard() {
                if (*e)
                    DestroyEnvironmentBlock(*e);
            }
        } envGuard{&envBlock};
        bool ok = UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, allowed,
                                            sizeof(allowed), nullptr, nullptr) != FALSE;
        if (ok && crossSessionViewer) {
            CreateEnvironmentBlock(&envBlock, userToken.h, FALSE);
            ok = CreateProcessAsUserW(
                     userToken.h, exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                     CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED |
                         (envBlock ? CREATE_UNICODE_ENVIRONMENT : 0),
                     envBlock, bin.c_str(), &si.StartupInfo, &pi) != FALSE;
        } else if (ok) {
            ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | (media ? CREATE_SUSPENDED : 0),
                                nullptr, bin.c_str(), &si.StartupInfo, &pi) != FALSE;
        }
        DeleteProcThreadAttributeList(si.lpAttributeList);
        check(ok);
        process.h = pi.hProcess;
        pid = pi.dwProcessId;
        HandleGuard thread{pi.hThread};
        if (media && (!AssignProcessToJobObject(job.h, process.h) || ResumeThread(thread.h) == DWORD(-1))) {
            stop();
            throw std::runtime_error("media supervision unavailable");
        }
    }
    bool exited() { return WaitForSingleObject(process.h, 0) == WAIT_OBJECT_0; }
    void stop() {
        TerminateProcess(process.h, 2);
        WaitForSingleObject(process.h, 2000);
    }
    void shutdown() {
        CloseHandle(writer.h);
        writer.h = nullptr;
    }
    size_t write(const std::string &s) {
        // Only one <=32 KiB message is outstanding until the child's frame
        // acknowledgment. Our anonymous pipe reserves 64 KiB per writer.
        DWORD n = 0;
        check(WriteFile(writer.h, s.data(), DWORD(s.size()), &n, nullptr));
        return n;
    }
    size_t read(char *p, size_t room) {
        DWORD available = 0, n = 0;
        if (!PeekNamedPipe(reader.h, nullptr, 0, nullptr, &available, nullptr) || !available)
            return 0;
        check(ReadFile(reader.h, p, (std::min)(DWORD(room), available), &n, nullptr));
        return n;
    }
};
#else
// Change only the child's directory. A process-wide chdir here could send a
// concurrent profile write into the app bundle. SDK 26 standardized this API.
static int childDirectory(posix_spawn_file_actions_t *actions, const char *path) {
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000 && !(defined(AD_TEST_ORIGIN) && defined(AD_TEST_PRE26_SPAWN))
    if (__builtin_available(macOS 26.0, *))
        return posix_spawn_file_actions_addchdir(actions, path);
#endif
#if __MAC_OS_X_VERSION_MIN_REQUIRED < 260000
    return posix_spawn_file_actions_addchdir_np(actions, path);
#else
    return ENOTSUP;
#endif
}
struct Child::Impl {
    pid_t pid{};
    int fd = -1;
    bool reaped = false, readClosed = false;
    Impl(const fs::path &bin, ChildKind kind, uint32_t) {
        const char *name = nullptr;
        switch (kind) {
        case ChildKind::frontend:
            name = "AnkiDeskQt";
            break;
        case ChildKind::transfer:
            name = "AnkiDeskTransfer";
            break;
        case ChildKind::host:
            name = "AnkiDeskHost";
            break;
        case ChildKind::viewer:
            name = "AnkiDeskViewer";
            break;
        }
        check(name != nullptr);
        auto exe = bin / name;
        std::vector<char *> argv{const_cast<char *>(exe.c_str()), nullptr};
        std::vector<std::string> env{
            "PATH=/usr/bin:/bin", "LANG=en_US.UTF-8", "HOME=" + fs::current_path().string() + "/home",
            "TMPDIR=" + fs::current_path().string() + "/tmp/", "QML_DISABLE_DISK_CACHE=1"};
        std::vector<char *> envp;
        for (auto &s : env)
            envp.push_back(s.data());
        envp.push_back(nullptr);
        int pair[2];
        check(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
        posix_spawn_file_actions_t actions{};
        posix_spawnattr_t attr{};
        int one = 1;
        bool ok = fcntl(pair[0], F_SETFL, O_NONBLOCK) == 0 &&
                  setsockopt(pair[0], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)) == 0 &&
                  posix_spawn_file_actions_init(&actions) == 0 && posix_spawnattr_init(&attr) == 0 &&
                  posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT) == 0 &&
                  childDirectory(&actions, bin.c_str()) == 0 &&
                  posix_spawn_file_actions_adddup2(&actions, pair[1], 0) == 0 &&
                  posix_spawn_file_actions_adddup2(&actions, pair[1], 1) == 0 &&
                  posix_spawn_file_actions_addinherit_np(&actions, 2) == 0 &&
                  posix_spawn(&pid, exe.c_str(), &actions, &attr, argv.data(), envp.data()) == 0;
        if (actions)
            posix_spawn_file_actions_destroy(&actions);
        if (attr)
            posix_spawnattr_destroy(&attr);
        close(pair[1]);
        if (!ok)
            close(pair[0]);
        check(ok);
        fd = pair[0];
    }
    bool exited() {
        if (!reaped) {
            auto result = waitpid(pid, nullptr, WNOHANG);
            reaped = result == pid || (result < 0 && errno == ECHILD);
        }
        return reaped;
    }
    void stop() {
        kill(pid, SIGKILL);
        while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
        }
        reaped = true;
    }
    void shutdown() { ::shutdown(fd, SHUT_WR); }
    ~Impl() { close(fd); }
    static size_t count(ssize_t n) {
        if (n < 0 && (errno == EINTR || errno == EAGAIN))
            return 0;
        check(n >= 0);
        return size_t(n);
    }
    size_t write(const std::string &s) { return count(::write(fd, s.data(), s.size())); }
    size_t read(char *p, size_t room) {
        auto n = ::read(fd, p, room);
        // A zero-byte read is EOF. EAGAIN is only a gap between fragments.
        readClosed = n == 0;
        return count(n);
    }
};
#endif
Child::Child(const fs::path &bin, ChildKind what, uint32_t targetSessionId)
    : proc(std::make_unique<Impl>(bin, what, targetSessionId)), kind(what) {}
Child::~Child() {
    sodium_memzero(pending.data(), pending.size());
    sodium_memzero(input.data(), input.size());
    proc->shutdown();
    for (int i = 0; i < 100 && !exited(); ++i)
        std::this_thread::sleep_for(20ms);
    if (!exited())
        proc->stop();
}
#ifdef _WIN32
static uint64_t footprint(HANDLE process) {
    PROCESS_MEMORY_COUNTERS_EX info{};
    info.cb = sizeof(info);
    return GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&info), sizeof(info))
               ? info.PrivateUsage
               : 0;
}
uint64_t Child::privateBytes() const {
    auto bytes = footprint(proc->process.h);
    if (!proc->job.h)
        return bytes;
    // Media helpers inherit this worker's private job. Do not charge a
    // different process if it reused an ID between enumeration and open.
    struct Members {
        DWORD assigned, count;
        ULONG_PTR ids[16];
    } members{};
    if (!QueryInformationJobObject(proc->job.h, JobObjectBasicProcessIdList, &members, sizeof(members),
                                   nullptr) ||
        members.count > 16)
        return bytes;
    for (DWORD i = 0; i < members.count; ++i) {
        auto id = members.ids[i];
        if (!id || id == proc->pid || id > MAXDWORD)
            continue;
        HandleGuard helper{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(id))};
        BOOL member = FALSE;
        if (helper.h && IsProcessInJob(helper.h, proc->job.h, &member) && member)
            bytes += footprint(helper.h);
    }
    return bytes;
}
uint64_t Child::selfBytes() { return footprint(GetCurrentProcess()); }
#else
static uint64_t footprint(pid_t pid) {
    rusage_info_v0 info{};
    return proc_pid_rusage(pid, RUSAGE_INFO_V0, reinterpret_cast<rusage_info_t *>(&info)) == 0
               ? info.ri_phys_footprint
               : 0;
}
uint64_t Child::privateBytes() const { return footprint(proc->pid); }
uint64_t Child::selfBytes() { return footprint(getpid()); }
#endif
unsigned long Child::id() const { return proc->pid; }
bool Child::exited() { return proc->exited(); }
void Child::cancel() {
    if (!exited())
        proc->stop();
}
void Child::send(std::string msg) {
    struct ClearMessage {
        std::string &value;
        ~ClearMessage() { sodium_memzero(value.data(), value.size()); }
    } clear{msg};
    check(pending.empty() && msg.size() < 131072);
    // Allocate the framed buffer before copying secrets. Appending a newline
    // to a moved JSON string could reallocate and free an unwiped password.
    pending.resize(msg.size() + 1);
    std::copy(msg.begin(), msg.end(), pending.begin());
    pending.back() = '\n';
    // The foreground pipe is credit based: at most one <=32 KiB page in
    // flight. Dispatch it now rather than sleeping for a polling interval.
    if (kind == ChildKind::frontend)
        flush();
}
void Child::flush() {
    if (!pending.empty()) {
        auto written = proc->write(pending);
        sodium_memzero(pending.data(), written);
        pending.erase(0, written);
    }
}
#ifndef _WIN32
bool Child::uiChannelClosed() const {
    return kind == ChildKind::frontend && proc->readClosed && input.find('\n') == input.npos;
}
void Child::waitForUiReply() const {
    // No wait when a whole message is already buffered. Include POLLOUT
    // only for a short write so a healthy socket does not busy-loop.
    if (kind != ChildKind::frontend || proc->readClosed || input.find('\n') != input.npos)
        return;
    pollfd event{proc->fd, short(POLLIN | (pending.empty() ? 0 : POLLOUT)), 0};
    // Bound the wait for close/quit requests from the tray and local UI.
    if (::poll(&event, 1, 10) < 0 && errno != EINTR)
        std::this_thread::sleep_for(10ms);
}
#endif
std::string Child::poll() {
    flush();
    char buf[8192];
    input.append(buf, proc->read(buf, sizeof(buf)));
    sodium_memzero(buf, sizeof(buf));
    check(input.size() <= (kind == ChildKind::frontend ? 16384 : 139264));
    auto end = input.find('\n');
    if (end == std::string::npos)
        return {};
    check(end > 0 && end <= (kind == ChildKind::frontend ? 12288 : 131072));
    auto line = input.substr(0, end);
    std::fill_n(input.begin(), end, 0);
    input.erase(0, end + 1);
    if (line.back() == '\r')
        line.pop_back();
    return line;
}
} // namespace ad
