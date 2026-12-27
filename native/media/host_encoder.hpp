#pragma once
#include "encode_shared.hpp"
#include "encoder_windows.hpp"
#include <array>
#include <bit>
#include <filesystem>
#include <string>
#include <span>
namespace video {
class ArmEncoder {
    ipc::Handle mapping, request, reply, process;
    ipc::Buffer buffer;
    uint32_t serial = 0;
    const size_t frameBytes;
    const bool displayLane;
    unsigned status = 0;
    bool inflight = false;
    ULONGLONG deadline = 0;
    bool needKey = false;
    static std::filesystem::path binary() {
        std::array<wchar_t, 32768> path{};
        DWORD n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
        t::require(n && n < path.size());
        auto exe = std::filesystem::path(path.data()).parent_path() / L"AnkiDeskEncodeArm64.exe";
        auto flags = GetFileAttributesW(exe.c_str());
        t::require(flags != INVALID_FILE_ATTRIBUTES &&
                   !(flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)));
        return exe;
    }

  public:
    ArmEncoder(unsigned width, unsigned height, bool lane = false)
        : frameBytes(size_t(width) * height * 3 / 2), displayLane(lane) {
        t::require(ipc::frameSize(width, height));
        auto exe = binary();
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        mapping.set(CreateFileMappingW(INVALID_HANDLE_VALUE, &security, PAGE_READWRITE, 0, sizeof(ipc::Block),
                                       nullptr));
        request.set(CreateEventW(&security, FALSE, FALSE, nullptr));
        reply.set(CreateEventW(&security, TRUE, FALSE, nullptr));
        buffer.bind(mapping.value);
        buffer.data->magic = ipc::signature;
        buffer.data->width = width;
        buffer.data->height = height;
        buffer.data->displayLane = displayLane;
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        t::require(size && size < 65536);
        std::vector<BYTE> storage(size);
        si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        t::require(InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size));
        struct Cleanup {
            LPPROC_THREAD_ATTRIBUTE_LIST list;
            ~Cleanup() { DeleteProcThreadAttributeList(list); }
        } cleanup{si.lpAttributeList};
        HANDLE allowed[] = {mapping.value, request.value, reply.value};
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
    ~ArmEncoder() {
        // Do not alter an input block that still belongs to the codec.
        if (!inflight) {
            buffer.data->serial = 0;
            SetEvent(request.value);
        }
        if (WaitForSingleObject(process.value, inflight ? 0 : 200) == WAIT_TIMEOUT) {
            TerminateProcess(process.value, 2);
            WaitForSingleObject(process.value, 500);
        }
        SecureZeroMemory(buffer.data, sizeof(ipc::Block));
    }
    bool hardware() const { return status == 2; }
    bool screenCodec() const { return status == 3; }
    unsigned codecUs() const { return buffer.data->codecUs; }
    // Capture/conversion of the next frame overlaps encoding. Only one
    // request may be in flight and no socket callback ever sees a shared
    // buffer after the next request has begun.
    bool poll(auto send, DWORD waitMs = 0) {
        if (!inflight)
            return true;
        HANDLE handles[] = {reply.value, process.value};
        auto state = WaitForMultipleObjects(2, handles, FALSE, std::min<DWORD>(waitMs, 30));
        if (state == WAIT_TIMEOUT && GetTickCount64() < deadline)
            return false;
        t::require(state == WAIT_OBJECT_0);
        auto &b = *buffer.data;
        t::require(b.magic == ipc::signature && b.displayLane == unsigned(displayLane) &&
                   (b.status == 1 || b.status == 2 || (displayLane && b.status == 3 && b.bytes)) &&
                   b.completed == serial && b.bytes <= ipc::outputLimit);
        status = b.status;
        inflight = false;
        if (b.bytes)
            send(t::View(b.output, b.bytes));
        return true;
    }
    bool pending() const { return inflight; }
    HANDLE completion() const { return pending() ? reply.value : nullptr; }
    // The returned span is borrowed only until submit, fallback or interrupt.
    // Use our local serial and allocation size, not writable shared metadata.
    std::span<unsigned char> writable() const { return {buffer.data->input[serial & 1], frameBytes}; }
    bool submit(bool key, unsigned fps, unsigned kbps) {
        needKey |= key;
        if (inflight)
            return false;
        auto &block = *buffer.data;
        block.serial = ++serial;
        block.fps = fps;
        block.kbps = kbps;
        block.forceKey = needKey;
        block.status = 0;
        needKey = false;
        deadline = GetTickCount64() + (serial == 1 ? 2500 : 500);
        t::require(serial && ResetEvent(reply.value) && SetEvent(request.value));
        inflight = true;
        return true;
    }
};
class HostEncoder {
    unsigned width, height, rate, bitrate;
    const bool displayLane;
    std::unique_ptr<ArmEncoder> arm;
    std::unique_ptr<Encoder> regular;
    std::string announced;
    bool refresh = false, invalidated = false;
    t::Bytes scratch;
    uint64_t accumulatedUs = 0;
    void fallback() {
        invalidated = true;
        arm.reset();
        regular = std::make_unique<Encoder>(width, height, false, rate, bitrate);
        refresh = true;
    }
    void announce(const char *mode) {
        if (announced != mode) {
            announced = mode;
            std::cerr << "encoder " << mode << std::endl;
        }
    }

