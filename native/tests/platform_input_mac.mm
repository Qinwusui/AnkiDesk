// The production translator creates actual CGEvent objects; this binary never
// posts them, queries permission or connects to a user session.
#define AD_TEST_EVENT_SINK 1
#include "../media/control_mac.hpp"
#include "input_probe.hpp"
#include <cassert>
#include <iostream>
namespace i = ad::input;
// Feed the text extracted from local, unposted keyboard events into a
// private offscreen editor. Never use the system event queue or pasteboard.
static void editRoundTrip() {
    [NSApplication sharedApplication];
    auto field = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 640, 480)];
    field.richText = NO;
    field.allowsUndo = NO;
    field.continuousSpellCheckingEnabled = NO;
    field.automaticTextReplacementEnabled = NO;
    assert(field && !field.window);
    unsigned down = 0, up = 0, packets = 0;
    i::MacSink sink(CGRectMake(0, 0, 640, 480), [&](CGEventRef e) {
        auto kind = CGEventGetType(e);
        if (kind == kCGEventKeyUp) {
            ++up;
            return true;
        }
        if (kind != kCGEventKeyDown || up != down)
            return false;
        UniChar text[16]{};
        UniCharCount count = 0;
        CGEventKeyboardGetUnicodeString(e, 16, &count, text);
        assert(count > 0 && count <= 16 && !CFStringIsSurrogateHighCharacter(text[count - 1]));
        auto part = [[NSString alloc] initWithCharacters:text length:count];
        [field insertText:part replacementRange:NSMakeRange(field.string.length, 0)];
        ++down;
        return true;
    });
    i::Inbox queue;
    i::HostInput host(queue);
    host.start(std::ref(sink));
    i::ViewerInput view;
    view.bind([&](const i::Frame &f) {
        assert(!f.pointer);
        ++packets;
        queue.push(f.pointer, f.bytes);
        return host.drain([] { return true; });
    });
    auto sample = std::string(4095, 'a');
    while (sample.size() + 7 <= 32768)
        sample += "🙂拼";
    sample.resize(32768, 'z');
    view.focus(true);
    view.text(sample);
    view.disconnect();
    host.stop();
    assert(packets == 9 && up == down && down > 100 && !field.window);
    assert(sample == std::string(field.string.UTF8String));
    std::cout << "PASS private NSTextView: 32768 bytes, 9 input frames, " << down << " balanced CGEvent pairs\n";
}
int main() {
    @autoreleasepool {
        editRoundTrip();
        assert(i::selectedDisplay(true, true, 1, 20, 10, 2) == 20);
        assert(!i::selectedDisplay(true, true, 2, 10, 10, 2));
        assert(!i::selectedDisplay(true, true, 0, 0, 10, 1));
        assert(!i::selectedDisplay(false, true, 1, 10, 10, 1));
        assert(!i::selectedDisplay(true, false, 0, 0, 10, 2));
        assert(i::selectedDisplay(true, false, 0, 0, 10, 1) == 10);
        const CGRect secondary = CGRectMake(-800, 30, 800, 480);
        assert(i::focusedOnScreen(secondary, CGRectMake(-799, 30, 600, 480)));
        assert(!i::focusedOnScreen(secondary, CGRectMake(-10, 30, 600, 480)));
        assert(!i::focusedOnScreen(secondary, CGRectZero));
        bool focus = true;
        std::vector<CGEventType> types;
        std::vector<CGEventFlags> flags;
        std::vector<CGPoint> locations;
        std::u16string committed;
        i::MacSink sink(
            secondary,
            [&](CGEventRef e) {
                types.push_back(CGEventGetType(e));
                flags.push_back(CGEventGetFlags(e));
                locations.push_back(CGEventGetLocation(e));
                if (CGEventGetType(e) == kCGEventKeyDown &&
                    CGEventGetIntegerValueField(e, kCGKeyboardEventKeycode) == 0) {
                    UniChar data[32]{};
                    UniCharCount n = 0;
                    CGEventKeyboardGetUnicodeString(e, 32, &n, data);
                    assert(n <= 16);
                    if (n) {
                        assert(!CFStringIsSurrogateHighCharacter(data[n - 1]));
                        committed.append(data, data + n);
                    }
                }
                return true;
            },
            [&] { return focus; });
        i::Inbox queue;
        i::HostInput host(queue);
        host.start(std::ref(sink));
        auto push = [&](const i::Event &event) {
            auto f = i::encode(event);
            queue.push(f.pointer, f.bytes);
            assert(host.drain([] { return true; }));
        };
        auto events = fixture::vectors();
        for (int n = 0; n < 12; n++)
            push(events[n]);
        assert(types.size() == 13 && types[0] == kCGEventMouseMoved && types[1] == kCGEventLeftMouseDown &&
               types[2] == kCGEventLeftMouseDragged && types[3] == kCGEventLeftMouseUp);
        assert(types[4] == kCGEventRightMouseDown && types[5] == kCGEventRightMouseUp &&
               types[6] == kCGEventScrollWheel);
        assert(locations[4].x == -800 && locations[4].y == 509);
        assert(flags[8] & kCGEventFlagMaskCommand);
        assert(!(flags[10] & kCGEventFlagMaskCommand));
        assert(committed == u"中文🙂");
        push(i::Text{"0123456789abcde🙂汉字"});
        assert(committed == u"中文🙂0123456789abcde🙂汉字");
        push(i::Key{0xe0, true});
        push(i::Key{0xe4, true});
        push(i::Key{0xe0, false});
        assert(flags.back() & kCGEventFlagMaskControl);
        focus = false;
        auto offscreen = i::encode(i::Text{"secret"});
        queue.push(offscreen.pointer, offscreen.bytes);
        const auto before = types.size();
        assert(!host.drain([] { return true; }) && types.size() == before + 1 &&
               types.back() == kCGEventFlagsChanged && committed == u"中文🙂0123456789abcde🙂汉字");
        host.stop();
        assert(!(flags.back() & kCGEventFlagMaskControl));
        std::vector<CGEventType> across;
        auto record = [&](CGEventRef event) {
            across.push_back(CGEventGetType(event));
            return true;
        };
        i::MacSink left(CGRectMake(-800, 0, 800, 600), record), right(CGRectMake(0, 0, 1920, 1080), record);
        right.sharePressedWith(left);
        assert(left(i::Button{1, true, {.3, .5}}, false) && right(i::Move{1, {.4, .4}}, false));
        assert(right(i::Button{1, false, {.5, .5}}, false) && left(i::Move{2, {.8, .3}}, false));
        assert((across == std::vector<CGEventType>{kCGEventLeftMouseDown, kCGEventLeftMouseDragged,
                                                   kCGEventLeftMouseUp, kCGEventMouseMoved}));
        // Refusal before the local event is posted cannot set the shared
        // modifier or turn a later move into a drag on another surface.
        CGEventFlags afterFlags = 0;
        CGEventType afterType = kCGEventNull;
        bool accepted = false;
        i::MacSink refusal(secondary, [&](CGEventRef event) {
            afterFlags = CGEventGetFlags(event);
            afterType = CGEventGetType(event);
            return accepted;
        });
        assert(!refusal(i::Key{0xe3, true}, false));
        assert(!refusal(i::Button{1, true, {.2f, .5f}}, false));
        accepted = true;
        assert(refusal(i::Move{1, {.3f, .5f}}, false));
        assert(afterType == kCGEventMouseMoved && !(afterFlags & kCGEventFlagMaskCommand));
        assert(refusal(i::Key{0xe0, true}, false));
        accepted = false;
        assert(!refusal(i::Key{0xe0, false}, false));
        accepted = true;
        assert(refusal(i::Move{2, {.5f, .5f}}, false) && (afterFlags & kCGEventFlagMaskControl));
        assert(refusal(i::Key{0xe0, false}, true) && !(afterFlags & kCGEventFlagMaskControl));
        std::cout << "PASS CGEvent translation, modifiers, display bounds, wheel, drag, Unicode chunks, key "
                     "release and refused-down tracking; no event posting\n";
    }
}
