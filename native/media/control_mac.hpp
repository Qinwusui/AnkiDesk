#pragma once
#include "../session/input_session.hpp"
#include <memory>
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#ifndef AD_TEST_EVENT_SINK
#import <ApplicationServices/ApplicationServices.h>
#endif

namespace ad::input {
// The picker is authoritative. On systems that cannot identify its display,
// the only unambiguous fallback is a single active, non-mirrored monitor.
inline CGDirectDisplayID selectedDisplay(bool displayFilter, bool hasIDs, unsigned entries,
                                         CGDirectDisplayID selected, CGDirectDisplayID main,
                                         unsigned active) {
    if (!displayFilter || !active)
        return 0;
    if (hasIDs)
        return entries == 1 ? selected : 0;
    return active == 1 ? main : 0;
}
inline bool focusedOnScreen(CGRect screen, CGRect window) {
    return !CGRectIsEmpty(window) && !CGRectIsInfinite(window) &&
           CGRectContainsPoint(screen, CGPointMake(CGRectGetMidX(window), CGRectGetMidY(window)));
}
// A successful handshake or a single-window share does not enable input.
class MacSink {
    [[maybe_unused]] CGDirectDisplayID display = 0;
    CGRect bounds{};
    std::function<bool()> keyboardFocus;
#ifndef AD_TEST_EVENT_SINK
    uint32_t displayCount = 0;
    double rotation = 0;
    // Query only the front window's geometry, never titles, contents or a
    // window list. Failure to establish the target cancels the input grant.
    bool focused() const {
        if (displayCount == 1)
            return true;
        auto app = NSWorkspace.sharedWorkspace.frontmostApplication;
        if (!app || app.processIdentifier <= 0)
            return false;
        AXUIElementRef process = AXUIElementCreateApplication(app.processIdentifier);
        if (!process)
            return false;
        CFTypeRef raw = nullptr;
        auto ok = AXUIElementSetMessagingTimeout(process, .10f) == kAXErrorSuccess &&
                  AXUIElementCopyAttributeValue(process, kAXFocusedWindowAttribute, &raw) == kAXErrorSuccess;
        CFRelease(process);
        if (!raw)
            return false;
        auto win = static_cast<AXUIElementRef>(raw);
        auto get = [&](CFStringRef attribute, AXValueType type, void *out) {
            CFTypeRef value = nullptr;
            if (AXUIElementCopyAttributeValue(win, attribute, &value) != kAXErrorSuccess || !value)
                return false;
            bool read = CFGetTypeID(value) == AXValueGetTypeID() &&
                        AXValueGetValue(static_cast<AXValueRef>(value), type, out);
            CFRelease(value);
            return read;
        };
        CGRect window{};
        ok = ok && CFGetTypeID(raw) == AXUIElementGetTypeID() &&
             AXUIElementSetMessagingTimeout(win, .10f) == kAXErrorSuccess &&
             get(kAXPositionAttribute, kAXValueTypeCGPoint, &window.origin) &&
             get(kAXSizeAttribute, kAXValueTypeCGSize, &window.size) && focusedOnScreen(bounds, window) &&
             NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier == app.processIdentifier;
        CFRelease(raw);
        return ok;
    }
#endif
    struct Held {
        unsigned buttons = 0, modifiers = 0;
    };
    std::shared_ptr<Held> held = std::make_shared<Held>();
    double wheelX = 0, wheelY = 0;
    std::function<bool(CGEventRef)> post;
    CGEventFlags flags() const {
        auto modifiers = held->modifiers;
        CGEventFlags f = 0;
        if (modifiers & 0x11)
            f |= kCGEventFlagMaskControl;
        if (modifiers & 0x22)
            f |= kCGEventFlagMaskShift;
        if (modifiers & 0x44)
            f |= kCGEventFlagMaskAlternate;
        if (modifiers & 0x88)
            f |= kCGEventFlagMaskCommand;
        return f;
    }
    bool submit(CGEventRef e) {
        if (!e)
            return false;
        CGEventSetFlags(e, flags());
        const bool sent = post(e);
        CFRelease(e);
        return sent;
    }
    CGPoint point(Position p) const {
        return CGPointMake(bounds.origin.x + std::round((bounds.size.width - 1) * p.x),
                           bounds.origin.y + std::round((bounds.size.height - 1) * p.y));
    }
    bool mouse(Position p, unsigned b, bool down, bool cleanup) {
        auto &buttons = held->buttons;
        static constexpr CGEventType types[][2] = {{kCGEventMouseMoved, kCGEventMouseMoved},
                                                   {kCGEventLeftMouseUp, kCGEventLeftMouseDown},
                                                   {kCGEventRightMouseUp, kCGEventRightMouseDown},
                                                   {kCGEventOtherMouseUp, kCGEventOtherMouseDown}};
        CGPoint location = point(p);
        if (cleanup) {
            auto event = CGEventCreate(nullptr);
            if (!event)
                return false;
            location = CGEventGetLocation(event);
            CFRelease(event);
        }
        auto type = types[b][down];
        if (!b && buttons) {
            if (buttons & 2) {
                b = 1;
                type = kCGEventLeftMouseDragged;
            } else if (buttons & 4) {
                b = 2;
                type = kCGEventRightMouseDragged;
            } else {
                b = 3;
                type = kCGEventOtherMouseDragged;
            }
        }
        auto e = CGEventCreateMouseEvent(nullptr, type, location, CGMouseButton(b ? b - 1 : 0));
        if (!e)
            return false;
        const bool edge = b && type == types[b][down];
        if (edge)
            CGEventSetIntegerValueField(e, kCGMouseEventClickState, 1);
        if (!submit(e))
            return false;
        if (edge) {
            if (down)
                buttons |= 1u << b;
            else
                buttons &= ~(1u << b);
        }
        return true;
    }
    bool text(const std::string &value) {
        NSString *message =
            [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding];
        if (!message)
            return false;
        for (NSUInteger i = 0; i < message.length;) {
            UniChar chars[16];
            NSUInteger count = std::min<NSUInteger>(16, message.length - i);
            if (CFStringIsSurrogateHighCharacter([message characterAtIndex:i + count - 1]))
                --count;
            if (!count)
                return false;
            [message getCharacters:chars range:NSMakeRange(i, count)];
            for (bool down : {true, false}) {
                auto e = CGEventCreateKeyboardEvent(nullptr, 0, down);
                if (!e)
                    return false;
                CGEventKeyboardSetUnicodeString(e, count, chars);
                if (!submit(e))
                    return false;
            }
            i += count;
        }
        return true;
    }

