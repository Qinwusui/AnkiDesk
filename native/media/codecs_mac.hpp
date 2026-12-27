#pragma once
#import "RTCDefaultVideoEncoderFactory.h"
#import "RTCDefaultVideoDecoderFactory.h"
#import "RTCVideoCodecInfo.h"
// Keep single-format diagnostics and mobile preferences separate from the
// desktop factory. Its final allowlist is applied to the verified transceiver.
static NSArray<RTCVideoCodecInfo *> *matching(NSArray<RTCVideoCodecInfo *> *items, NSString *name,
                                              NSString *levelID = @"28") {
    NSMutableArray *result = [NSMutableArray new];
    for (RTCVideoCodecInfo *item in items)
        if ([item.name caseInsensitiveCompare:name] == NSOrderedSame) {
            if ([name isEqual:@"H264"]) {
                // A full 1920 x 1080 frame at 30 Hz requires level 4.0.
                // Keep profile and constraint flags; negotiate the frame-size level explicitly.
                NSMutableDictionary *parameters = [item.parameters mutableCopy];
                NSString *level = parameters[@"profile-level-id"];
                if (level.length != 6)
                    continue;
                parameters[@"profile-level-id"] =
                    [[level substringToIndex:4] stringByAppendingString:levelID];
                [result addObject:[[RTCVideoCodecInfo alloc] initWithName:item.name parameters:parameters]];
            } else
                [result addObject:item];
        }
    if ([name isEqual:@"desktop"]) {
        for (NSString *codec in @[ @"H264", @"H265", @"VP8", @"AV1" ])
            [result addObjectsFromArray:matching(items, codec, levelID)];
    }
    if ([name isEqual:@"H264+VP8"]) {
        [result addObjectsFromArray:matching(items, @"H264", levelID)];
        [result addObjectsFromArray:matching(items, @"VP8")];
    }
    return result;
}
#import "RTCVideoEncoder.h"
#include <atomic>
#include "codec_health.hpp"
#include <modules/video_coding/include/video_error_codes.h>
#ifdef AD_DESKTOP_AV1
#include "av1_mac.hpp"
#endif
// Software implementations can be opaque native adapters. Only wrap the
// public VideoToolbox and our own libaom implementations, never a native handle.
@interface CodecObserver : NSObject
@property(nonatomic, copy) void (^status)(NSInteger, BOOL);
- (NSInteger)observe:(NSInteger)result start:(BOOL)start;
@end
@implementation CodecObserver
- (NSInteger)observe:(NSInteger)result start:(BOOL)start {
    if (self.status)
        self.status(result, start);
    return result;
}
@end
// Use the public encoder protocol so a path recovery forces a fresh reference
// frame without replacing the negotiated track, capture source, or DTLS peer.
@interface RefreshEncoder : CodecObserver <RTCVideoEncoder> {
  @public
    std::atomic_bool refresh;
}
@property(nonatomic, strong) id<RTCVideoEncoder> base;
@end
@implementation RefreshEncoder
- (void)setCallback:(RTCVideoEncoderCallback)callback {
    [self.base setCallback:callback];
}
- (NSInteger)startEncodeWithSettings:(RTCVideoEncoderSettings *)settings numberOfCores:(int)n {
    return [self observe:[self.base startEncodeWithSettings:settings numberOfCores:n] start:YES];
}
- (NSInteger)releaseEncoder {
    return [self.base releaseEncoder];
}
- (NSInteger)encode:(RTCVideoFrame *)frame
    codecSpecificInfo:(id<RTCCodecSpecificInfo>)info
           frameTypes:(NSArray<NSNumber *> *)types {
    if (refresh.exchange(false))
        types = @[ @(RTCFrameTypeVideoFrameKey) ];
#ifdef AD_PATTERN_ONLY
    if (self.status && unlink("fixture-encoder-fault") == 0)
        return [self observe:WEBRTC_VIDEO_CODEC_ERROR start:NO];
    if (self.status && unlink("fixture-encoder-fatal") == 0)
        return [self observe:WEBRTC_VIDEO_CODEC_ENCODER_FAILURE start:NO];
#endif
    return [self observe:[self.base encode:frame codecSpecificInfo:info frameTypes:types] start:NO];
}
- (int)setBitrate:(uint32_t)bitrate framerate:(uint32_t)fps {
    return [self.base setBitrate:bitrate framerate:fps];
}
- (NSString *)implementationName {
    return self.base.implementationName;
}
- (RTCVideoEncoderQpThresholds *)scalingSettings {
    return self.base.scalingSettings;
}
- (NSInteger)resolutionAlignment {
    return self.base.resolutionAlignment;
}
- (BOOL)applyAlignmentToAllSimulcastLayers {
    return self.base.applyAlignmentToAllSimulcastLayers;
}
- (BOOL)supportsNativeHandle {
    return self.base.supportsNativeHandle;
}
@end
@interface FormatEncoder : RTCDefaultVideoEncoderFactory
// A peer can have several independently active display encoders. Do not
// retain a retired codec just to force the next keyframe after recovery.
@property(nonatomic, strong) NSHashTable<RefreshEncoder *> *liveEncoders;
- (void)requestRefresh;
@property(nonatomic, copy) NSString *formatName;
@property(nonatomic, copy) NSString *levelID;
@property(nonatomic, copy) void (^status)(NSString *, NSInteger, BOOL);
@end
@implementation FormatEncoder
- (id<RTCVideoEncoder>)createEncoder:(RTCVideoCodecInfo *)info {
    bool desktopAv1 = false;
#ifdef AD_DESKTOP_AV1
    desktopAv1 = [self.formatName isEqual:@"desktop"] && [info.name isEqual:@"AV1"];
    id<RTCVideoEncoder> impl = desktopAv1 ? [ADDesktopAV1 new] : [super createEncoder:info];
#else
    auto impl = [super createEncoder:info];
#endif
    if (!impl && self.status)
        self.status(info.name, WEBRTC_VIDEO_CODEC_UNINITIALIZED, YES);
    if (!impl || (!desktopAv1 && ![info.name isEqual:@"H264"] && ![info.name isEqual:@"H265"]))
        return impl;
    auto wrapper = [RefreshEncoder new];
    wrapper.base = impl;
    auto report = self.status;
    auto format = info.name;
    if (report)
        wrapper.status = ^(NSInteger result, BOOL start) {
          report(format, result, start);
        };
    @synchronized(self) {
        if (!self.liveEncoders)
            self.liveEncoders = [NSHashTable weakObjectsHashTable];
        [self.liveEncoders addObject:wrapper];
    }
    return wrapper;
}
- (void)requestRefresh {
    @synchronized(self) {
        for (RefreshEncoder *active in self.liveEncoders.allObjects)
            active->refresh = true;
    }
}

