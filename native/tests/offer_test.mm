#import "../media/offer.h"
#include <cassert>
int main() {
    @autoreleasepool {
        NSString *prefix =
            @"v=0\r\na=fingerprint:sha-256 test\r\nm=audio 9 RTP 109\r\na=rtpmap:109 opus/48000/2\r\n";
        NSString *video = @"m=video 9 RTP 110 109 91 92\r\na=rtpmap:110 H265/90000\r\na=rtpmap:109 "
                          @"rtx/90000\r\na=fmtp:109 rtx-time=200; apt=110\r\na=rtcp-fb:110 "
                          @"nack\r\na=rtpmap:91 red/90000\r\na=rtpmap:92 rtx/90000\r\na=fmtp:92 apt=91\r\n";
        NSString *suffix = @"m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\na=ice-ufrag:test\r\n";
        NSString *src = [[prefix stringByAppendingString:video] stringByAppendingString:suffix];
        NSString *edited = labVideoOffer(src);
        assert([edited hasPrefix:prefix] && [edited hasSuffix:suffix]);
        assert([edited containsString:@"m=video 9 RTP 110 91 92\r\n"] &&
               [edited containsString:@"a=fmtp:92 apt=91\r\n"]);
        assert(![edited containsString:@"a=fmtp:109 "] && ![edited containsString:@"a=rtpmap:109 rtx"]);
        assert([edited containsString:@"a=rtcp-fb:110 nack"] && [edited isEqual:labVideoOffer(edited)]);
        NSString *other = [src stringByReplacingOccurrencesOfString:@"H265" withString:@"H264"];
        assert([other isEqual:labVideoOffer(other)]);
        NSString *mixed = [video stringByAppendingString:@"a=rtpmap:100 VP8/90000\r\n"];
        assert([labVideoOffer(mixed) isEqual:mixed]);
        puts("PASS scoped HEVC diagnostic offer, unrelated payloads and DTLS preserved");
    }
}