  public:
#ifdef AD_TEST_EVENT_SINK
    MacSink(
        CGRect r, std::function<bool(CGEventRef)> record, std::function<bool()> focus = [] { return true; })
        : bounds(r), keyboardFocus(std::move(focus)), post(std::move(record)) {}
#else
    MacSink(const MacSink &) = delete;
    MacSink &operator=(const MacSink &) = delete;
    MacSink()
        : keyboardFocus([this] { return focused() && ready(); }), post([](CGEventRef event) {
              if (!CGPreflightPostEventAccess())
                  return false;
              CGEventPost(kCGHIDEventTap, event);
              return true;
          }) {}
    bool configureDisplay(CGDirectDisplayID displayId) {
        if (CGGetActiveDisplayList(0, nullptr, &displayCount) != kCGErrorSuccess)
            return false;
        display = displayId;
        if (!display || !CGDisplayIsActive(display) || CGDisplayIsInMirrorSet(display))
            return false;
        bounds = CGDisplayBounds(display);
        rotation = CGDisplayRotation(display);
        if (CGRectIsEmpty(bounds))
            return false;
        if (!CGPreflightPostEventAccess())
            CGRequestPostEventAccess();
        return ready();
    }
    bool configure(SCContentFilter *filter) {
        const bool fullDisplay = filter.style == SCShareableContentStyleDisplay;
        if (!fullDisplay)
            return false;
        if (CGGetActiveDisplayList(0, nullptr, &displayCount) != kCGErrorSuccess)
            return false;
        if (@available(macOS 15.2, *)) {
            auto included = filter.includedDisplays;
            display = selectedDisplay(fullDisplay, true, unsigned(included.count),
                                      included.firstObject.displayID, CGMainDisplayID(), displayCount);
        } else {
            display = selectedDisplay(fullDisplay, false, 0, 0, CGMainDisplayID(), displayCount);
        }
        if (!display || !CGDisplayIsActive(display) || CGDisplayIsInMirrorSet(display))
            return false;
        bounds = CGDisplayBounds(display);
        rotation = CGDisplayRotation(display);
        if (CGRectIsEmpty(bounds) || !CGSizeEqualToSize(filter.contentRect.size, bounds.size))
            return false;
        if (!CGPreflightPostEventAccess())
            CGRequestPostEventAccess();
        return ready();
    }
    bool ready() const {
        uint32_t count = 0;
        return display && CGDisplayIsActive(display) && !CGDisplayIsInMirrorSet(display) &&
               CGGetActiveDisplayList(0, nullptr, &count) == kCGErrorSuccess && count == displayCount &&
               rotation == CGDisplayRotation(display) &&
               CGRectEqualToRect(CGDisplayBounds(display), bounds) && CGPreflightPostEventAccess();
    }
#endif
    void sharePressedWith(MacSink &first) { held = first.held; }
    bool operator()(const Event &e, bool cleanup) {
        auto &modifiers = held->modifiers;
        @autoreleasepool {
            if (!cleanup && (std::holds_alternative<Key>(e) || std::holds_alternative<Text>(e)) &&
                !keyboardFocus())
                return false;
            if (auto b = std::get_if<Button>(&e))
                return mouse(b->point, b->button, b->down, cleanup);
            if (auto m = std::get_if<Move>(&e))
                return mouse(m->point, 0, false, false);
            if (auto wheel = std::get_if<Wheel>(&e)) {
                wheelX += wheel->dx * 36.;
                wheelY += wheel->dy * 36.;
                auto x = int(wheelX), y = int(wheelY);
                wheelX -= x;
                wheelY -= y;
                if (!x && !y)
                    return true;
                auto event = CGEventCreateScrollWheelEvent2(nullptr, kCGScrollEventUnitPixel, 2, y, x, 0);
                if (!event)
                    return false;
                CGEventSetLocation(event, point(wheel->point));
                return submit(event);
            }
            if (auto k = std::get_if<Key>(&e)) {
                auto native = nativeKey(k->usage);
                if (!native)
                    return false;
                auto previous = modifiers;
                if (k->usage >= 0xe0) {
                    unsigned bit = 1u << (k->usage - 0xe0);
                    if (k->down)
                        modifiers |= bit;
                    else
                        modifiers &= ~bit;
                }
                if (submit(CGEventCreateKeyboardEvent(nullptr, CGKeyCode(native->apple), k->down)))
                    return true;
                modifiers = previous;
                return false;
            }
            if (auto t = std::get_if<Text>(&e))
                return text(t->content);
            return false;
        }
    }
};
} // namespace ad::input
