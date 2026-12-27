#pragma once
#import <Foundation/Foundation.h>

// Diagnostic workaround confined to the synthetic, single-codec HEVC offer.
// With this pinned SDK, low-motion HEVC plus RTX reproducibly stalls the
// receive pipeline despite packetsLost=0. Do not change other payloads, RED,
// ICE, DTLS, RTCP NACK feedback or any non-video section. No fixed PT numbers.
static NSString *labVideoOffer(NSString *sdp) {
    NSMutableArray<NSString *> *lines = [[sdp componentsSeparatedByString:@"\r\n"] mutableCopy];
    NSUInteger start = [lines indexOfObjectPassingTest:^BOOL(NSString *line, NSUInteger, BOOL *) {
      return [line hasPrefix:@"m=video "];
    }];
    if (start == NSNotFound)
        return sdp;
    NSUInteger end = start + 1;
    while (end < lines.count && ![lines[end] hasPrefix:@"m="])
        ++end;
    NSMutableSet<NSString *> *hevc = [NSMutableSet new], *rtx = [NSMutableSet new];
    for (NSUInteger i = start + 1; i < end; ++i) {
        if (![lines[i] hasPrefix:@"a=rtpmap:"])
            continue;
        NSArray<NSString *> *parts = [[lines[i] substringFromIndex:9] componentsSeparatedByString:@" "];
        if (parts.count != 2 || !parts[0].length)
            continue;
        if ([parts[1].lowercaseString isEqual:@"h265/90000"])
            [hevc addObject:parts[0]];
        else if ([parts[1].lowercaseString isEqual:@"rtx/90000"])
            [rtx addObject:parts[0]];
        else if (![parts[1].lowercaseString isEqual:@"red/90000"] &&
                 ![parts[1].lowercaseString isEqual:@"ulpfec/90000"])
            return sdp;
    }
    if (!hevc.count || !rtx.count)
        return sdp;
    NSMutableSet<NSString *> *drop = [NSMutableSet new];
    for (NSUInteger i = start + 1; i < end; ++i) {
        NSString *line = lines[i];
        if (![line hasPrefix:@"a=fmtp:"])
            continue;
        auto split = [line rangeOfString:@" "];
        if (split.location == NSNotFound)
            continue;
        NSString *payload = [line substringWithRange:NSMakeRange(7, split.location - 7)];
        if (![rtx containsObject:payload])
            continue;
        for (NSString *field in
             [[line substringFromIndex:split.location + 1] componentsSeparatedByString:@";"]) {
            NSString *param = [field stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
            if ([param hasPrefix:@"apt="] && [hevc containsObject:[param substringFromIndex:4]])
                [drop addObject:payload];
        }
    }
    if (!drop.count)
        return sdp;
    NSMutableArray<NSString *> *media = [[lines[start] componentsSeparatedByString:@" "] mutableCopy];
    for (NSUInteger i = media.count; i > 3; --i)
        if ([drop containsObject:media[i - 1]])
            [media removeObjectAtIndex:i - 1];
    lines[start] = [media componentsJoinedByString:@" "];
    for (NSUInteger i = end; i > start + 1; --i) {
        NSString *line = lines[i - 1];
        if (![line hasPrefix:@"a=rtpmap:"] && ![line hasPrefix:@"a=fmtp:"] && ![line hasPrefix:@"a=rtcp-fb:"])
            continue;
        NSString *id =
            [[[line componentsSeparatedByString:@" "] firstObject] componentsSeparatedByString:@":"]
                .lastObject;
        if ([drop containsObject:id])
            [lines removeObjectAtIndex:i - 1];
    }
    return [lines componentsJoinedByString:@"\r\n"];
}
