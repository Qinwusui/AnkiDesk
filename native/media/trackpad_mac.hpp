#pragma once
#include "viewport.hpp"
#include "../session/input_session.hpp"

namespace ad::display {
// Points are in the flipped viewer, not screen pixels. The touch position is
// never itself a remote click target, including over the letterbox bars.
struct PadSample {
    unsigned fingers;
    Point center;
    double span;
    double time;
};

class VirtualTrackpad {
    enum class Motion { pending, move, scroll, pinch, pan, twoFingerUp, ignore };
    Motion motion = Motion::pending;
    PadSample previous{};
    std::optional<PadSample> tap;
    double began = 0;
    bool secondTap = false, drag = false, locked = false;
    Point cursor{.5, .5};

    void release(input::ViewerInput &remote) {
        if (drag)
            remote.button(1, false, position());
        drag = locked = false;
    }

  public:
    input::Position position() const { return {float(cursor.x), float(cursor.y)}; }
    bool active() const { return previous.fingers != 0; }
    bool singleContact() const { return previous.fingers == 1; }
    bool dragging() const { return drag; }
    void toggleDrag(input::ViewerInput &remote) {
        tap.reset();
        if (drag)
            release(remote);
        else if (!active() && remote.enabled() && !remote.dragging()) {
            remote.button(1, true, position());
            drag = locked = true;
        }
    }
    void cancel(input::ViewerInput &remote) {
        release(remote);
        previous = {};
        tap.reset();
    }
    void begin(PadSample sample, input::ViewerInput &remote) {
        if (sample.fingers != 1)
            release(remote);
        began = sample.time;
        secondTap = !locked && tap && began >= tap->time && began - tap->time <= .28 &&
                    std::hypot(sample.center.x - tap->center.x, sample.center.y - tap->center.y) <= 40;
        tap.reset();
        previous = sample;
        motion = sample.fingers <= 3 ? Motion::pending : Motion::ignore;
    }
    // A zoom or resize can crop the old cursor. Keep its hotspot within the
    // visible image; never send a remote mouse move for a local transform.
    Point project(Rect r, Point window) {
        if (window.x < 1 || window.y < 1 || r.w < 1 || r.h < 1)
            return {};
        cursor.x = std::clamp(cursor.x, std::max(0., -r.x / r.w), std::min(1., (window.x - r.x) / r.w));
        cursor.y = std::clamp(cursor.y, std::max(0., -r.y / r.h), std::min(1., (window.y - r.y) / r.h));
        return {r.x + cursor.x * r.w, r.y + cursor.y * r.h};
    }
    // Return true only when the local viewport needs to be laid out again.
    bool update(PadSample sample, input::ViewerInput &remote, Viewport &view, Point window) {
        if (!active() || motion == Motion::ignore || motion == Motion::twoFingerUp)
            return false;
        if (sample.fingers != previous.fingers) {
            release(remote);
            // Lifting one of two fingers must not generate a click or a large
            // cursor jump from the old centroid to the remaining finger.
            if (motion == Motion::pending && previous.fingers == 2 && sample.fingers == 1)
                motion = Motion::twoFingerUp;
            else if (sample.fingers < previous.fingers || sample.fingers > 3 || motion != Motion::pending)
                motion = Motion::ignore;
            previous = sample;
            return false;
        }
        const auto old = previous;
        const double dx = sample.center.x - old.center.x, dy = sample.center.y - old.center.y;
        if (!dx && !dy && sample.span == old.span)
            return false;
        if (motion == Motion::pending) {
            // Keep the initial anchor until the dead zone is crossed. Lock the
            // gesture once chosen so a pinch cannot leak wheel events.
            const double move = std::hypot(dx, dy);
            if (sample.fingers == 2) {
                const double dspan = std::abs(sample.span - old.span);
                const double pinchMin = std::max(12., old.span * .08);
                if (dspan >= pinchMin && dspan >= move * .85)
                    motion = Motion::pinch;
                else if (move >= 12. && dspan < move * .55)
                    motion = Motion::scroll;
                else if (std::max(move, dspan) >= 28.)
                    motion = dspan >= move * .75 ? Motion::pinch : Motion::scroll;
                else
                    return false;
            } else if (move < 5)
                return false;
            else if (sample.fingers == 1) {
                motion = Motion::move;
                if (secondTap) {
                    remote.button(1, true, position());
                    drag = true;
                }
            } else
                motion = Motion::pan;
        }
        previous = sample;
        if (motion == Motion::scroll) {
            if (dx || dy)
                remote.wheel(float(dx / 48.), float(dy / 48.), position());
            return false;
        }
        if (motion == Motion::move) {
            auto r = view.rect();
            cursor.x = std::clamp(cursor.x + dx / r.w, 0., 1.);
            cursor.y = std::clamp(cursor.y + dy / r.h, 0., 1.);
            remote.move(position());
            // Scroll the zoomed image at its edges rather than losing the pointer.
            const auto x = r.x + cursor.x * r.w, y = r.y + cursor.y * r.h;
            const auto px = std::clamp(x, 0., window.x) - x, py = std::clamp(y, 0., window.y) - y;
            if (!px && !py)
                return false;
            view.pan(px, py);
        } else {
            if (motion == Motion::pinch && old.span > 0)
                view.magnify(sample.span / old.span, old.center);
            view.pan(dx, dy);
        }
        return true;
    }
    void finish(double time, input::ViewerInput &remote) {
        if (locked && motion == Motion::move) {
            previous = {};
            return;
        }
        if (!locked && (motion == Motion::pending || motion == Motion::twoFingerUp) && active() &&
            previous.fingers <= 2 && time >= began) {
            const unsigned button = motion == Motion::twoFingerUp || previous.fingers == 2 || time - began >= .55 ? 2 : 1;
            remote.button(button, true, position());
            remote.button(button, false, position());
            if (button == 1 && !secondTap) {
                tap = previous;
                tap->time = time;
            }
        }
        release(remote);
        previous = {};
    }
};
} // namespace ad::display

