#import <AppKit/AppKit.h>
#include <cassert>
#include <iostream>
using RTCMTLNSVideoView = NSView;
#include "../media/viewport_mac.hpp"

// No posted OS input or active network connection. Exercise the actual
// viewer handlers and decode the same input packets a remote peer would see.
@interface PadWindow : NSWindow
@end
@implementation PadWindow
- (BOOL)isKeyWindow { return YES; }
@end

@interface PadTouch : NSObject
@property(nonatomic) NSTouchType type;
@property(nonatomic) NSTouchPhase phase;
@property(nonatomic, strong) NSNumber *identity;
@property(nonatomic) NSPoint point;
@property(nonatomic, weak) NSView *area;
@end
@implementation PadTouch
- (NSPoint)locationInView:(NSView *)view { return [self.area convertPoint:self.point toView:view]; }
@end

@interface PadEvent : NSObject
@property(nonatomic) NSTimeInterval timestamp;
@property(nonatomic, strong) NSSet *touches;
@end
@implementation PadEvent
- (NSEventType)type { return NSEventTypeDirectTouch; }
- (NSSet *)touchesMatchingPhase:(NSTouchPhase)phase inView:(NSView *)view { return self.touches; }
@end

// No physical digitizer is required. Substitute only the AppKit event arbiter:
// forward its state transitions synchronously to the production action method.
@interface PadRecognizerFixture : ADScreenPadRecognizer {
    NSGestureRecognizerState recorded;
}
@end
@implementation PadRecognizerFixture
- (NSGestureRecognizerState)state { return recorded; }
- (void)setState:(NSGestureRecognizerState)value {
    recorded = value;
    [NSApp sendAction:self.action to:self.target from:self];
}
@end

