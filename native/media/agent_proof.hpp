#pragma once
#include "../session/control.hpp"
#include "../session/video_profile.hpp"
// Only bounded public CPace messages traverse this private, inherited IPC
// channel. The Agent binds the exchange to the exact SDP it sent and received.
// No reusable device secret is ever supplied to a media worker.
static ad::control::Grant proveDesktop(Json &init, auto sendProof, auto readProof) {
    const bool host = init.at("host").get<bool>();
    auto report = [&](Json msg) {
        if (init.contains("videoCaps"))
            msg["videoCaps"] = init.at("videoCaps");
        if (init.contains("hostDisplays"))
            msg["hostDisplays"] = init.at("hostDisplays");
        emit(msg);
    };
    auto forward = [&](std::string_view frame) {
        auth::require(!frame.empty() && frame.size() <= 8192);
        std::string hex(frame.size() * 2 + 1, 0);
        sodium_bin2hex(hex.data(), hex.size(), reinterpret_cast<const unsigned char *>(frame.data()),
                       frame.size());
        hex.pop_back();
        report({{"op", "proof"}, {"value", hex}});
    };
    auto next = [&](bool done) {
        const auto until = Clock::now() + std::chrono::seconds(12);
        for (int n = 0; n <= 128 && Clock::now() < until; ++n) {
            auto msg = command(until);
            if (msg.at("op") == "ice")
                continue;
            auth::require(msg.at("op") == "proof" && msg.at("sid") == init.at("sid") &&
                          msg.at("done").get<bool>() == done);
            if (msg.contains("value")) {
                const auto &value = msg.at("value").get_ref<const std::string &>();
                auth::require(!value.empty() && value.size() <= 16384 && value.size() % 2 == 0);
                std::string frame(value.size() / 2, 0);
                auth::require(sodium_hex2bin(reinterpret_cast<unsigned char *>(frame.data()), frame.size(),
                                             value.data(), value.size(), nullptr, nullptr, nullptr) == 0);
                sendProof(frame);
            } else
                auth::require(done && host);
            if (done) {
                ad::control::VideoProfile limits{msg.at("maxHeight").get<unsigned>(),
                                                 msg.at("maxFps").get<unsigned>(),
                                                 msg.at("qualityMode").get<unsigned>(),
                                                 msg.value("displays", 1u),
                                                 0,
                                                 msg.value("displayPolicy", 0u)};
                auth::require(limits.valid() && (!limits.independent() || !init.value("mobile", false)));
                init["displayPolicy"] = limits.displayPolicy;
                init["restartIce"] = msg.value("restartIce", false);
                const unsigned codec = msg.at("selectedCodec").get<unsigned>();
                const auto common = msg.at("commonCodecs").get<unsigned>();
                if (codec) {
                    auto caps =
                        ad::control::video::Capabilities::unpack(init.at("videoCaps").get<uint64_t>());
                    auth::require(limits.displays == 1 && init.value("macVideo", false) &&
                                  !(common & ~caps.mask) && (common & ad::control::video::bit(codec)));
                } else
                    auth::require(!common);
                init["commonCodecs"] = common;
                init["selectedCodec"] = codec;
                init["maxHeight"] = limits.height;
                init["maxFps"] = limits.fps;
                init["qualityMode"] = limits.mode;
                init["displays"] = limits.displays;
                init["allowControl"] = host && msg.at("input").get<bool>();
                return msg.at("pulse").get<bool>();
            }
            return false;
        }
        throw auth::Invalid{};
    };
    if (host)
        forward(readProof());
    else
        report({{"op", "proof-start"}});
    next(false);
    forward(readProof());
    return ad::control::Grant(host, next(true));
}
