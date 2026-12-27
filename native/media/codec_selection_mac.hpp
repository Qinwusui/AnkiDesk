#pragma once
#import <VideoToolbox/VideoToolbox.h>
#import "RTCMediaStreamTrack.h"
#import "RTCRtpCapabilities.h"
#import "RTCRtpCodecCapability.h"
#import "RTCRtpTransceiver.h"
#include "../session/video_codecs.hpp"

namespace ad::macVideo {
namespace video = ad::control::video;
inline unsigned format(NSString *name) {
    auto upper = name.uppercaseString;
    if ([upper isEqual:@"H264"])
        return video::avc;
    if ([upper isEqual:@"H265"])
        return video::hevc;
    if ([upper isEqual:@"VP8"])
        return video::vp8;
    if ([upper isEqual:@"AV1"])
        return video::av1;
    return 0;
}
inline video::Capabilities capabilities(RTCPeerConnectionFactory *factory, bool host) {
    // This WebRTC SDK dispatches media kinds by the exported NSString identity.
    auto caps = host ? [factory rtpSenderCapabilitiesForKind:kRTCMediaStreamTrackKindVideo]
                     : [factory rtpReceiverCapabilitiesForKind:kRTCMediaStreamTrackKindVideo];
    unsigned mask = 0, hardware = 0;
    for (RTCRtpCodecCapability *item in caps.codecs) {
        if (item.clockRate.unsignedIntValue == 90000 && [item.kind isEqual:kRTCMediaStreamTrackKindVideo])
            mask |= video::bit(format(item.name));
    }
    // VideoToolbox advertising a device is a direction-specific capability,
    // not proof that this stream got an accelerated encoder or decoder.
    if (host) {
        CFArrayRef list = nullptr;
        if (VTCopyVideoEncoderList(nullptr, &list) == noErr && list) {
            for (NSDictionary *entry in (__bridge NSArray *)list) {
                if (![entry[(__bridge NSString *)kVTVideoEncoderList_IsHardwareAccelerated] boolValue])
                    continue;
                auto type = [entry[(__bridge NSString *)kVTVideoEncoderList_CodecType] unsignedIntValue];
                if (type == kCMVideoCodecType_H264)
                    hardware |= video::bit(video::avc);
                if (type == kCMVideoCodecType_HEVC)
                    hardware |= video::bit(video::hevc);
            }
        }
        if (list)
            CFRelease(list);
    } else {
        if (VTIsHardwareDecodeSupported(kCMVideoCodecType_H264))
            hardware |= video::bit(video::avc);
        if (VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC))
            hardware |= video::bit(video::hevc);
    }
    return {mask, hardware & mask};
}
// Use the transceiver API after both agents have authenticated their capability
// sets. Never edit the fingerprint, media direction, MID or track association.
inline void configure(RTCPeerConnectionFactory *factory, RTCRtpTransceiver *tx, unsigned selected) {
    auto capabilities = [factory rtpSenderCapabilitiesForKind:kRTCMediaStreamTrackKindVideo];
    NSMutableArray *allowed = [NSMutableArray array];
    for (RTCRtpCodecCapability *entry in capabilities.codecs)
        if (format(entry.name) == selected && [entry.kind isEqual:kRTCMediaStreamTrackKindVideo])
            [allowed addObject:entry];
    auth::require(allowed.count > 0);
    // Low-motion HEVC stalls with RTX on this SDK. Keep NACK feedback;
    // omit retransmission codecs only for that one primary format.
    for (RTCRtpCodecCapability *entry in capabilities.codecs) {
        auto name = entry.name.lowercaseString;
        if (([name isEqual:@"rtx"] && selected != video::hevc) || [name isEqual:@"red"] ||
            [name isEqual:@"ulpfec"])
            [allowed addObject:entry];
    }
    NSError *error = nil;
    auth::require([tx setCodecPreferences:allowed error:&error] && !error);
}
} // namespace ad::macVideo
