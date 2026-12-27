// Synthetic peer for the Agent's actual socketpair and posix_spawn path. It
// closes only its write half and waits for the parent to retire the channel.
#include "../agent/child.hpp"
#include <cassert>
#include <chrono>
#include <iostream>
#include <filesystem>
#include <sys/socket.h>
#include <unistd.h>
using namespace std::chrono_literals;

static int peer() {
    char request[2]{};
    if (recv(STDIN_FILENO, request, 2, MSG_WAITALL) != 2 || std::string_view(request, 2) != "1\n")
        return 2;
    constexpr std::string_view data = "first\nsecond\npartial";
    if (write(STDOUT_FILENO, data.data(), data.size()) != ssize_t(data.size()) ||
        shutdown(STDOUT_FILENO, SHUT_WR) != 0)
        return 3;
    return read(STDIN_FILENO, request, sizeof(request)) == 0 ? 0 : 4;
}

int main(int argc, char **argv) {
    namespace fs = std::filesystem;
    const auto cwd = fs::current_path();
    if (argc == 1) {
        assert(fs::equivalent(cwd, fs::path(argv[0]).parent_path()));
        return peer();
    }
    assert(argc == 2 && !fs::equivalent(cwd, argv[1]));
    ad::Child ui(argv[1]);
    assert(fs::current_path() == cwd);
    assert(ui.poll().empty() && !ui.uiChannelClosed()); // EAGAIN, not EOF
    ui.send("1");
    auto until = std::chrono::steady_clock::now() + 5s;
    unsigned replies = 0;
    while (!ui.uiChannelClosed()) {
        assert(std::chrono::steady_clock::now() < until && !ui.exited());
        ui.waitForUiReply();
        auto line = ui.poll();
        if (!line.empty()) {
            assert(replies < 2 && line == (replies ? "second" : "first"));
            ++replies;
        }
    }
    assert(replies == 2 && !ui.exited());
    std::cout << "PASS Agent UI channel: idle, buffered replies, half-close and truncated tail\n";
}