// Direct screen touches must be claimed by a recognizer before AppKit
// translates them into clicks. Indirect hardware trackpad gestures stay native.
@interface ADScreenPadRecognizer : NSGestureRecognizer <NSGestureRecognizerDelegate> {
    NSMutableDictionary<id<NSCopying>, NSValue *> *contacts;
}
@property(nonatomic, readonly) ad::display::PadSample sample;
@end

@implementation ADScreenPadRecognizer
- (BOOL)gestureRecognizer:(NSGestureRecognizer *)recognizer shouldAttemptToRecognizeWithEvent:(NSEvent *)event {
    return event.type == NSEventTypeDirectTouch;
}
- (BOOL)gestureRecognizer:(NSGestureRecognizer *)recognizer shouldReceiveTouch:(NSTouch *)touch {
    // Descendant controls, including the collapsed toolbar, own their taps.
    return touch.type == NSTouchTypeDirect && [self.view hitTest:[touch locationInView:self.view.superview]] == self.view;
}
- (void)readTouches:(NSEvent *)event {
    const BOOL first = !contacts.count;
    if (!contacts)
        contacts = [NSMutableDictionary dictionary];
    for (NSTouch *touch in [event touchesMatchingPhase:NSTouchPhaseAny inView:self.view]) {
        if (touch.type != NSTouchTypeDirect)
            continue;
        if (touch.phase == NSTouchPhaseCancelled) {
            [self touchesCancelledWithEvent:event];
            return;
        }
        if (touch.phase == NSTouchPhaseEnded) {
            if (contacts.count == 1 && contacts[touch.identity]) {
                auto p = [touch locationInView:self.view];
                _sample.center = {p.x, p.y};
            }
            [contacts removeObjectForKey:touch.identity];
        } else if (contacts[touch.identity] ||
                   (touch.phase == NSTouchPhaseBegan && [self gestureRecognizer:self shouldReceiveTouch:touch]))
            contacts[touch.identity] = [NSValue valueWithPoint:[touch locationInView:self.view]];
    }
    if (first && !contacts.count) {
        self.state = NSGestureRecognizerStateFailed;
        return;
    }
    const auto count = unsigned(contacts.count);
    auto points = contacts.allValues;
    ad::display::Point center = count ? ad::display::Point{} : _sample.center;
    for (NSValue *point in points) {
        center.x += point.pointValue.x / count;
        center.y += point.pointValue.y / count;
    }
    double span = count == 2 ? std::hypot(points[0].pointValue.x - points[1].pointValue.x,
                                         points[0].pointValue.y - points[1].pointValue.y) : 0;
    _sample = {count, center, span, event.timestamp};
    self.state = first ? NSGestureRecognizerStateBegan : count ? NSGestureRecognizerStateChanged
                                                               : NSGestureRecognizerStateEnded;
}
- (NSPoint)locationInView:(NSView *)view {
    return [self.view convertPoint:NSMakePoint(_sample.center.x, _sample.center.y) toView:view];
}
- (void)touchesBeganWithEvent:(NSEvent *)event { [self readTouches:event]; }
- (void)touchesMovedWithEvent:(NSEvent *)event { [self readTouches:event]; }
- (void)touchesEndedWithEvent:(NSEvent *)event { [self readTouches:event]; }
- (void)touchesCancelledWithEvent:(NSEvent *)event {
    self.state = contacts.count ? NSGestureRecognizerStateCancelled : NSGestureRecognizerStateFailed;
}
- (void)reset {
    [super reset];
    [contacts removeAllObjects];
    _sample = {};
}
@end

// Keep the tip at the actual click point, even against the right/bottom edge.
@interface ADPadCursor : NSView
@property(nonatomic) BOOL held;
@end
@implementation ADPadCursor
- (BOOL)isFlipped { return YES; }
- (NSView *)hitTest:(NSPoint)point { return nil; }
- (void)drawRect:(NSRect)dirty {
    const CGFloat dx = NSMaxX(self.frame) > NSMaxX(self.superview.bounds) ? -1 : 1;
    const CGFloat dy = NSMaxY(self.frame) > NSMaxY(self.superview.bounds) ? -1 : 1;
    auto path = [NSBezierPath bezierPath];
    [path moveToPoint:NSMakePoint(26, 26)];
    for (auto p : {NSMakePoint(0, 20), NSMakePoint(6, 15), NSMakePoint(10, 24), NSMakePoint(15, 22),
                   NSMakePoint(10, 13), NSMakePoint(19, 13)})
        [path lineToPoint:NSMakePoint(26 + dx * p.x, 26 + dy * p.y)];
    [path closePath];
    [(_held ? NSColor.systemMintColor : NSColor.whiteColor) setFill];
    [path fill];
    path.lineJoinStyle = NSLineJoinStyleRound;
    path.lineWidth = 2;
    [NSColor.blackColor setStroke];
    [path stroke];
}
@end
