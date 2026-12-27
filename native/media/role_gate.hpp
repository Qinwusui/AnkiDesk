#pragma once
// Called only between local source approval and the first capture/grant.
// IPC is private to this child; there is no data-channel operation for this.
static void releaseViewers(const Json &init) {
    if (!init.value("releaseOutbound", false))
        return;
    auth::require(init.at("host").get<bool>());
    emit({{"op", "release-request"}});
    const auto until = Clock::now() + std::chrono::seconds(16);
    for (unsigned n = 0; n <= 128 && Clock::now() < until; ++n) {
        auto ack = command(until);
        if (ack.at("op") == "ice")
            continue;
        auth::require(ack.at("op") == "release-ack" && ack.at("sid") == init.at("sid"));
        return;
    }
    auth::require(false);
}
