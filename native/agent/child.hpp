#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <memory>
#include <cstdint>
namespace ad {
// Fixed sibling executables only. A transfer worker gets a one-session
// credential on its private channel, never the account's access/refresh tokens.
enum class ChildKind { frontend, transfer, host, viewer };
class Child {
    struct Impl;
    std::unique_ptr<Impl> proc;
    std::string pending, input;
    ChildKind kind;
    void flush();

  public:
    explicit Child(const std::filesystem::path &bin, ChildKind kind = ChildKind::frontend,
                   uint32_t targetSessionId = 0xFFFFFFFFu);
    bool writable() const { return pending.empty(); }
    Child(const Child &) = delete;
    ~Child();
    unsigned long id() const;
    uint64_t privateBytes() const;
    static uint64_t selfBytes();
    bool exited();
    void cancel();
    void send(std::string msg);
    std::string poll();
#ifndef _WIN32
    bool uiChannelClosed() const;
    void waitForUiReply() const;
#endif
};
} // namespace ad
