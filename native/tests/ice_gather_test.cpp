#include "../session/ice_gather.hpp"
#include <cassert>
#include <iostream>
#include <string>
using namespace std::chrono_literals;
using namespace ad::control::ice;
int main() {
    const std::string prefix = "a=candidate:abc 1 udp 2122260223 127.0.0.1 55001 typ ";
    const auto host = prefix + "host generation 0\r\n";
    const auto relay = prefix + "relay raddr 0.0.0.0 rport 0\r\n";
    const auto reflexive = prefix + "srflx\n";
    const Gathering media{true, false}, file{false, false}, forced{true, true}, turn{false, true};
    assert(candidateType(prefix + "host foo typ relay") == "host");
    assert(candidateType("candidate:1 1 UDP 4 127.0.0.1 42 typ prflx") == "prflx");
    assert(candidateType("candidate:2 1 TCP 3 ::1 9 typ host tcptype active") == "host");
    for (auto value : {std::string(""), prefix, prefix + "relay-extra", prefix + "other typ relay",
                       std::string("a=candidate: 1 udp 4 ::1 42 typ relay"),
                       std::string("a=candidate:x 2 udp 4 ::1 42 typ relay"),
                       std::string("a=fmtp:96 typ relay"), std::string("a=candidate:1 1 udp 3 ::1 typ relay")}) {
        assert(candidateType(value).empty());
        for (auto policy : {media, file, forced, turn})
            assert(!policy.ready(value, true, 10s) && !policy.ready(value, false, 10s));
    }
    assert(media.ready(host, true, 0ms) && file.ready(host, true, 0ms));
    assert(!media.ready(host + reflexive, false, 5999ms) && media.ready(host, false, 6s));
    assert(!media.ready(host + relay, false, 1399ms) && media.ready(host + relay, false, 1400ms));
    assert(!file.ready(host, false, 1399ms) && file.ready(reflexive, false, 1400ms));
    assert(!file.ready(host + relay, true, 1s) && !file.ready(relay, true, 10s));
    for (auto p : {turn, forced}) {
        assert(!p.ready(host, true, 10s) && !p.ready(host + relay, false, 1s));
        assert(p.ready(relay, false, 10ms));
    }
    for (auto l : {"host", "prflx", "srflx"}) {
        assert(filePair(l, "relay", false).empty() && filePair("relay", l, true).empty());
        assert(filePair(l, "prflx", false) == "direct");
    }
    assert(filePair("host", "host", false) == "host" && filePair("relay", "relay", true) == "relay");
    assert(filePair("other", "host", false).empty() && filePair("relay", "relay", false).empty());
    std::cout << "PASS bounded gathering, direct and relay policy, exact selected candidate types\n";
}
