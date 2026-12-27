#pragma once
#import <Foundation/Foundation.h>
#import "RTCSSLAdapter.h"
#import "RTCPeerConnectionFactory.h"
#import "RTCPeerConnectionFactoryOptions.h"
#import "RTCPeerConnection.h"
#import "RTCConfiguration.h"
#import "RTCMediaConstraints.h"
#import "RTCSessionDescription.h"
#import "RTCDataChannel.h"
#import "RTCDataChannelConfiguration.h"
#import "RTCIceServer.h"
#import "RTCStatisticsReport.h"
#include "../transfer/receive.hpp"
namespace t = ad::transfer;
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <atomic>
#include <memory>
using namespace std::chrono_literals;
struct Inbox {
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<t::Bytes> packets;
    std::atomic<std::chrono::seconds> deadline{12s};
    bool failed = false;
    void fail() {
        std::lock_guard lock(mutex);
        failed = true;
        cv.notify_all();
    }
    void push(NSData *packet) {
        std::lock_guard lock(mutex);
        if (failed || packets.size() > t::window + 4 || !packet.length || packet.length > 16400)
            failed = true;
        else {
            auto bytes = static_cast<const unsigned char *>(packet.bytes);
            packets.emplace_back(bytes, bytes + packet.length);
        }
        cv.notify_all();
    }
    t::Bytes take() {
        std::unique_lock lock(mutex);
        t::require(cv.wait_for(lock, deadline.load(), [&] { return failed || !packets.empty(); }) &&
                   !packets.empty());
        auto msg = std::move(packets.front());
        packets.pop_front();
        return msg;
    }
};
@interface FileEndpoint : NSObject <RTCDataChannelDelegate, RTCPeerConnectionDelegate> {
  @public
    Inbox inbox;
}
@property(atomic, strong) RTCDataChannel *channel;
@end
@implementation FileEndpoint
- (void)peerConnection:(RTCPeerConnection *)pc didChangeSignalingState:(RTCSignalingState)s {
}
- (void)peerConnectionShouldNegotiate:(RTCPeerConnection *)pc {
}
- (void)peerConnection:(RTCPeerConnection *)pc didChangeIceConnectionState:(RTCIceConnectionState)s {
}
- (void)peerConnection:(RTCPeerConnection *)pc didChangeIceGatheringState:(RTCIceGatheringState)s {
}
- (void)peerConnection:(RTCPeerConnection *)pc didGenerateIceCandidate:(RTCIceCandidate *)c {
}
- (void)peerConnection:(RTCPeerConnection *)pc didRemoveIceCandidates:(NSArray<RTCIceCandidate *> *)c {
}
- (void)peerConnection:(RTCPeerConnection *)pc didOpenDataChannel:(RTCDataChannel *)channel {
    if ([channel.label isEqualToString:@"file-stream"] && channel.isOrdered && !self.channel) {
        channel.delegate = self;
        self.channel = channel;
    } else {
        inbox.fail();
        [channel close];
    }
}
- (void)dataChannelDidChangeState:(RTCDataChannel *)channel {
    if (channel.readyState == RTCDataChannelStateClosed)
        inbox.fail();
}
- (void)dataChannel:(RTCDataChannel *)channel didReceiveMessageWithBuffer:(RTCDataBuffer *)buffer {
    if (buffer.isBinary)
        inbox.push(buffer.data);
    else
        inbox.fail();
}
@end
struct FileChannel : t::Wire {
    FileEndpoint *endpoint;
    explicit FileChannel(FileEndpoint *e) : endpoint(e) {}
    void send(t::View v) override {
        @autoreleasepool {
            t::require(v.size() <= 16400 && endpoint.channel.readyState == RTCDataChannelStateOpen);
            auto until = std::chrono::steady_clock::now() + 30s;
            while (endpoint.channel.bufferedAmount >= 512 * 1024) {
                t::require(endpoint.channel.readyState == RTCDataChannelStateOpen &&
                           std::chrono::steady_clock::now() < until);
                std::this_thread::sleep_for(5ms);
            }
            auto payload = [NSData dataWithBytes:v.data() length:v.size()];
            t::require([endpoint.channel sendData:[[RTCDataBuffer alloc] initWithData:payload isBinary:YES]]);
        }
    }
    bool pending() override {
        std::lock_guard lock(endpoint->inbox.mutex);
        return !endpoint->inbox.packets.empty();
    }
    t::Bytes receive() override { return endpoint->inbox.take(); }
};
static bool wait(auto ready) {
    auto until = std::chrono::steady_clock::now() + 9s;
    while (!ready() && std::chrono::steady_clock::now() < until) {
        @autoreleasepool {
            [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
        }
    }
    return ready();
}
// Measure the negotiated route, not the requested policy. An emulator or NAT
// may yield a peer-reflexive direct pair instead of two host candidates.
static std::pair<std::string, std::string> selectedTypes(RTCPeerConnection *pc) {
    auto result = std::make_shared<std::pair<std::string, std::string>>();
    auto done = std::make_shared<std::atomic_bool>(false);
    [pc statisticsWithCompletionHandler:^(RTCStatisticsReport *report) {
      for (RTCStatistics *s in report.statistics.allValues) {
          if (![s.type isEqual:@"transport"])
              continue;
          NSString *idPair = (NSString *)s.values[@"selectedCandidatePairId"];
          if (!idPair)
              continue;
          auto pair = report.statistics[idPair];
          NSString *local = (NSString *)pair.values[@"localCandidateId"],
                   *remote = (NSString *)pair.values[@"remoteCandidateId"];
          if (!local || !remote)
              continue;
          NSString *l = (NSString *)report.statistics[local].values[@"candidateType"],
                   *r = (NSString *)report.statistics[remote].values[@"candidateType"];
          if (!l || !r)
              continue;
          result->first = l.UTF8String;
          result->second = r.UTF8String;
          break;
      }
      *done = true;
    }];
    t::require(wait([&] { return done->load(); }));
    return *result;
}
[[maybe_unused]] static bool selected(RTCPeerConnection *pc, NSString *kind) {
    auto [local, remote] = selectedTypes(pc);
    return local == kind.UTF8String && remote == kind.UTF8String;
}
