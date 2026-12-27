#pragma once
// The macOS hardware paths receive native NV12 buffers with IOSurface backing.
// A pool allows frames to remain in flight without mutating a submitted frame.
struct ProbePattern {
    CVPixelBufferPoolRef pool = nullptr;
    bool textured = false;
#if defined(AD_DISPLAY_PROBE) || defined(AD_PATTERN_ONLY)
    int display = -1;
#endif
    int width, height;
    explicit ProbePattern(int w = 1920, int h = 1080) : width(w), height(h) {
        NSDictionary *attrs = @{
            (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
            (id)kCVPixelBufferWidthKey : @(width),
            (id)kCVPixelBufferHeightKey : @(height),
            (id)kCVPixelBufferMetalCompatibilityKey : @YES,
            (id)kCVPixelBufferIOSurfacePropertiesKey : @{}
        };
        CVPixelBufferPoolCreate(nullptr, nullptr, (__bridge CFDictionaryRef)attrs, &pool);
    }
    ~ProbePattern() {
        if (pool)
            CVPixelBufferPoolRelease(pool);
    }
    bool feed(RTCVideoCapturer *capture, int i, RTCVideoRotation rotation = RTCVideoRotation_0) {
        @autoreleasepool {
            CVPixelBufferRef raw = nullptr;
            NSDictionary *limits = @{(id)kCVPixelBufferPoolAllocationThresholdKey : @12};
            if (!pool || CVPixelBufferPoolCreatePixelBufferWithAuxAttributes(
                             nullptr, pool, (__bridge CFDictionaryRef)limits, &raw) != kCVReturnSuccess)
                return false;
            if (CVPixelBufferLockBaseAddress(raw, 0) != kCVReturnSuccess) {
                CVPixelBufferRelease(raw);
                return false;
            }
            auto base = static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(raw, 0));
            auto stride = CVPixelBufferGetBytesPerRowOfPlane(raw, 0);
            memset(base, 106, stride * height);
            memset(CVPixelBufferGetBaseAddressOfPlane(raw, 1), 128,
                   CVPixelBufferGetBytesPerRowOfPlane(raw, 1) * (height / 2));
            for (int y = 0; y < height; ++y) {
                auto row = base + y * stride;
                memset(row + 128 + (i * 12) % (width - 400), 182, 210);
                if (textured && y > 128 && y < height - 100) {
                    // A moving high-contrast grid exercises multi-packet frames too.
                    for (int x = 400; x < width - 128; x += 16) {
                        int cell = ((x >> 4) * 23 + (y >> 4) * 37 + i * 7) % 157;
                        memset(row + x, 46 + cell, 14);
                    }
                }
                if (y < 80) {
                    memset(row, 48 + 16 * (i % 10), 80);
#if defined(AD_DISPLAY_PROBE) || defined(AD_PATTERN_ONLY)
                    if (display >= 0)
                        memset(row + 560, 40 + 72 * display, 64);
#endif
                    // Header and complementary 12-bit frame counter: a decoded
                    // duplicate or an unreadable marker never earns a new frame.
                    memset(row + 80, 225, 32);
                    memset(row + 112, 28, 32);
                    for (int bit = 0; bit < 12; bit++) {
                        bool set = (i & (1 << bit)) != 0;
                        memset(row + 160 + bit * 32, set ? 225 : 28, 16);
                        memset(row + 176 + bit * 32, set ? 28 : 225, 16);
                    }
                }
            }
            CVPixelBufferUnlockBaseAddress(raw, 0);
            auto buf = [[RTCCVPixelBuffer alloc] initWithPixelBuffer:raw];
            CVPixelBufferRelease(raw);
            auto frame = [[RTCVideoFrame alloc] initWithBuffer:buf
                                                      rotation:rotation
                                                   timeStampNs:int64_t(now() * 1e9)];
            [capture.delegate capturer:capture didCaptureVideoFrame:frame];
            return true;
        }
    }
};
