#import <Foundation/Foundation.h>
#import "RTCPeerConnectionFactory.h"
#import "RTCPeerConnection.h"
#import "RTCConfiguration.h"
#import "RTCMediaConstraints.h"
#import "RTCIceServer.h"
#import "RTCDefaultVideoEncoderFactory.h"
#import "RTCDefaultVideoDecoderFactory.h"
#import "RTCVideoSource.h"
#import "RTCVideoTrack.h"
#import "RTCRtpTransceiver.h"
#import "RTCRtpSender.h"
#import "RTCRtpParameters.h"
#import "RTCRtpEncodingParameters.h"
#include "../session/control.hpp"
#include "../media/relay_video_mac.hpp"
#include <atomic>
#include <cassert>
#include <iostream>

static void waitFor(std::atomic_int &done) {
    auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!done && std::chrono::steady_clock::now() < until)
        [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.005]];
    assert(done == 1);
}
static RTCSessionDescription *local(RTCPeerConnection *pc, RTCMediaConstraints *constraints, bool offer) {
    __block RTCSessionDescription *result = nil;
    std::atomic_int done{0};
    auto flag = &done;
    auto generated = ^(RTCSessionDescription *description, NSError *error) {
        result = description;
        if (error || !description) { *flag = -1; return; }
        [pc setLocalDescription:description completionHandler:^(NSError *error) { *flag = error ? -1 : 1; }];
    };
    if (offer) [pc offerForConstraints:constraints completionHandler:generated];
    else [pc answerForConstraints:constraints completionHandler:generated];
    waitFor(done);
    return result;
}
static void remote(RTCPeerConnection *pc, RTCSessionDescription *description) {
    std::atomic_int done{0};
    auto flag = &done;
    [pc setRemoteDescription:description completionHandler:^(NSError *error) { *flag = error ? -1 : 1; }];
    waitFor(done);
}
int main() {
    @autoreleasepool {
        auto factory = [[RTCPeerConnectionFactory alloc] initWithEncoderFactory:[RTCDefaultVideoEncoderFactory new]
                                                               decoderFactory:[RTCDefaultVideoDecoderFactory new]];
        auto constraints = [[RTCMediaConstraints alloc] initWithMandatoryConstraints:nil optionalConstraints:nil];
        for (unsigned count : {1u, 2u, 3u}) {
            auto cfg = [RTCConfiguration new];
            cfg.sdpSemantics = RTCSdpSemanticsUnifiedPlan;
            auto host = [factory peerConnectionWithConfiguration:cfg constraints:constraints delegate:nil];
            auto viewer = [factory peerConnectionWithConfiguration:cfg constraints:constraints delegate:nil];
            for (unsigned slot = 0; slot < count; ++slot) {
                auto source = [factory videoSourceForScreenCast:YES];
                auto track = [factory videoTrackWithSource:source trackId:[NSString stringWithFormat:@"screen%u", slot]];
                auto tx = [RTCRtpTransceiverInit new];
                tx.direction = RTCRtpTransceiverDirectionSendOnly;
                [host addTransceiverWithTrack:track init:tx];
            }
            for (unsigned generation = 0; generation < 3; ++generation) {
                if (generation) {
                    auto next = host.configuration;
                    next.iceServers = @[ [[RTCIceServer alloc] initWithURLStrings:@[ @"turn:127.0.0.1:9?transport=udp" ]
                                                                       username:[NSString stringWithFormat:@"rotation%u", generation]
                                                                     credential:@"fixture"] ];
                    assert([host setConfiguration:next]);
                    [host restartIce];
                }
                remote(viewer, local(host, constraints, true));
                remote(host, local(viewer, constraints, false));
                capRelayVideo(host, true);
                unsigned total = 0;
                for (RTCRtpTransceiver *tx in host.transceivers) {
                    auto params = tx.sender.parameters;
                    assert(params.encodings.count == 1);
                    for (RTCRtpEncodingParameters *layer in params.encodings) {
                        assert(layer.maxBitrateBps && layer.maxBitrateBps.unsignedIntValue <= 5000000 / count);
                        total += layer.maxBitrateBps.unsignedIntValue;
                    }
                }
                assert(total <= 5000000);
            }
            [host close]; [viewer close];
        }
        std::cout << "PASS native macOS sender aggregate limits through two credential/SDP rotations for 1/2/3 tracks\n";
    }
}
