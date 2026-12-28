#pragma once
#import "RTCRtpTransceiver.h"
#include "../session/display_tracks.hpp"
#include "../session/relay_budget.hpp"

// Create only the exact send-only track slots in the local grant. Detaching a
// source keeps its negotiated MID alive, without keeping its capturer or
// encoder running. It never creates another peer connection or input path.
class DisplaySender {
    const ad::control::DisplayTracks &permission;
    RTCRtpSender *sender = nil;
    RTCVideoSource *source = nil;
    RTCVideoCapturer *capture = nil;
    NSString *name = nil;
    unsigned width = 0, height = 0, maxKbps = 0;
    unsigned currentWidth = 0, currentHeight = 0, ceiling = 0;
    void attach(RTCPeerConnectionFactory *factory) {
        ad::auth::require(!source && !capture);
        source = [factory videoSourceForScreenCast:YES];
        [source adaptOutputFormatToWidth:width height:height fps:30];
        capture = [[RTCVideoCapturer alloc] initWithDelegate:source];
        ad::auth::require(source && capture);
    }

  public:
    DisplaySender(RTCPeerConnectionFactory *factory, RTCPeerConnection *pc,
                  const ad::control::DisplayTracks &grant, unsigned index, unsigned w, unsigned h, unsigned ceilingKbps = 0)
        : permission(grant), width(w), height(h), maxKbps(ceilingKbps) {
        ad::auth::require(w >= 16 && h >= 16 && w <= 3840 && h <= 2160 && !((w | h) & 1));
        name = [NSString stringWithUTF8String:grant.id(index).c_str()];
        auto tx = [RTCRtpTransceiverInit new];
        tx.direction = RTCRtpTransceiverDirectionSendOnly;
        tx.streamIds = @[ @"screen" ];
        // A track gives the initial SDP its stable msid. No capturer is
        // connected and no frame can be produced before explicit activation.
        auto empty = [factory videoSourceForScreenCast:YES];
        auto track = [factory videoTrackWithSource:empty trackId:name];
        sender = [pc addTransceiverWithTrack:track init:tx].sender;
        ad::auth::require(sender != nil);
    }
    DisplaySender(const DisplaySender &) = delete;
    DisplaySender &operator=(const DisplaySender &) = delete;
    void setActive(RTCPeerConnectionFactory *factory, bool enabled) {
        ad::auth::require(permission.ready());
        if (enabled && !capture) {
            attach(factory);
            sender.track = [factory videoTrackWithSource:source trackId:name];
            ad::auth::require([sender.track.trackId isEqualToString:name]);
            currentWidth = currentHeight = ceiling = 0;
            configure(width, height, 0);
        } else if (!enabled && sender.track) {
            sender.track = nil;
            capture = nil;
            source = nil;
            ad::auth::require(sender.track == nil);
        }
    }
    void configure(unsigned w, unsigned h, unsigned kbps) {
        ad::auth::require(source && capture && w <= width && h <= height && kbps <= 8000);
        kbps = ad::control::capVideoKbps(kbps, maxKbps);
        if (currentWidth == w && currentHeight == h && ceiling == kbps)
            return;
        currentWidth = w;
        currentHeight = h;
        ceiling = kbps;
        [source adaptOutputFormatToWidth:w height:h fps:30];
        auto params = sender.parameters;
        params.degradationPreference = @(RTCDegradationPreferenceMaintainFramerateAndResolution);
        ad::auth::require(params.encodings.count == 1);
        for (RTCRtpEncodingParameters *layer in params.encodings) {
            layer.maxFramerate = @30;
            layer.minBitrateBps = kbps ? @(std::min(850u, kbps / 2) * 1000) : @2000000;
            layer.maxBitrateBps = kbps ? @(kbps * 1000) : @8000000;
            layer.numTemporalLayers = @1;
        }
        sender.parameters = params;
    }
    RTCRtpSender *transport() const { return sender; }
    RTCVideoCapturer *capturer() const { return capture; }
};

// Native WebRTC may assign local UUIDs to the received tracks. Bind the
// receiver by its verified MID, not by callback order or a local trackId.
static RTCRtpReceiver *displayTransport(RTCPeerConnection *viewer, const ad::control::DisplayTracks &grant,
                                        unsigned index) {
    NSString *expected = [NSString stringWithUTF8String:grant.mid(index).c_str()];
    RTCRtpReceiver *result = nil;
    for (RTCRtpTransceiver *tx in viewer.transceivers) {
        if (![tx.mid isEqualToString:expected])
            continue;
        auto track = tx.receiver.track;
        ad::auth::require(!result && [track isKindOfClass:RTCVideoTrack.class]);
        result = tx.receiver;
    }
    ad::auth::require(result != nil);
    return result;
}

static RTCVideoTrack *displayReceiver(RTCPeerConnection *viewer, const ad::control::DisplayTracks &grant,
                                      unsigned index) {
    return (RTCVideoTrack *)displayTransport(viewer, grant, index).track;
}
