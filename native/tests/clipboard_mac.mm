#define AD_TEST_PRIVATE_BOARD 1
#import <AppKit/AppKit.h>
#include <nlohmann/json.hpp>
#include <cassert>
#include <iostream>
using Json = nlohmann::json;
static Json last;
static void emit(const Json &msg) { last = msg; }
#include "../media/clipboard.hpp"
namespace ex = ad::exchange;
int main() {
    @autoreleasepool {
        auto board = ex::localBoard();
        assert(board && ![board.name isEqualToString:NSPasteboardNameGeneral]);
        const std::string text = "Hello · 剪贴板\n🙂";
        ex::Content sample{0, ex::Bytes(text.begin(), text.end())};
        assert(ex::localWrite(sample));
        assert(ex::localRead().bytes == sample.bytes);
        auto bitmap = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                                                              pixelsWide:12
                                                              pixelsHigh:8
                                                           bitsPerSample:8
                                                         samplesPerPixel:4
                                                                hasAlpha:YES
                                                                isPlanar:NO
                                                          colorSpaceName:NSDeviceRGBColorSpace
                                                             bytesPerRow:0
                                                            bitsPerPixel:32];
        assert(bitmap);
        memset(bitmap.bitmapData, 0xcc, bitmap.bytesPerRow * bitmap.pixelsHigh);
        NSData *encoded = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        auto data = static_cast<const unsigned char *>(encoded.bytes);
        assert(data && encoded.length > 50);
        ex::Content png{1, ex::Bytes(data, data + encoded.length)};
        ex::validate(png);
        assert(ex::localWrite(png));
        auto read = ex::localRead();
        assert(read.kind == 1 && read.bytes == png.bytes);
        assert([board.types containsObject:NSPasteboardTypeTIFF]);
        assert(ex::bitmap::decode([board dataForType:NSPasteboardTypeTIFF], @"public.tiff"));
        [board clearContents];
        assert([board setData:bitmap.TIFFRepresentation forType:NSPasteboardTypeTIFF]);
        assert(![board.types containsObject:NSPasteboardTypePNG]);
        auto converted = ex::localRead();
        assert(converted.kind == 1);
        ex::validate(converted);
        auto dimensions = ex::png::inspect(converted.bytes);
        assert(dimensions.width == 12 && dimensions.height == 8);
        assert(ex::localWrite(converted) && ex::localRead().bytes == converted.bytes);
        auto revision = board.changeCount;
        png.bytes.push_back(0);
        assert(!ex::localWrite(png) && board.changeCount == revision);
        png.bytes.resize(24);
        assert(!ex::localWrite(png) && board.changeCount == revision);
        assert(!ex::bitmap::decode(encoded, @"public.tiff"));
        [board clearContents];
        assert([board setData:encoded forType:NSPasteboardTypeTIFF]);
        assert(ex::localRead().bytes.empty());
        [board clearContents];
        [board setString:@"file:///invalid/fixture" forType:NSPasteboardTypeFileURL];
        [board setData:encoded forType:NSPasteboardTypePNG];
        assert(ex::localRead().bytes.empty());
        // Valid desktop image, too wide for Android's boundedPng. The
        // receiver cannot signal a platform write failure after a wire ACK.
        auto wide = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:4097 pixelsHigh:1
                                                        bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
                                                       colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:32];
        assert(wide && wide.bitmapData);
        memset(wide.bitmapData, 0xff, wide.bytesPerRow);
        [board clearContents];
        assert([board setData:wide.TIFFRepresentation forType:NSPasteboardTypeTIFF]);
        ex::Clipboard channel;
        channel.pending.authorize();
        const unsigned char ready[] = {1, 0};
        channel.pending.push(ready, sizeof(ready));
        unsigned sent = 0;
        channel.tick(true, [&](ex::View) { ++sent; return true; });
        assert(sent == 1 && last.at("ready") == true);
        channel.action({{"op", "clipboard-send"}, {"mobile", true}});
        assert(sent == 1 && last.at("result") == "mobile-size" && last.at("busy") == false);
        channel.action({{"op", "clipboard-send"}, {"mobile", false}});
        assert(sent == 2 && last.at("result") == "offered");
        assert(last.at("autoSync") == true);
        // Verify auto-sync toggle updates state cleanly without touching general pasteboard.
        channel.action({{"op", "clipboard-auto"}, {"enabled", false}});
        assert(last.at("autoSync") == false);
        channel.action({{"op", "clipboard-auto"}, {"enabled", true}});
        assert(last.at("autoSync") == true);
        // Verify auto-accept & echo-suppression on incoming clipboard offer using a fresh channel.
        {
            ex::Clipboard rxChannel;
            rxChannel.configure(true, false);
            rxChannel.pending.authorize();
            const std::string remoteText = "Remote auto-sync · 自动同步";
            ex::Content incoming{0, ex::Bytes(remoteText.begin(), remoteText.end())};
            auto digest = ad::transfer::digest(incoming.bytes);
            ex::Bytes offer = ex::header(ex::offer, 1);
            offer.push_back(0);
            ex::append(offer, uint32_t(incoming.bytes.size()));
            offer.push_back(0);
            offer.insert(offer.end(), digest.begin(), digest.end());
            std::vector<ex::Bytes> sentFrames;
            rxChannel.pending.push(ready, sizeof(ready));
            rxChannel.tick(true, [&](ex::View v) { sentFrames.emplace_back(v.begin(), v.end()); return true; });
            assert(sentFrames.size() == 1 && sentFrames[0][0] == ex::hello);
            rxChannel.pending.push(offer.data(), offer.size());
            rxChannel.tick(true, [&](ex::View v) { sentFrames.emplace_back(v.begin(), v.end()); return true; });
            // Auto-sync immediately emits ACCEPT (op == 3) for offer id 1.
            assert(sentFrames.size() == 2 && sentFrames[1][0] == ex::accept);
            ex::Bytes chunk = ex::header(ex::data, 1);
            ex::append(chunk, 0);
            chunk.insert(chunk.end(), incoming.bytes.begin(), incoming.bytes.end());
            rxChannel.pending.push(chunk.data(), chunk.size());
            rxChannel.tick(true, [&](ex::View v) { sentFrames.emplace_back(v.begin(), v.end()); return true; });
            assert(ex::localRead().bytes == incoming.bytes);
            assert(sentFrames.size() == 3 && sentFrames[2][0] == ex::ack);
        }
        [board releaseGlobally];
        std::cout << "PASS named macOS pasteboard: text, exact PNG, TIFF in/out, mobile cap, auto-sync accept & echo-suppression, invalid and file refused, general pasteboard untouched\n";
    }
}
