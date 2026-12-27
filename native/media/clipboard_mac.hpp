#pragma once
#import <AppKit/AppKit.h>
#import <ImageIO/ImageIO.h>
#include "../session/clipboard_png.hpp"

namespace ad::exchange::bitmap {
// Select a single bounded still image by its actual type, not by an extension
// or a caller-supplied pasteboard label. Materialize it before clearing a board.
inline NSBitmapImageRep *decode(NSData *data, NSString *type) {
    if (!data.length || data.length > 72u * 1024 * 1024)
        return nil;
    NSDictionary *lazy = @{(__bridge NSString *)kCGImageSourceShouldCache: @NO};
    CGImageSourceRef source = CGImageSourceCreateWithData((__bridge CFDataRef)data, (__bridge CFDictionaryRef)lazy);
    if (!source)
        return nil;
    struct Release {
        CGImageSourceRef source;
        ~Release() { CFRelease(source); }
    } release{source};
    if (CGImageSourceGetCount(source) != 1 || ![(__bridge NSString *)CGImageSourceGetType(source) isEqualToString:type])
        return nil;
    NSDictionary *info = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(source, 0, (__bridge CFDictionaryRef)lazy));
    auto width = [info[(__bridge NSString *)kCGImagePropertyPixelWidth] unsignedLongLongValue];
    auto height = [info[(__bridge NSString *)kCGImagePropertyPixelHeight] unsignedLongLongValue];
    if (width > 8192 || height > 8192 || !png::bounded(unsigned(width), unsigned(height)))
        return nil;
    NSDictionary *now = @{(__bridge NSString *)kCGImageSourceShouldCacheImmediately: @YES};
    CGImageRef image = CGImageSourceCreateImageAtIndex(source, 0, (__bridge CFDictionaryRef)now);
    if (!image)
        return nil;
    NSBitmapImageRep *bitmap = nil;
    if (CGImageSourceGetStatusAtIndex(source, 0) == kCGImageStatusComplete &&
        CGImageGetWidth(image) == width && CGImageGetHeight(image) == height)
        bitmap = [[NSBitmapImageRep alloc] initWithCGImage:image];
    CGImageRelease(image);
    return bitmap;
}
inline NSData *encode(NSBitmapImageRep *bitmap) {
    NSData *encoded = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    if (!encoded.length || encoded.length > png::maxBytes)
        return nil;
    return encoded;
}
} // namespace ad::exchange::bitmap
