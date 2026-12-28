#define AD_TEST_ORIGIN 1
#include "../media/turn_tls.hpp"
#include <cassert>
#include <iostream>

// Local TLS/HTTP CONNECT fixture supplies the ports and temporary CA.
int main(int argc, char **argv) {
    assert(argc == 4 && sodium_init() >= 0);
    ad::proxy::WireProxy proxy{ad::proxy::Mode::Http, "127.0.0.1", uint16_t(std::stoi(argv[3]))};
    std::unique_ptr<ad::turn::Relay> previous;
    for (unsigned generation = 1; generation <= 2; ++generation) {
        auto bridge = std::make_unique<ad::turn::Relay>(argv[1], argv[2], proxy);
        assert(!previous || previous->localPort() != bridge->localPort());
        previous.reset();
        int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        assert(fd >= 0);
        timeval timeout{6, 0};
        assert(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0);
        sockaddr_in target{};
        target.sin_family = AF_INET;
        target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        target.sin_port = htons(bridge->localPort());
        ad::turn::Bytes packet{0,3,0,12,0x21,0x12,0xa4,0x42};
        packet.resize(20, 0);
        packet.insert(packet.end(), {0,6,0,8,'r','o','t','0','0','0','0',uint8_t('0'+generation)});
        assert(sendto(fd, packet.data(), packet.size(), 0, reinterpret_cast<sockaddr *>(&target), sizeof(target)) ==
               int(packet.size()));
        unsigned char reply[128]{};
        auto n = recv(fd, reply, sizeof(reply), 0);
        assert(n == int(packet.size()) && std::equal(packet.begin(), packet.end(), reply));
        close(fd);
        previous = std::move(bridge);
    }
    std::cout << "PASS two independent TURN/TLS bridges through HTTP CONNECT with verified TLS and rotated USERNAME frames\n";
}
