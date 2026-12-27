#pragma once
#import "RTCI420Buffer.h"
#import "RTCVideoEncoder.h"
#include <modules/video_coding/include/video_error_codes.h>
#include "av1_encoder.hpp"
@interface ADAV1Info : NSObject <RTCCodecSpecificInfo>
@end
@implementation ADAV1Info
@end
@interface ADDesktopAV1 : NSObject <RTCVideoEncoder> {
    ad::media::DesktopAv1 codec;
    RTCVideoEncoderCallback callback;
    bool invalidRate;
    uint32_t maximumRate;
}
@end
@implementation ADDesktopAV1
- (void)setCallback:(RTCVideoEncoderCallback)value {
    callback = [value copy];
}
- (NSInteger)startEncodeWithSettings:(RTCVideoEncoderSettings *)settings numberOfCores:(int)n {
    invalidRate = false;
    maximumRate = settings.maxFramerate;
    bool ok = codec.start(settings.width, settings.height, std::max(n, 1), settings.startBitrate,
                          settings.maxFramerate, settings.qpMax);
    return ok ? WEBRTC_VIDEO_CODEC_OK : WEBRTC_VIDEO_CODEC_ERROR;
}
- (NSInteger)releaseEncoder {
    codec.stop();
    callback = nil;
    return WEBRTC_VIDEO_CODEC_OK;
}
- (int)setBitrate:(uint32_t)bitrate framerate:(uint32_t)fps {
    // WebRTC supplies an observed frame rate. A short sampling interval
    // can report >60 even with a 60 fps source; keep the negotiated ceiling.
    if (!codec.rate(bitrate, std::min(fps, maximumRate)))
        invalidRate = true;
    return invalidRate ? WEBRTC_VIDEO_CODEC_ERROR : WEBRTC_VIDEO_CODEC_OK;
}
- (NSInteger)encode:(RTCVideoFrame *)frame
    codecSpecificInfo:(id<RTCCodecSpecificInfo>)info
           frameTypes:(NSArray<NSNumber *> *)types {
    @autoreleasepool {
        if (invalidRate)
            return WEBRTC_VIDEO_CODEC_ERROR;
        if (codec.suspended())
            return WEBRTC_VIDEO_CODEC_NO_OUTPUT;
        id<RTCI420Buffer> image = [frame.buffer toI420];
        if (!image || !callback || image.width != frame.width || image.height != frame.height ||
            image.chromaWidth != image.width / 2 || image.chromaHeight != image.height / 2)
            return WEBRTC_VIDEO_CODEC_UNINITIALIZED;
        bool key = [types containsObject:@(RTCFrameTypeVideoFrameKey)];
        bool delivered = false;
        bool accepted = codec.encode(
            image.width, image.height, {image.dataY, image.strideY}, {image.dataU, image.strideU},
            {image.dataV, image.strideV}, key, [&](auto bytes, bool refresh, int qp) {
                RTCEncodedImage *out = [RTCEncodedImage new];
                out.buffer = [NSData dataWithBytes:bytes.data() length:bytes.size()];
                out.encodedWidth = image.width;
                out.encodedHeight = image.height;
                out.timeStamp = frame.timeStamp;
                out.captureTimeMs = frame.timeStampNs / 1000000;
                out.rotation = frame.rotation;
                out.frameType = refresh ? RTCFrameTypeVideoFrameKey : RTCFrameTypeVideoFrameDelta;
                out.contentType = RTCVideoContentTypeScreenshare;
                out.qp = @(qp);
                delivered = callback(out, [ADAV1Info new]);
                return true;
            });
        // A downstream transport drop must not trigger codec recovery.
        if (!accepted)
            return WEBRTC_VIDEO_CODEC_ERROR;
        return delivered ? WEBRTC_VIDEO_CODEC_OK : WEBRTC_VIDEO_CODEC_NO_OUTPUT;
    }
}
- (NSString *)implementationName {
    return @"libaom";
}
- (RTCVideoEncoderQpThresholds *)scalingSettings {
    return nil;
}
- (NSInteger)resolutionAlignment {
    return 2;
}
- (BOOL)applyAlignmentToAllSimulcastLayers {
    return NO;
}
- (BOOL)supportsNativeHandle {
    return NO;
}
@end