- (NSArray<RTCVideoCodecInfo *> *)supportedCodecs {
    return matching([super supportedCodecs], self.formatName, self.levelID ?: @"28");
}
- (NSArray<RTCVideoCodecInfo *> *)implementations {
    return self.supportedCodecs;
}
@end
#import "RTCVideoDecoder.h"
#include "decoded_rotation.hpp"
// WebRTC may continue pacing the pre-outage render queue for several seconds
// after a TLS stream catches up. Keep WebRTC's normal feedback and decoding,
// but allow the Viewer to present the newest decoded VideoToolbox buffer directly.
@interface LatestDecoder : CodecObserver <RTCVideoDecoder> {
    ad::display::DecodedRotation rotations;
}
@property(nonatomic, strong) id<RTCVideoDecoder> base;
@property(nonatomic, copy) void (^present)(RTCVideoFrame *, RTCVideoRotation);
@end
@implementation LatestDecoder
- (void)setCallback:(RTCVideoDecoderCallback)callback {
    auto present = self.present;
    if (!callback) {
        [self.base setCallback:callback];
        return;
    }
    __weak LatestDecoder *owner = self;
    [self.base setCallback:^(RTCVideoFrame *frame) {
      @autoreleasepool {
          LatestDecoder *decoder = owner;
          auto rotation = frame && decoder ? decoder->rotations.take(uint32_t(frame.timeStamp)) : std::nullopt;
          callback(frame);
          if (rotation && present)
              present(frame, RTCVideoRotation(*rotation));
      }
    }];
}
- (NSInteger)startDecodeWithNumberOfCores:(int)n {
    return [self observe:[self.base startDecodeWithNumberOfCores:n] start:YES];
}
- (NSInteger)releaseDecoder {
    return [self.base releaseDecoder];
}
- (NSInteger)decode:(RTCEncodedImage *)frame
        missingFrames:(BOOL)missing
    codecSpecificInfo:(id<RTCCodecSpecificInfo>)info
         renderTimeMs:(int64_t)time {
#ifdef AD_PATTERN_ONLY
    if (self.status && unlink("fixture-decoder-fault") == 0)
        return [self observe:WEBRTC_VIDEO_CODEC_FALLBACK_SOFTWARE start:NO];
    if (self.status && unlink("fixture-decoder-transient") == 0)
        return [self observe:WEBRTC_VIDEO_CODEC_ERROR start:NO];
#endif
    rotations.remember(frame.timeStamp, int(frame.rotation));
    auto result = [self.base decode:frame missingFrames:missing codecSpecificInfo:info renderTimeMs:time];
    return [self observe:result start:NO];
}
- (NSString *)implementationName {
    return self.base.implementationName;
}
@end
@interface FormatDecoder : RTCDefaultVideoDecoderFactory
@property(nonatomic, copy) void (^present)(RTCVideoFrame *, RTCVideoRotation);
@property(nonatomic, copy) NSString *formatName;
@property(nonatomic, copy) NSString *levelID;
@property(nonatomic, copy) void (^status)(NSString *, NSInteger, BOOL);
@end
@implementation FormatDecoder
- (id<RTCVideoDecoder>)createDecoder:(RTCVideoCodecInfo *)info {
    auto impl = [super createDecoder:info];
    if (!impl && self.status)
        self.status(info.name, WEBRTC_VIDEO_CODEC_UNINITIALIZED, YES);
    if (!impl || !self.present || (![info.name isEqual:@"H264"] && ![info.name isEqual:@"H265"]))
        return impl;
    auto wrapper = [LatestDecoder new];
    wrapper.base = impl;
    auto report = self.status;
    auto format = info.name;
    if (report)
        wrapper.status = ^(NSInteger result, BOOL start) {
          report(format, result, start);
        };
    wrapper.present = self.present;
    return wrapper;
}
- (NSArray<RTCVideoCodecInfo *> *)supportedCodecs {
    return matching([super supportedCodecs], self.formatName, self.levelID ?: @"28");
}
@end
