#include "../transfer/disk_windows.hpp"
#include "channel_windows.hpp"
#include "transfer_protocol.hpp"
static void run() {
    auto init = command(Clock::now() + 10s);
    if (inspectSource(init))
        return;
    t::require(init.at("op") == "start");
    auto &hex = init.at("key").get_ref<std::string &>();
    auth::Secret<32> key;
    t::require(hex.size() == 64 &&
               sodium_hex2bin(key.data.data(), 32, hex.data(), hex.size(), nullptr, nullptr, nullptr) == 0);
    sodium_memzero(hex.data(), hex.size());
    Channel wire;
    wire.start(init);
    std::string mine, theirs;
    if (init.at("sender").get<bool>()) {
        mine = wire.local(true);
        theirs = wire.remote(false);
    } else {
        theirs = wire.remote(true);
        mine = wire.local(false);
    }
    wire.connect(init.at("route") != 1);
    transferFiles(init, wire, mine, theirs, key, [&](auto value) { wire.deadline = value; });
    wire.drain(init.at("sender").get<bool>() || init.value("mobileSender", false));
    emit({{"op", "complete"}});
}
int main() {
    if (sodium_init() < 0)
        return 1;
    _setmode(_fileno(stdout), _O_BINARY);
    rtcInitLogger(RTC_LOG_NONE, [](rtcLogLevel, const char *) {});
    int status = 0;
    try {
        run();
    } catch (const t::InsufficientSpace &) {
        emit({{"op", "insufficient-space"}});
        status = 4;
    } catch (const t::PeerPaused &) {
        emit({{"op", "peer-paused"}});
        status = 4;
    } catch (const auth::Invalid &) {
        emit({{"op", "auth-failed"}});
        status = 3;
    } catch (const std::exception &) {
        emit({{"op", "failed"}});
        status = 4;
    }
    rtcCleanup();
    return status;
}
