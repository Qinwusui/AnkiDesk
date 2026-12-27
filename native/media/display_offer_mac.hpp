#pragma once
#import "RTCSessionDescription.h"

// A desktop libdatachannel viewer can report REMB but not transport-wide
// feedback. Select the same extension set before pinning the initial offer
// and on ICE restart. Otherwise WebRTC drops unnegotiated extmaps from the
// next offer, making the pinned media identity differ. Do not edit answers,
// data-channel lines, payloads, credentials, or identity attributes.
inline RTCSessionDescription *displayEstimateOffer(RTCSessionDescription *offer) {
    if (offer.type != RTCSdpTypeOffer)
        return nil;
    NSMutableArray<NSString *> *kept = [NSMutableArray new];
    bool video = false;
    for (NSString *raw in [offer.sdp componentsSeparatedByString:@"\n"]) {
        NSString *line = [raw hasSuffix:@"\r"] ? [raw substringToIndex:raw.length - 1] : raw;
        if ([line hasPrefix:@"m="])
            video = [line hasPrefix:@"m=video "];
        if (video && (([line hasPrefix:@"a=rtcp-fb:"] && [line hasSuffix:@" transport-cc"]) ||
                      ([line hasPrefix:@"a=extmap:"] && [line containsString:@"transport-wide-cc"])))
            continue;
        [kept addObject:raw];
    }
    return [[RTCSessionDescription alloc] initWithType:offer.type sdp:[kept componentsJoinedByString:@"\n"]];
}