  public:
    ~HostEncoder() {
        if (!scratch.empty())
            SecureZeroMemory(scratch.data(), scratch.size());
    }
    std::span<unsigned char> writable() {
        invalidated = false;
        if (arm)
            return arm->writable();
        if (scratch.empty())
            scratch.resize(size_t(width) * height * 3 / 2);
        return scratch;
    }
    uint64_t codecMicros() const { return accumulatedUs; }
    const std::string &implementation() const { return announced; }
    HostEncoder(unsigned w, unsigned h, unsigned fps = 30, unsigned kbps = 0, bool lane = false)
        : width(w), height(h), rate(fps), bitrate(kbps), displayLane(lane) {
        SYSTEM_INFO system{};
        GetNativeSystemInfo(&system);
        USHORT process = 0, native = 0;
        auto detect = std::bit_cast<BOOL(WINAPI *)(HANDLE, USHORT *, USHORT *)>(
            GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2"));
        const bool onArm = (detect && detect(GetCurrentProcess(), &process, &native) &&
                            native == IMAGE_FILE_MACHINE_ARM64) ||
                           system.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64;
        if (onArm && rate <= 30 && ipc::frameSize(w, h))
            try {
                arm = std::make_unique<ArmEncoder>(w, h, displayLane);
            } catch (const std::exception &) {
                std::cerr << "ARM64 codec unavailable" << std::endl;
            }
        if (!arm)
            regular = std::make_unique<Encoder>(width, height, !onArm, rate, bitrate);
    }
    // Poll the local asynchronous transform between captures as well as
    // while the desktop is static. Unlike the ARM mapping it can return a
    // burst of access units. Never fold it into the one-reply handoff.
    void pump(auto send) {
        if (!regular || !regular->asynchronous())
            return;
        auto before = std::chrono::steady_clock::now();
        if (!regular->pump([&](t::View bytes) {
                announce("hardware");
                send(bytes);
            }))
            refresh = true;
        accumulatedUs +=
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - before)
                .count();
    }
    bool pending() const { return arm && arm->pending(); }
    HANDLE completion() const { return arm ? arm->completion() : nullptr; }
    bool mapped() const { return bool(arm); }
    bool poll(auto send, DWORD waitMs = 0) {
        if (!arm)
            return true;
        t::View result;
        try {
            if (!arm->poll([&](t::View frame) { result = frame; }, waitMs))
                return false;
        } catch (const std::exception &) {
            fallback();
            return true;
        }
        if (!result.empty()) {
            accumulatedUs += arm->codecUs();
            announce(arm->screenCodec() ? "arm64 openh264" : arm->hardware() ? "arm64 hardware" : "arm64 software");
            send(result);
        }
        return true;
    }
    void interrupt() {
        // Retire the old callback queue on hold, not on resume. Never emit
        // a pre-hold access unit after the new IDR has been requested.
        if (regular && regular->asynchronous()) {
            regular.reset();
            announced.clear();
        }
        if (arm && arm->pending()) {
            arm.reset();
            try {
                arm = std::make_unique<ArmEncoder>(width, height, displayLane);
            } catch (const std::exception &) {
                fallback();
            }
        }
        refresh = true;
    }
    void submit(std::span<unsigned char> pixels, bool force, unsigned fps, unsigned kbps, auto send) {
        // A failed poll may have discarded the mapping while changing codecs.
        // Never dereference a retired span or encode stale data after fallback.
        if (invalidated || pixels.data() != writable().data()) {
            refresh = true;
            return;
        }
        // Keep the last negotiated bitrate available for helper failure.
        if (EncoderRate::valid(kbps))
            bitrate = kbps;
        if (arm) {
            try {
                if (arm->submit(force || refresh, fps, kbps))
                    refresh = false;
                return;
            } catch (const std::exception &) {
                fallback();
                return;
            }
        }
        if (!regular) // only a paused asynchronous transform can be absent here
            regular = std::make_unique<Encoder>(width, height, true, rate, kbps);
        regular->setRate(fps);
        regular->setBitrate(kbps);
        auto before = std::chrono::steady_clock::now();
        regular->push(pixels, force || refresh, [&](t::View bytes) {
            announce(regular->hardware() ? "hardware" : "software");
            send(bytes);
        });
        accumulatedUs +=
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - before)
                .count();
        refresh = false;
    }
};
} // namespace video
