#pragma once
#include "decoder_windows.hpp"
#include "encode_shared.hpp"
#include <array>
#include <dcomp.h>
#include <filesystem>
#include <string>
#include <vector>
namespace video {
// Windows x64 emulation can expose a rendering device but no video device.
// Share GPU output with one native decoder, never with the network peer.
class ArmDecoder {
    ipc::Handle mapping, request, reply, texture, process;
    struct Map {
        decode::Block *p = nullptr;
        ~Map() {
            if (p)
                UnmapViewOfFile(p);
        }
    } block;

    const UINT width, height;
    decode::Flight flight;
#ifdef AD_PATTERN_ONLY
    bool delayed = false;
#endif
    static std::filesystem::path binary() {
        std::array<wchar_t, 32768> path{};
        DWORD n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
        t::require(n && n < path.size());
        auto exe = std::filesystem::path(path.data()).parent_path() / L"AnkiDeskDecodeArm64.exe";
        const auto flags = GetFileAttributesW(exe.c_str());
        t::require(flags != INVALID_FILE_ATTRIBUTES &&
                   !(flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)));
        return exe;
    }

  public:
    ArmDecoder(UINT w, UINT h) : width(w), height(h) {
        t::require(decode::dimensions(w, h));
        auto exe = binary();
        SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
        check(DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS, &security, &texture.value));
        mapping.set(CreateFileMappingW(INVALID_HANDLE_VALUE, &security, PAGE_READWRITE, 0,
                                       sizeof(decode::Block), nullptr));
        request.set(CreateEventW(&security, FALSE, FALSE, nullptr));
        reply.set(CreateEventW(&security, TRUE, FALSE, nullptr));
        block.p = static_cast<decode::Block *>(
            MapViewOfFile(mapping.value, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(decode::Block)));
        t::require(block.p != nullptr);
        block.p->magic = decode::signature;
        block.p->maxWidth = w;
        block.p->maxHeight = h;
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        t::require(bytes && bytes < 65536);
        std::vector<BYTE> storage(bytes);
        si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        t::require(InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &bytes));
        struct Cleanup {
            LPPROC_THREAD_ATTRIBUTE_LIST list;
            ~Cleanup() { DeleteProcThreadAttributeList(list); }
        } cleanup{si.lpAttributeList};
        // Synchronization only: the helper cannot read its parent's memory.
        ipc::Handle lifetime;
        lifetime.set(OpenProcess(SYNCHRONIZE, TRUE, GetCurrentProcessId()));
        HANDLE allowed[] = {mapping.value, request.value, reply.value, texture.value, lifetime.value};
        t::require(UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                             allowed, sizeof(allowed), nullptr, nullptr));
        auto command = L"\"" + exe.wstring() + L"\"";
        for (auto h : allowed)
            command += L" " + std::to_wstring(reinterpret_cast<uintptr_t>(h));
        PROCESS_INFORMATION pi{};
        t::require(CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                                  CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                  exe.parent_path().c_str(), &si.StartupInfo, &pi));
        CloseHandle(pi.hThread);
        process.set(pi.hProcess);
    }
    ~ArmDecoder() {
        if (!busy()) {
            block.p->serial = 0;
            SetEvent(request.value);
        }
        if (WaitForSingleObject(process.value, busy() ? 0 : 250) == WAIT_TIMEOUT) {
            TerminateProcess(process.value, 2);
            WaitForSingleObject(process.value, 500);
        }
        SecureZeroMemory(block.p, sizeof(decode::Block));
    }
    static bool nativeArm() {
        USHORT process = 0, native = 0;
        return IsWow64Process2(GetCurrentProcess(), &process, &native) && native == IMAGE_FILE_MACHINE_ARM64;
    }
    HANDLE output() const { return texture.value; }
    bool busy() const { return flight.busy(); }
    HANDLE completion() const { return busy() ? reply.value : nullptr; }
    decode::Flight::State state(bool single) const { return flight.state(GetTickCount64(), single); }
    void submit(t::View bytes, bool hidden) {
        t::require(!bytes.empty() && bytes.size() <= decode::limit);
        auto serial = flight.begin(uint32_t(bytes.size()), hidden, GetTickCount64());
        t::require(serial != 0);
        auto &b = *block.p;
        memcpy(b.input, bytes.data(), bytes.size());
        b.bytes = uint32_t(bytes.size());
        b.serial = serial;
        b.hidden = hidden;
        b.completed = b.count = 0;
#ifdef AD_PATTERN_ONLY
        decode::lab::record(b.progress, decode::lab::Step::queued);
        b.testDelay = 0;
        b.testStep = uint32_t(decode::lab::Step::prepare);
        if (!delayed && serial > 32 && !(serial % 10)) {
            if (GetFileAttributesW(L"fixture-decoder-delay") != INVALID_FILE_ATTRIBUTES)
                b.testDelay = 500;
            else if (GetFileAttributesW(L"fixture-decoder-hang") != INVALID_FILE_ATTRIBUTES)
                b.testDelay = 1500;
            else if (GetFileAttributesW(L"fixture-decoder-input") != INVALID_FILE_ATTRIBUTES) {
                b.testDelay = 500;
                b.testStep = uint32_t(decode::lab::Step::input);
            } else if (GetFileAttributesW(L"fixture-decoder-readback") != INVALID_FILE_ATTRIBUTES) {
                b.testDelay = 500;
                b.testStep = uint32_t(decode::lab::Step::readback);
            } else if (GetFileAttributesW(L"fixture-decoder-present") != INVALID_FILE_ATTRIBUTES) {
                b.testDelay = 500;
                b.testStep = uint32_t(decode::lab::Step::present);
            }
            if (b.testDelay) {
                delayed = true;
                std::cerr << "lab decoder delay " << b.testDelay << std::endl;
            }
        }
        // Only the private synthetic driver can request a failed companion.
        // Stop its own codec via the ordinary shutdown protocol.
        if (serial > 32 && GetFileAttributesW(L"fixture-decoder-exit") != INVALID_FILE_ATTRIBUTES) {
            b.serial = 0;
            std::cerr << "lab decoder exit" << std::endl;
        }
#endif
        t::require(ResetEvent(reply.value) && SetEvent(request.value));
    }
