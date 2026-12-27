#pragma once
#include <unistd.h>
#ifdef AD_TEST_ORIGIN
#include "../tests/blocked_link.hpp"
#endif
#if defined(AD_PATTERN_ONLY) && defined(AD_TEST_ORIGIN)
#include "../tests/loopback_link.hpp"
#endif
#include "rtc_file.hpp"
#include "../session/cpace.hpp"
#include "../session/ice_gather.hpp"
#import "RTCIceCandidate.h"
#include <nlohmann/json.hpp>
#include <iostream>
#include <poll.h>
#include <csignal>
#include <sys/socket.h>
using Json = nlohmann::json;
namespace auth = ad::auth;
using Clock = std::chrono::steady_clock;
static void emit(const Json &m) {
    std::cout << m.dump() << '\n' << std::flush;
    t::require(std::cout.good());
}
static std::string input;
static Json command(Clock::time_point until) {
    for (;;) {
        auto end = input.find('\n');
        if (end != input.npos) {
            t::require(end <= 131072);
            auto j = Json::parse(input.begin(), input.begin() + end, nullptr, false);
            sodium_memzero(input.data(), end);
            input.erase(0, end + 1);
            t::require(j.is_object());
            return j;
        }
        t::require(input.size() <= 131072 && Clock::now() < until);
        pollfd waitFd{0, POLLIN, 0};
        int rc = poll(&waitFd, 1, 100);
        if (!rc || (rc < 0 && errno == EINTR))
            continue;
        t::require(rc > 0);
        char buf[8192];
        auto n = read(0, buf, sizeof(buf));
        t::require(n > 0);
        input.append(buf, n);
        sodium_memzero(buf, n);
    }
}
static NSString *ns(const std::string &s) {
    t::require(s.find('\0') == s.npos);
    auto value = [NSString stringWithUTF8String:s.c_str()];
    t::require(value != nil);
    return value;
}
static std::string localDescription(RTCPeerConnection *pc, RTCMediaConstraints *constraints, bool offer,
                                    ad::control::ice::Gathering policy) {
    auto stage = std::make_shared<std::atomic_int>(0);
    auto done = ^(RTCSessionDescription *desc, NSError *error) {
      if (error || !desc) {
          *stage = -1;
          return;
      }
      [pc setLocalDescription:desc
            completionHandler:^(NSError *err) {
              *stage = err ? -1 : 1;
            }];
    };
    if (offer)
        [pc offerForConstraints:constraints completionHandler:done];
    else
        [pc answerForConstraints:constraints completionHandler:done];
    t::require(wait([&] { return *stage != 0; }) && *stage == 1);
    const auto started = Clock::now();
    std::string text;
    t::require(wait([&] {
        const bool complete = pc.iceGatheringState == RTCIceGatheringStateComplete;
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started);
        if (!complete && !policy.relayOnly && elapsed < 1400ms)
            return false;
        @autoreleasepool {
            NSString *sdp = pc.localDescription.sdp;
            if (!sdp.length)
                return false;
            text = sdp.UTF8String;
            return policy.ready(text, complete, elapsed);
        }
    }));
#if defined(AD_PATTERN_ONLY) && defined(AD_TEST_ORIGIN)
    text = testLink(text);
#elif defined(AD_TEST_ORIGIN)
    text = blockedLink(text);
#endif
    auto fp = auth::dataFingerprint(text);
    emit({{"op", "sdp"}, {"value", text}});
    return fp;
}
static std::string remoteDescription(RTCPeerConnection *pc, bool offer) {
    auto request = command(Clock::now() + 16s);
    t::require(request.at("op") == "sdp");
    auto text = request.at("value").get<std::string>();
    auto fp = auth::dataFingerprint(text);
    auto desc =
        [[RTCSessionDescription alloc] initWithType:offer ? RTCSdpTypeOffer : RTCSdpTypeAnswer sdp:ns(text)];
    auto stage = std::make_shared<std::atomic_int>(0);
    [pc setRemoteDescription:desc
           completionHandler:^(NSError *err) {
             *stage = err ? -1 : 1;
           }];
    t::require(wait([&] { return *stage != 0; }) && *stage == 1);
    return fp;
}
static void awaitChannel(FileEndpoint *ep, RTCPeerConnection *pc, bool relay) {
    auto until = Clock::now() + (relay ? 14s : 6s);
    unsigned count = 0;
    while (!ep.channel || ep.channel.readyState != RTCDataChannelStateOpen) {
        t::require(Clock::now() < until && pc.connectionState != RTCPeerConnectionStateFailed);
        pollfd fd{0, POLLIN, 0};
        if (input.find('\n') == input.npos && poll(&fd, 1, 15) <= 0)
            continue;
        Json candidate = command(until);
        t::require(candidate.at("op") == "ice" && ++count <= 128 && candidate.at("index") == 0);
        auto ice = [[RTCIceCandidate alloc] initWithSdp:ns(candidate.at("value"))
                                          sdpMLineIndex:0
                                                 sdpMid:ns(candidate.at("mid"))];
        [pc addIceCandidate:ice
            completionHandler:^(NSError *){
            }];
    }
}
