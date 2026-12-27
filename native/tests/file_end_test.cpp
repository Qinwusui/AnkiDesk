#include "../agent/transfer_retry.hpp"
#include <cassert>
#include <iostream>
#include <string_view>

int main() {
    using namespace std::literals;
    using ad::fileEndStatus;
    for (bool connected : {false, true}) {
        for (bool saved : {false, true}) {
            assert(fileEndStatus(2, connected, saved) == "declined"sv);
            assert(fileEndStatus(5, connected, saved) == "auth-failed"sv);
            assert(fileEndStatus(6, connected, saved) == "busy"sv);
            assert(fileEndStatus(7, connected, saved) == "code-disabled"sv);
            assert(fileEndStatus(0, connected, saved) == "failed"sv);
            assert(fileEndStatus(UINT64_MAX, connected, saved) == "failed"sv);
        }
        for (unsigned reason : {1u, 3u, 4u}) {
            assert(fileEndStatus(reason, connected, false) == (connected ? "interrupted"sv : "failed"sv));
            assert(fileEndStatus(reason, connected, true) == "paused"sv);
        }
    }
    std::cout << "PASS transfer end: transport loss, peer rejection, lease revocation and resumable senders\n";
}