#ifdef AD_PATTERN_ONLY
    void trace(const char *reason) const {
        std::fprintf(stderr, "decode-flight %s %s\n", reason, decode::lab::snapshot(block.p->progress));
    }
#endif
    bool poll(auto presented, bool single) {
        t::require(busy());
        HANDLE handles[] = {reply.value, process.value};
        auto status = WaitForMultipleObjects(2, handles, FALSE, 0);
        if (status == WAIT_TIMEOUT && state(single) != decode::Flight::State::timeout)
            return false;
        if (status != WAIT_OBJECT_0 || state(single) == decode::Flight::State::timeout) {
#ifdef AD_PATTERN_ONLY
            trace(status == WAIT_TIMEOUT ? "timeout" : status == WAIT_OBJECT_0 ? "late" : "exit");
            std::cerr << (status == WAIT_TIMEOUT || status == WAIT_OBJECT_0 ? "decoder fault timeout"
                          : status == WAIT_OBJECT_0 + 1                     ? "decoder fault exit"
                                                                            : "decoder fault wait")
                      << std::endl;
#endif
            throw std::runtime_error("decoder unavailable");
        }
        const auto &b = *block.p;
        if (!flight.accept(b, width, height)) {
#ifdef AD_PATTERN_ONLY
            std::cerr << "decoder fault reply" << std::endl;
#endif
            throw std::runtime_error("invalid decoder reply");
        }
        const uint32_t count = b.count;
        t::require(count <= decode::burst);
        for (uint32_t i = 0; i < count; i++)
            presented(b.width, b.height, b.markers[i]);
        return true;
    }
};
} // namespace video
