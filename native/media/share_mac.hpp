#pragma once
#import <AppKit/AppKit.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import "RTCVideoSource.h"
#import "sdk/objc/components/video_frame_buffer/RTCCVPixelBuffer.h"

#include <atomic>
#include <chrono>
#include <vector>

// One Host per session. A callback must not retain or call an object that
// might be tearing down. Reconfiguration invalidates the existing selection.
static std::atomic_bool displayChanged{false};
static void invalidateSelection(CGDirectDisplayID, CGDisplayChangeSummaryFlags, void *) {
    displayChanged.store(true);
}

// Direct ScreenCaptureKit display capture without a mandatory picker dialog.
// Screen Recording permission is requested once through macOS TCC.
@interface LocalShare : NSObject <SCStreamOutput, SCStreamDelegate>
@property(atomic, strong, readwrite) SCContentFilter *selection;
@property(atomic, assign) CGDirectDisplayID displayID;
@property(atomic, assign) CGRect displayBounds;
@property(atomic, assign) double displayScale;
@property(atomic, strong) SCStream *stream;
@property(atomic, strong) RTCVideoCapturer *capturer;
@property(atomic, assign) BOOL stopped;
@property(nonatomic, assign) BOOL monitoring;
@property(atomic, assign) BOOL started;
@property(atomic, assign) BOOL submitted, suspended;
@property(nonatomic, assign) unsigned captureWidth, captureHeight, appliedFps;
@property(atomic, assign) BOOL updating;
+ (unsigned)activeDisplayCount;
+ (NSArray<LocalShare *> *)selectDisplays:(unsigned)maxCount
                                     pump:(void (^)(void))pumpBlock
                         permissionDenied:(BOOL *)denied;
- (BOOL)validSelection;
- (void)beginMonitoring;
- (void)updateRate:(unsigned)fps width:(unsigned)width height:(unsigned)height;
- (void)releaseStream;
- (void)freeze:(BOOL)value;
- (void)start:(RTCVideoCapturer *)capture width:(unsigned)width height:(unsigned)height fps:(unsigned)fps;
- (void)end;
@end