namespace i = ad::input;
int main() {
    @autoreleasepool {
        [NSApplication sharedApplication];
        auto win = [[PadWindow alloc] initWithContentRect:NSMakeRect(0, 0, 800, 600)
                                               styleMask:NSWindowStyleMaskTitled
                                                 backing:NSBackingStoreBuffered defer:NO];
        win.releasedWhenClosed = NO;
        auto video = [[NSView alloc] initWithFrame:win.contentView.bounds];
        auto area = [[ADViewport alloc] initWithFrame:video.bounds video:video];
        win.contentView = area;
        [area videoSizeChanged:CGSizeMake(1920, 1080)];
        std::vector<i::Event> events;
        auto send = [&](const i::Frame &frame) {
            events.push_back(i::decode(frame.pointer, frame.bytes));
            return true;
        };
        assert(area.gestureRecognizers.count == 0); // No pad on view-only windows.
        [area enableControl:send target:i::KeyTarget::mac];
        auto pad = (ADScreenPadRecognizer *)area.gestureRecognizers.firstObject;
        assert([pad isKindOfClass:ADScreenPadRecognizer.class] && pad.allowedTouchTypes == NSTouchTypeMaskDirect);
        NSButton *toggle = nil, *drag = nil;
        for (NSView *sub in area.subviews)
            for (NSView *v in sub.subviews) {
                if (![v isKindOfClass:NSButton.class])
                    continue;
                auto button = (NSButton *)v;
                if (button.action == @selector(togglePad:)) toggle = button;
                if (button.action == @selector(togglePadDrag:)) drag = button;
            }
        assert(toggle && drag && toggle.enabled);
        [area setPadEnabled:NO];
        assert(!pad.enabled && drag.hidden);
        auto click = [](NSButton *b) { assert([b sendAction:b.action to:b.target]); };
        click(toggle);
        assert(pad.enabled && !drag.hidden && events.empty());
        ADPadCursor *cursor = nil;
        for (NSView *v in area.subviews)
            if ([v isKindOfClass:ADPadCursor.class]) cursor = (ADPadCursor *)v;
        assert(cursor && !cursor.hidden && NSMidX(cursor.frame) == 400 && NSMidY(cursor.frame) == 300);
        auto mouse = [&](NSEventType type, double x, double y, double time) {
            return [NSEvent mouseEventWithType:type location:NSMakePoint(x, 600-y) modifierFlags:0
                                    timestamp:time windowNumber:win.windowNumber context:nil eventNumber:0
                                   clickCount:1 pressure:1];
        };
        auto tap = [&](double t, double duration) {
            [area mouseDown:mouse(NSEventTypeLeftMouseDown, 100, 120, t)];
            [area mouseUp:mouse(NSEventTypeLeftMouseUp, 101, 120, t + duration)];
        };
        auto button = [&](size_t at, unsigned which, bool down) {
            const auto b = std::get<i::Button>(events.at(at));
            assert(b.button == which && b.down == down);
            return b.point;
        };
        [area mouseMoved:mouse(NSEventTypeMouseMoved, 700, 80, 0)];
        [area mouseDown:mouse(NSEventTypeLeftMouseDown, 30, 50, 1)]; // black bar is usable pad space
        [area mouseDragged:mouse(NSEventTypeLeftMouseDragged, 110, 95, 1.1)];
        [area mouseUp:mouse(NSEventTypeLeftMouseUp, 110, 95, 1.2)];
        assert(events.size() == 1 && std::get<i::Move>(events[0]).point.x == .6f);
        assert(NSMidX(cursor.frame) == 480 && NSMidY(cursor.frame) == 345);
        tap(2, .09);
        assert(button(1, 1, true).x == .6f && button(2, 1, false).y == .6f);
        tap(3, .6);
        button(3, 2, true);
        button(4, 2, false);
        tap(4, .08);
        [area mouseDown:mouse(NSEventTypeLeftMouseDown, 100, 120, 4.2)];
        [area mouseDragged:mouse(NSEventTypeLeftMouseDragged, 180, 165, 4.3)];
        assert(button(7, 1, true).x == .6f && std::get<i::Move>(events.at(8)).point.x == .7f);
        [area mouseUp:mouse(NSEventTypeLeftMouseUp, 180, 165, 4.4)];
        assert(button(9, 1, false).y == .7f);
        events.clear();
        click(drag);
        [area mouseDown:mouse(NSEventTypeLeftMouseDown, 200, 100, 5)];
        [area mouseUp:mouse(NSEventTypeLeftMouseUp, 3000, 1000, 5.2)];
        assert(events.size() == 2 && [drag.title isEqual:@"松开"]);
        assert(std::get<i::Move>(events.back()).point.x == 1.f);
        tap(6, .1);
        assert(events.size() == 3 && button(2, 1, false).y == 1.f);
        events.clear();

        auto touch = [&](int finger, NSTouchPhase phase, double x, double y) {
            PadTouch *t = [PadTouch new];
            t.type = NSTouchTypeDirect;
            t.phase = phase;
            t.identity = @(finger);
            t.area = area;
            t.point = NSMakePoint(x, y);
            return (NSTouch *)(id)t;
        };
        auto event = [](double time, NSArray *touches) {
            PadEvent *e = [PadEvent new];
            e.timestamp = time;
            e.touches = [NSSet setWithArray:touches];
            return (NSEvent *)(id)e;
        };
        auto fixture = [[PadRecognizerFixture alloc] initWithTarget:pad.target action:pad.action];
        [area addGestureRecognizer:fixture];
        auto first = touch(1, NSTouchPhaseBegan, 300, 300);
        auto second = touch(2, NSTouchPhaseBegan, 500, 300);
        assert([pad gestureRecognizer:pad shouldReceiveTouch:first]);
        assert([pad gestureRecognizer:pad shouldAttemptToRecognizeWithEvent:event(7, @[first])]);
        assert(![pad gestureRecognizer:pad shouldAttemptToRecognizeWithEvent:mouse(NSEventTypeLeftMouseDown, 300, 300, 7)]);
        auto local = [area convertPoint:NSMakePoint(NSMidX(toggle.bounds), NSMidY(toggle.bounds)) fromView:toggle];
        assert(![pad gestureRecognizer:pad shouldReceiveTouch:touch(3, NSTouchPhaseBegan, local.x, local.y)]);
        [fixture touchesBeganWithEvent:event(7, @[first, second])];
        tap(7.01, .05); // ignored compatibility stream during an owned touch
        [fixture touchesMovedWithEvent:event(7.1, @[touch(1, NSTouchPhaseMoved, 300, 348), touch(2, NSTouchPhaseMoved, 500, 348)])];
        [fixture touchesEndedWithEvent:event(7.2, @[touch(1, NSTouchPhaseEnded, 300, 348)])];
        [fixture touchesEndedWithEvent:event(7.3, @[touch(2, NSTouchPhaseEnded, 500, 348)])];
        assert(events.size() == 1 && std::get<i::Wheel>(events.front()).dy == 1.f);
        events.clear();
        auto sample = [&](unsigned count, double x, double y, double span, double t, bool start = false) {
            [area handlePad:{count, {x, y}, span, t} first:start mouse:NO];
        };
        sample(1, 300, 300, 0, 8, true);
        sample(2, 400, 300, 200, 8.01);
        sample(1, 500, 300, 0, 8.05);
        sample(0, 0, 0, 0, 8.06);
        assert(events.size() == 2);
        button(0, 2, true);
        button(1, 2, false);
        events.clear();
        sample(2, 400, 300, 200, 9, true);
        sample(2, 400, 300, 400, 9.1);
        sample(0, 0, 0, 0, 9.2);
        assert(video.frame.size.width == 1600 && events.empty());
        // One-finger-anchored pinch must stay pending until span dominates, then zoom with zero wheel events.
        const auto anchoredStartW = video.frame.size.width;
        sample(2, 400, 300, 200, 9.3, true);
        sample(2, 407, 300, 214, 9.35);
        assert(video.frame.size.width == anchoredStartW && events.empty());
        sample(2, 420, 300, 240, 9.4);
        sample(0, 0, 0, 0, 9.45);
        assert(video.frame.size.width > anchoredStartW && events.empty());
        // Two-finger scroll with moderate span drift locks to wheel with zero zoom change.
        const auto scrollStartW = video.frame.size.width;
        sample(2, 400, 300, 200, 9.5, true);
        sample(2, 400, 324, 210, 9.55);
        sample(2, 400, 372, 232, 9.6);
        sample(0, 0, 0, 0, 9.65);
        assert(video.frame.size.width == scrollStartW && !events.empty());
        for (const auto &ev : events)
            assert(std::holds_alternative<i::Wheel>(ev));
        events.clear();
        auto x = video.frame.origin.x;
        sample(3, 100, 100, 0, 10, true);
        sample(3, 200, 100, 0, 10.1);
        sample(0, 0, 0, 0, 10.2);
        assert(video.frame.origin.x == x + 100 && events.empty());
        click(drag);
        [area lostFocus:nil];
        assert(!pad.enabled && !toggle.enabled && cursor.hidden && events.size() == 2);
        button(1, 1, false);
        [area gainedFocus:nil];
        assert(pad.enabled && toggle.enabled);
        [fixture touchesBeganWithEvent:event(12, @[first])];
        [fixture touchesCancelledWithEvent:event(12.1, @[first])];
        [fixture reset];
        assert(events.size() == 2);
        [fixture touchesBeganWithEvent:event(12.2, @[first])];
        [fixture touchesEndedWithEvent:event(12.25, @[touch(1, NSTouchPhaseEnded, 230, 290)])];
        assert(events.size() == 3 && std::holds_alternative<i::Move>(events.back()));
        [area removeGestureRecognizer:fixture];
        events.clear();
        click(drag);
        [area setSuspended:YES];
        assert(!pad.enabled && cursor.hidden && events.size() == 2);
        button(1, 1, false);
        [area setSuspended:NO];
        [area gainedFocus:nil];
        assert(pad.enabled && !cursor.hidden);
        click(drag);
        click(toggle);
        assert(!pad.enabled && cursor.hidden && events.size() == 4);
        button(3, 1, false);
        tap(13, .1);
        assert(events.size() == 6 && button(4, 1, true).x != .7f);
        click(toggle);
        click(drag);
        [area disconnect];
        assert(events.size() == 8 && cursor.hidden);
        button(7, 1, false);
        assert(!toggle.target && !drag.target && !pad.view);
        auto next = [[ADViewport alloc] initWithFrame:area.bounds video:[NSView new]];
        win.contentView = next;
        [next enableControl:send target:i::KeyTarget::android];
        assert(next.gestureRecognizers.firstObject.enabled); // persisted mode, never a persisted hold
        [next disconnect];
        assert(events.size() == 8);
        [NSUserDefaults.standardUserDefaults removeObjectForKey:@"AnkiDeskViewerVirtualTrackpad"];
        [win close];
        std::cout << "PASS virtual trackpad: touchscreen, mouse compatibility, gestures, toolbar, focus, cleanup\n";
    }
}