@implementation LocalShare
+ (unsigned)activeDisplayCount {
    uint32_t count = 0;
    if (CGGetActiveDisplayList(0, nullptr, &count) != kCGErrorSuccess || !count)
        return 1;
    std::vector<CGDirectDisplayID> ids(count);
    if (CGGetActiveDisplayList(count, ids.data(), &count) != kCGErrorSuccess || !count)
        return 1;
    unsigned usable = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (CGDisplayIsActive(ids[i]) && !CGDisplayIsInMirrorSet(ids[i]))
            ++usable;
    }
    if (usable < 1)
        return 1;
    return usable > 3 ? 3 : usable;
}
+ (NSArray<LocalShare *> *)selectDisplays:(unsigned)maxCount
                                     pump:(void (^)(void))pumpBlock
                         permissionDenied:(BOOL *)denied {
    if (denied)
        *denied = NO;
    if (!maxCount)
        return @[];
    if (maxCount > 3)
        maxCount = 3;
    if (!CGPreflightScreenCaptureAccess()) {
        CGRequestScreenCaptureAccess();
        if (denied)
            *denied = YES;
        return nil;
    }
    displayChanged.store(false);
    auto done = std::make_shared<std::atomic_bool>(false);
    auto failed = std::make_shared<std::atomic_bool>(false);
    __block NSArray<SCDisplay *> *found = nil;
    [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                              onScreenWindowsOnly:YES
                                                completionHandler:^(SCShareableContent *content, NSError *error) {
                                                  if (error || !content || !content.displays.count) {
                                                      failed->store(true);
                                                  } else {
                                                      found = [content.displays copy];
                                                  }
                                                  done->store(true);
                                                }];
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!done->load() && std::chrono::steady_clock::now() < deadline) {
        if (pumpBlock)
            pumpBlock();
        else
            [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.005]];
    }
    if (!done->load() || failed->load() || !found.count)
        return nil;
    const CGDirectDisplayID mainID = CGMainDisplayID();
    NSMutableArray<SCDisplay *> *usable = [NSMutableArray new];
    for (SCDisplay *display in found) {
        const CGDirectDisplayID id = display.displayID;
        if (!id || !CGDisplayIsActive(id) || CGDisplayIsInMirrorSet(id))
            continue;
        [usable addObject:display];
    }
    if (!usable.count)
        return nil;
    [usable sortUsingComparator:^NSComparisonResult(SCDisplay *a, SCDisplay *b) {
      if (a.displayID == mainID && b.displayID != mainID)
          return NSOrderedAscending;
      if (b.displayID == mainID && a.displayID != mainID)
          return NSOrderedDescending;
      return a.displayID < b.displayID ? NSOrderedAscending : NSOrderedDescending;
    }];
    NSMutableArray<LocalShare *> *result = [NSMutableArray new];
    for (SCDisplay *display in usable) {
        if (result.count >= maxCount)
            break;
        CGRect bounds = CGDisplayBounds(display.displayID);
        if (CGRectIsEmpty(bounds) || CGRectIsInfinite(bounds))
            continue;
        auto filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]];
        if (!filter)
            continue;
        double scale = 1.0;
        if (@available(macOS 14.0, *))
            scale = filter.pointPixelScale;
        if (scale < 1.0) {
            for (NSScreen *screen in NSScreen.screens) {
                NSNumber *num = screen.deviceDescription[@"NSScreenNumber"];
                if (num && num.unsignedIntValue == display.displayID) {
                    scale = screen.backingScaleFactor;
                    break;
                }
            }
        }
        if (scale < 1.0)
            scale = 1.0;
        auto share = [LocalShare new];
        share.selection = filter;
        share.displayID = display.displayID;
        share.displayBounds = bounds;
        share.displayScale = scale;
        if (result.count == 0)
            [share beginMonitoring];
        [result addObject:share];
    }
    return result;
}
- (void)beginMonitoring {
    if (self.monitoring)
        return;
    displayChanged.store(false);
    self.monitoring =
        CGDisplayRegisterReconfigurationCallback(invalidateSelection, nullptr) == kCGErrorSuccess;
    if (!self.monitoring)
        self.stopped = YES;
}
- (BOOL)validSelection {
    return !self.stopped && !displayChanged.load();
}
- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    if (stream == self.stream)
        self.stopped = YES;
}
- (SCStreamConfiguration *)configuration:(unsigned)fps {
    auto width = self.captureWidth, height = self.captureHeight;
    auto config = [SCStreamConfiguration new];
    config.width = width;
    config.height = height;
    config.pixelFormat = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    config.minimumFrameInterval = CMTimeMake(1, fps);
    config.queueDepth = 3;
    config.showsCursor = YES;
    config.capturesAudio = NO;
    if (@available(macOS 15.0, *))
        config.captureMicrophone = NO;
    return config;
}
- (void)updateRate:(unsigned)fps width:(unsigned)width height:(unsigned)height {
    if (![self validSelection] || !self.started || self.updating ||
        (self.appliedFps == fps && self.captureWidth == width && self.captureHeight == height))
        return;
    self.updating = YES;
    self.captureWidth = width;
    self.captureHeight = height;
    self.appliedFps = fps;
    auto stream = self.stream;
    [stream updateConfiguration:[self configuration:fps]
              completionHandler:^(NSError *error) {
                @synchronized(self) {
                    if (stream != self.stream)
                        return;
                    if (error)
                        self.stopped = YES;
                    self.updating = NO;
                }
              }];
}
- (void)start:(RTCVideoCapturer *)capture width:(unsigned)width height:(unsigned)height fps:(unsigned)fps {
    if (![self validSelection] || !self.selection || self.stream) {
        self.stopped = YES;
        return;
    }
    self.captureWidth = width;
    self.captureHeight = height;
    self.appliedFps = fps;
    auto config = [self configuration:fps];
    auto stream = [[SCStream alloc] initWithFilter:self.selection configuration:config delegate:self];
    auto queue = dispatch_queue_create("io.github.ankidesk.share.frames", DISPATCH_QUEUE_SERIAL);
    if (![stream addStreamOutput:self type:SCStreamOutputTypeScreen sampleHandlerQueue:queue error:nullptr]) {
        self.stopped = YES;
        return;
    }
    self.capturer = capture;
    self.stream = stream;
    [stream startCaptureWithCompletionHandler:^(NSError *error) {
      @synchronized(self) {
          if (stream != self.stream)
              return;
          if (error)
              self.stopped = YES;
          else
              self.started = YES;
      }
    }];
}
- (void)stream:(SCStream *)stream
    didOutputSampleBuffer:(CMSampleBufferRef)sample
                   ofType:(SCStreamOutputType)type {
    @autoreleasepool {
        if (type != SCStreamOutputTypeScreen || ![self validSelection] || self.suspended ||
            !CMSampleBufferIsValid(sample) || stream != self.stream)
            return;
        auto attachments = (__bridge NSArray *)CMSampleBufferGetSampleAttachmentsArray(sample, false);
        NSNumber *status = attachments.firstObject[SCStreamFrameInfoStatus];
        if (!status || status.integerValue != SCFrameStatusComplete)
            return;
        auto image = CMSampleBufferGetImageBuffer(sample);
        auto capture = self.capturer;
        if (!capture || !image)
            return;
        auto buffer = [[RTCCVPixelBuffer alloc] initWithPixelBuffer:image];
        auto frame =
            [[RTCVideoFrame alloc] initWithBuffer:buffer
                                         rotation:RTCVideoRotation_0
                                      timeStampNs:std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                      std::chrono::steady_clock::now().time_since_epoch())
                                                      .count()];
        @synchronized(self) {
            if ([self validSelection] && !self.suspended && stream == self.stream &&
                capture == self.capturer) {
                [capture.delegate capturer:capture didCaptureVideoFrame:frame];
                self.submitted = YES;
            }
        }
    }
}
- (void)end {
    @synchronized(self) {
        self.stopped = YES;
    }
    if (self.monitoring) {
        CGDisplayRemoveReconfigurationCallback(invalidateSelection, nullptr);
        self.monitoring = NO;
    }
    [self releaseStream];
    self.selection = nil;
}
- (void)freeze:(BOOL)value {
    @synchronized(self) {
        self.suspended = value;
    }
}
- (void)releaseStream {
    SCStream *stream = nil;
    @synchronized(self) {
        self.suspended = YES;
        self.capturer = nil;
        stream = self.stream;
        self.stream = nil;
    }
    if (stream) {
        [stream removeStreamOutput:self type:SCStreamOutputTypeScreen error:nullptr];
        [stream stopCaptureWithCompletionHandler:nil];
    }
    self.started = NO;
    self.submitted = NO;
    self.updating = NO;
}
@end

// Single-screen sessions also need to tear down when a C++ failure unwinds
// before capture begins (or while working with an already selected filter).
struct LocalShareScope {
    LocalShare *share = nil;
    LocalShareScope() = default;
    explicit LocalShareScope(LocalShare *s) : share(s) {}
    LocalShareScope(const LocalShareScope &) = delete;
    LocalShareScope &operator=(const LocalShareScope &) = delete;
    ~LocalShareScope() {
        if (share)
            [share end];
    }
};
