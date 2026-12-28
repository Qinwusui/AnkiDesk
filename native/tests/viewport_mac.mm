#import <AppKit/AppKit.h>
#include <cassert>
#include <iostream>
// Capture local callbacks on an off-screen window; never send a system event.
using RTCMTLNSVideoView = NSView;
#include "../media/viewport_mac.hpp"
@interface TestWindow : NSWindow
@property(nonatomic, assign) BOOL focused;
@property(nonatomic, assign) BOOL simulateMini, simulateFullscreen, simulateResize, interceptPlacement;
@property(nonatomic, assign) NSRect proposed;
@property(nonatomic, assign) NSUInteger placements;
@end
@implementation TestWindow
- (BOOL)isKeyWindow {
    return self.focused;
}
- (BOOL)isMiniaturized {
    return self.simulateMini || [super isMiniaturized];
}
- (BOOL)inLiveResize {
    return self.simulateResize || [super inLiveResize];
}
- (NSWindowStyleMask)styleMask {
    return [super styleMask] | (self.simulateFullscreen ? NSWindowStyleMaskFullScreen : 0);
}
- (NSScreen *)screen {
    return self.simulateFullscreen ? NSScreen.screens.firstObject : [super screen];
}
- (NSRect)frame {
    return self.interceptPlacement ? self.proposed : [super frame];
}
- (void)setFrame:(NSRect)frame display:(BOOL)display {
    if (!self.interceptPlacement) {
        [super setFrame:frame display:display];
        return;
    }
    self.proposed = frame;
    self.placements++;
}
@end
@interface PinchFixture : NSObject
@end
@implementation PinchFixture
- (CGFloat)magnification { return 1; }
- (NSPoint)locationInWindow { return NSMakePoint(400, 300); }
@end
int main() {
    @autoreleasepool {
        [NSApplication sharedApplication];
        auto win = [[TestWindow alloc] initWithContentRect:NSMakeRect(0, 0, 800, 600)
                                                 styleMask:NSWindowStyleMaskTitled
                                                   backing:NSBackingStoreBuffered
                                                     defer:NO];
        win.releasedWhenClosed = NO;
        win.focused = YES;
        auto surface = [[NSView alloc] initWithFrame:win.contentView.bounds];
        auto area = [[ADViewport alloc] initWithFrame:win.contentView.bounds video:surface];
        win.contentView = area;
        [area enableLocalDisplays];
        [area enableLocalDisplays];
        assert(win.titlebarAccessoryViewControllers.count == 1);
        auto menu = (NSPopUpButton *)win.titlebarAccessoryViewControllers.firstObject.view;
        assert(menu.numberOfItems == NSInteger(NSScreen.screens.count + 1));
        assert(menu.enabled == (NSScreen.screens.count > 1));
        [area videoSizeChanged:CGSizeMake(1920, 1080)];
        std::vector<ad::input::Event> received;
        [area enableControl:[&](const ad::input::Frame &f) {
            received.push_back(ad::input::decode(f.pointer, f.bytes));
            return true;
        }
                     target:ad::input::KeyTarget::androidNavigation];
        // Control auto-enables on a focused key window.
        assert([area controlling]);
        NSView *pill = nil;
        NSView *handle = nil;
        NSPopUpButton *shortcuts = nil;
        NSButton *clipBtn = nil;
        NSButton *fileBtn = nil;
        NSButton *padBtn = nil;
        NSButton *dragBtn = nil;
        NSButton *disconnectBtn = nil;
        NSTextField *statusField = nil;
        for (NSView *sub in area.subviews) {
            if (sub != surface && sub.subviews.count > 0)
                pill = sub;
            else if (sub != surface && sub.subviews.count == 0)
                handle = sub;
        }
        assert(pill && handle && !pill.hidden && handle.hidden);
        for (NSView *sub in pill.subviews) {
            if ([sub isKindOfClass:NSPopUpButton.class])
                shortcuts = (NSPopUpButton *)sub;
            else if ([sub isKindOfClass:NSTextField.class])
                statusField = (NSTextField *)sub;
            else if ([sub isKindOfClass:NSButton.class]) {
                NSButton *b = (NSButton *)sub;
                assert(![b.title containsString:@"仅查看"] && ![b.title containsString:@"控制中"] &&
                       ![b.title containsString:@"启用控制"]);
                if ([b.title hasPrefix:@"剪贴板"])
                    clipBtn = b;
                else if ([b.title isEqual:@"发文件"])
                    fileBtn = b;
                else if (b.action == @selector(togglePad:))
                    padBtn = b;
                else if (b.action == @selector(togglePadDrag:))
                    dragBtn = b;
                else if ([b.title isEqual:@"断开"])
                    disconnectBtn = b;
            }
        }
        assert(shortcuts && statusField && clipBtn && fileBtn && padBtn && dragBtn && disconnectBtn);
        assert(clipBtn.hidden && fileBtn.hidden && !disconnectBtn.hidden);
        assert(clipBtn.imagePosition == NSImageOnly && fileBtn.imagePosition == NSImageOnly &&
               padBtn.imagePosition == NSImageOnly);
        assert(dragBtn.imagePosition == NSImageLeft && dragBtn.imageHugsTitle &&
               disconnectBtn.imagePosition == NSImageLeft && disconnectBtn.imageHugsTitle);
        // Set drop files and clipboard toggle callbacks and verify toolbar visibility + hitTest.
        size_t droppedCount = 0;
        [area setDropFiles:[&](const std::vector<std::string> &paths) { droppedCount += paths.size(); }];
        bool lastClip = true;
        unsigned clipToggles = 0;
        [area setClipboardToggle:[&](bool enabled) {
            lastClip = enabled;
            ++clipToggles;
        }
                         initial:YES];
        assert(!clipBtn.hidden && !fileBtn.hidden);
        [area updateToolbarMetrics:@"1080p 60fps · 12ms · 直连"];
        assert([statusField.stringValue isEqual:@"1080p 60fps · 12ms · 直连"]);
        // Verify toolbar layout hygiene: no overlapping visible subviews, generous icon/text padding.
        assert(clipBtn.frame.size.width >= 32 && fileBtn.frame.size.width >= 32);
        assert(disconnectBtn.frame.size.width >= disconnectBtn.fittingSize.width + 12);
        std::vector<NSRect> visibleFrames;
        for (NSView *sub in pill.subviews) {
            if (!sub.hidden)
                visibleFrames.push_back(sub.frame);
        }
        for (size_t a = 0; a < visibleFrames.size(); ++a)
            for (size_t b = a + 1; b < visibleFrames.size(); ++b)
                assert(!NSIntersectsRect(visibleFrames[a], visibleFrames[b]));
        NSPoint clipCenter = [area convertPoint:NSMakePoint(NSMidX(clipBtn.bounds), NSMidY(clipBtn.bounds))
                                       fromView:clipBtn];
        NSPoint clipInSuper = [area convertPoint:clipCenter toView:area.superview];
        assert([area hitTest:clipInSuper] == clipBtn);
        assert([clipBtn sendAction:clipBtn.action to:clipBtn.target]);
        assert(!lastClip && clipToggles == 1 && [clipBtn.title isEqual:@"剪贴板: 停"] &&
               clipBtn.imagePosition == NSImageOnly);
        [area updateClipboardState:YES];
        assert([clipBtn.title isEqual:@"剪贴板: 开"] && clipBtn.imagePosition == NSImageOnly);
        [area setPadEnabled:YES];
        assert(padBtn.imagePosition == NSImageOnly && dragBtn.imagePosition == NSImageLeft);
        assert([dragBtn sendAction:dragBtn.action to:dragBtn.target]);
        assert([dragBtn.title isEqual:@"松开"] && dragBtn.imagePosition == NSImageLeft);
        assert([dragBtn sendAction:dragBtn.action to:dragBtn.target]);
        assert([dragBtn.title isEqual:@"拖动"] && dragBtn.imagePosition == NSImageLeft);
        assert(received.size() == 2 && std::get<ad::input::Button>(received[0]).down &&
               !std::get<ad::input::Button>(received[1]).down);
        received.clear();
        [area setPadEnabled:NO];
        assert(padBtn.imagePosition == NSImageOnly);
        // Verify collapse -> handle hitTest -> expand.
        [area collapseToolbarIfAway:nil];
        assert(pill.hidden && !handle.hidden);
        NSPoint handleCenter = NSMakePoint(NSMidX(handle.frame), NSMidY(handle.frame));
        NSPoint handleInSuper = [area convertPoint:handleCenter toView:area.superview];
        assert([area hitTest:handleInSuper] == handle);
        [area expandToolbar];
        assert(!pill.hidden && handle.hidden);

        auto pointer = [&](NSEventType type, double x, double y) {
            return [NSEvent mouseEventWithType:type
                                      location:NSMakePoint(x, y)
                                 modifierFlags:0
                                     timestamp:1
                                  windowNumber:win.windowNumber
                                       context:nil
                                   eventNumber:0
                                    clickCount:1
                                      pressure:1];
        };
        auto key = [&](unsigned code, NSEventModifierFlags flags) {
            return [NSEvent keyEventWithType:NSEventTypeKeyDown
                                    location:NSZeroPoint
                               modifierFlags:flags
                                   timestamp:1
                                windowNumber:win.windowNumber
                                     context:nil
                                  characters:@""
                 charactersIgnoringModifiers:@""
                                   isARepeat:NO
                                     keyCode:code];
        };
        auto pressF8 = [&] { [area keyDown:key(100, 0)]; };
        // Test the paste callback without reading file URLs from the user's pasteboard.
        [area setDropFiles:nullptr];
        unsigned pastes = 0;
        [area setFilePaste:[&] {
            ++pastes;
            return true;
        }];
        [win makeFirstResponder:area];
        assert([area performKeyEquivalent:key(9, NSEventModifierFlagCommand)] && pastes == 1);
        assert(![area controlling]);
        win.focused = NO;
        [area performKeyEquivalent:key(9, NSEventModifierFlagCommand)];
        assert(pastes == 1);
        win.focused = YES;
        // Re-gaining focus auto-resumes control when user did not pause via F8.
        [area gainedFocus:nil];
        assert([area controlling]);
        [area mouseDown:pointer(NSEventTypeLeftMouseDown, 400, 20)];
        assert(received.empty()); // Outside letterboxed video frame
        [area mouseDown:pointer(NSEventTypeLeftMouseDown, 400, 300)];
        [area mouseDragged:pointer(NSEventTypeLeftMouseDragged, 420, 300)];
        [area mouseUp:pointer(NSEventTypeLeftMouseUp, 810, 300)];
        assert(received.size() == 3 && std::get<ad::input::Button>(received[0]).point.x == .5 &&
               std::get<ad::input::Move>(received[1]).point.x > .5 &&
               !std::get<ad::input::Button>(received[2]).down);
        [area rightMouseDown:pointer(NSEventTypeRightMouseDown, 300, 300)];
        [area rightMouseUp:pointer(NSEventTypeRightMouseUp, 300, 300)];
        [area setMarkedText:@"pin" selectedRange:NSMakeRange(0, 3) replacementRange:NSMakeRange(0, 0)];
        assert(received.size() == 5 && area.hasMarkedText);
        [area insertText:@"拼🙂" replacementRange:NSMakeRange(NSNotFound, 0)];
        assert(std::get<ad::input::Text>(received.back()).content == "拼🙂");
        [area keyDown:key(0, NSEventModifierFlagCommand)];
        assert(received.size() == 10 && std::get<ad::input::Key>(received[6]).usage == 0xe0 &&
               std::get<ad::input::Key>(received[7]).usage == 4 &&
               !std::get<ad::input::Key>(received[9]).down);
        [area mouseDown:pointer(NSEventTypeLeftMouseDown, 200, 200)];
        // F8 forwards to remote peer instead of toggling view-only mode.
        pressF8();
        assert([area controlling] && received.size() == 12 &&
               std::get<ad::input::Key>(received.back()).usage == 0x41 &&
               std::get<ad::input::Key>(received.back()).down);
        // Losing focus releases held inputs; regaining focus auto-resumes control.
        win.focused = NO;
        [[NSNotificationCenter defaultCenter] postNotificationName:NSWindowDidResignKeyNotification
                                                            object:win];
        assert(![area controlling] && received.size() == 14 &&
               !std::get<ad::input::Key>(received[12]).down &&
               !std::get<ad::input::Button>(received[13]).down);
        [area insertText:@"not sent" replacementRange:NSMakeRange(0, 0)];
        assert(received.size() == 14);
        win.focused = YES;
        [[NSNotificationCenter defaultCenter] postNotificationName:NSWindowDidBecomeKeyNotification
                                                            object:win];
        assert([area controlling]);
        [area mouseDown:pointer(NSEventTypeLeftMouseDown, 400, 300)];
        assert(received.size() == 15);
        [[NSNotificationCenter defaultCenter] postNotificationName:NSWindowDidChangeScreenNotification
                                                            object:win];
        assert(received.size() == 16 && !std::get<ad::input::Button>(received.back()).down && [area controlling]);
        [area insertText:@"active" replacementRange:NSMakeRange(0, 0)];
        assert(received.size() == 17);
        namespace i = ad::input;
        auto press = [&] { [area mouseDown:pointer(NSEventTypeLeftMouseDown, 400, 300)]; };
        auto post = [&](NSNotificationName name) {
            [NSNotificationCenter.defaultCenter postNotificationName:name object:win];
        };
        auto topology = [&] {
            [area refreshDisplays:[NSNotification notificationWithName:NSApplicationDidChangeScreenParametersNotification
                                                                 object:NSApp]];
        };
        auto pinch = (NSEvent *)(id)[PinchFixture new];
        [area magnifyWithEvent:pinch];
        assert(surface.frame.size.width == 1600);
        press();
        [area keyDown:key(123, 0)];
        [area setMarkedText:@"pin" selectedRange:NSMakeRange(0, 3) replacementRange:NSMakeRange(0, 0)];
        assert(received.size() == 19 && std::get<i::Key>(received.back()).down && area.hasMarkedText);
        post(NSWindowDidChangeBackingPropertiesNotification);
        assert(!area.hasMarkedText && area.controlling && received.size() == 21);
        assert(!std::get<i::Key>(received[19]).down && !std::get<i::Button>(received[20]).down);
        assert(surface.frame.size.width == 800);
        press();
        [area videoSizeChanged:CGSizeMake(1080, 1920)];
        assert(area.controlling && received.size() == 23 && !std::get<i::Button>(received.back()).down);
        [area mouseDown:pointer(NSEventTypeLeftMouseDown, 50, 300)];
        assert(received.size() == 23);
        press();
        auto center = std::get<i::Button>(received.back()).point;
        assert(received.size() == 24 && center.x == .5f && center.y == .5f);
        [area videoSizeChanged:CGSizeMake(NAN, 1920)];
        [area videoSizeChanged:CGSizeMake(720, 1280)];
        assert(area.controlling && received.size() == 24);
        [area videoSizeChanged:CGSizeMake(1920, 1080)];
        assert(area.controlling && received.size() == 25 && !std::get<i::Button>(received.back()).down);
        assert(!win.visible && NSScreen.screens.count);
        press();
        win.interceptPlacement = YES;
        NSRect missing = NSMakeRect(-200000, 200000, 1500, 1300);
        win.proposed = missing;
        win.simulateMini = YES;
        topology();
        [area repairPlacement];
        assert(!win.placements && !area.controlling && received.size() == 27);
        win.simulateMini = NO;
        post(NSWindowDidDeminiaturizeNotification);
        win.simulateResize = YES;
        [area repairPlacement];
        assert(!win.placements);
        win.simulateResize = NO;
        post(NSWindowDidEndLiveResizeNotification);
        [area performKeyEquivalent:key(9, NSEventModifierFlagCommand)];
        [area magnifyWithEvent:pinch];
        assert(!area.controlling && pastes == 1 && surface.frame.size.width == 800);
        [area repairPlacement];
        [area repairPlacement];
        BOOL contained = NO;
        for (NSScreen *screen in NSScreen.screens)
            contained |= NSContainsRect(screen.visibleFrame, win.proposed);
        assert(contained && win.placements == 1 && area.controlling);
        win.simulateFullscreen = YES;
        win.proposed = NSScreen.screens.firstObject.frame;
        topology();
        [area repairPlacement];
        assert(win.placements == 1 && area.controlling);
        win.simulateFullscreen = NO;
        win.proposed = missing;
        post(NSWindowDidExitFullScreenNotification);
        [area repairPlacement];
        assert(win.placements == 2 && area.controlling && received.size() == 27);
        win.proposed = missing;
        post(NSWindowDidChangeScreenNotification);
        [area repairPlacement];
        assert(win.placements == 2);
        win.interceptPlacement = NO;
        auto drain = [&] {
            __block bool done = false;
            dispatch_async(dispatch_get_main_queue(), ^{ done = true; });
            auto deadline = [NSDate dateWithTimeIntervalSinceNow:1];
            while (!done && deadline.timeIntervalSinceNow > 0)
                [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.002]];
            assert(done);
        };
        drain();
        press();
        [area enqueueVideoSize:CGSizeMake(1280, 720) remapped:NO forSurface:surface];
        assert(area.controlling);
        [area mouseUp:pointer(NSEventTypeLeftMouseUp, 400, 300)];
        drain();
        assert(area.controlling && received.size() == 29 && !std::get<i::Button>(received.back()).down);
        press();
        [area enqueueVideoSize:CGSizeMake(720, 1280) remapped:YES forSurface:surface];
        [area enqueueVideoSize:CGSizeMake(1280, 720) remapped:YES forSurface:surface];
        [area mouseUp:pointer(NSEventTypeLeftMouseUp, 300, 200)];
        [area mouseMoved:pointer(NSEventTypeMouseMoved, 300, 200)];
        drain();
        auto up = std::get<i::Button>(received.back());
        assert(area.controlling && !up.down && up.point.x == .5f);
        assert(surface.frame.size.width == 800);
        const auto afterRemap = received.size();
        [area enqueueVideoSize:CGSizeMake(720, 1280) remapped:YES forSurface:[NSView new]];
        drain();
        assert(area.controlling && received.size() == afterRemap && surface.frame.size.width == 800);
        assert([shortcuts isKindOfClass:NSPopUpButton.class] && shortcuts.enabled &&
               shortcuts.action == @selector(chooseShortcut:) && shortcuts.target == area);
        assert(shortcuts.numberOfItems == 15 && [[shortcuts itemAtIndex:0].title isEqual:@"发送按键"]);
        auto choose = [&](NSInteger tag) {
            assert([shortcuts selectItemWithTag:tag]);
            assert([shortcuts sendAction:shortcuts.action to:shortcuts.target]);
        };
        for (int tag = 1; tag <= 3; ++tag) {
            choose(tag);
            assert(std::get<i::System>(received.back()).action == unsigned(tag));
        }
        assert(received.size() == afterRemap + 3);
        choose(7); // Remote Ctrl+V must not ask the local file-paste provider.
        assert(pastes == 1 && received.size() == afterRemap + 7 &&
               std::get<i::Key>(received[afterRemap + 3]).usage == 0xe0 &&
               std::get<i::Key>(received[afterRemap + 4]).usage == 25 &&
               !std::get<i::Key>(received[afterRemap + 6]).down);
        [area setMarkedText:@"pin" selectedRange:NSMakeRange(0, 3) replacementRange:NSMakeRange(0, 0)];
        choose(1);
        [area unmarkText];
        win.focused = NO;
        choose(2);
        win.focused = YES;
        assert(received.size() == afterRemap + 7);
        [area setSuspended:YES];
        choose(3);
        assert(!shortcuts.enabled && received.size() == afterRemap + 7);
        [area setSuspended:NO];
        assert(shortcuts.enabled && [area controlling]);
        choose(4);
        assert(shortcuts.enabled && received.size() > afterRemap + 7);
        unsigned chosen = 0;
        [area displayMenu:2 index:0 choose:[&](unsigned mask) { chosen = mask; }];
        NSPopUpButton *screens = nil;
        for (NSView *sub in pill.subviews)
            if ([sub isKindOfClass:NSPopUpButton.class] && sub != shortcuts)
                screens = (NSPopUpButton *)sub;
        assert(screens && screens.numberOfItems == 5);
        [screens selectItemAtIndex:4];
        [area chooseDisplay:screens];
        assert(chosen == ad::display::joinScreens);
        [area setSuspended:YES];
        [screens selectItemAtIndex:2];
        [area chooseDisplay:screens];
        assert(!screens.enabled && chosen == ad::display::joinScreens);
        [area setSuspended:NO];
        [area chooseDisplay:screens];
        assert(chosen == 2 && screens.enabled);
        auto second = [[NSView alloc] initWithFrame:NSZeroRect];
        [area stitch:@[ surface, second ]
              frames:@[
                  [NSValue valueWithRect:NSMakeRect(0, 0, .5, 1)],
                  [NSValue valueWithRect:NSMakeRect(.5, 0, .5, 1)]
              ]
              extent:CGSizeMake(3840, 1080)];
        [area videoSizeChanged:CGSizeMake(1920, 1080)];
        assert(surface.frame.size.width == 400 && second.frame.origin.x == 400 &&
               second.frame.size.height == 225);
        [area releaseSurfaces];
        [area videoSizeChanged:CGSizeMake(720, 1280)];
        assert(!surface.superview && !second.superview && !screens.enabled);
        [area setSuspended:NO];
        assert(!screens.enabled);
        assert(![area restoreSurfaces:@[ surface ]]);
        assert(([area restoreSurfaces:@[ surface, second ]]));
        assert(!screens.enabled && surface.frame.size.width == 400 && second.frame.origin.x == 400);
        [area setSuspended:NO];
        assert(screens.enabled && ![area restoreSurfaces:@[ surface ]]);
        win.interceptPlacement = YES;
        win.proposed = missing;
        topology();
        [area disconnect];
        [area repairPlacement];
        assert(win.placements == 2);
        win.interceptPlacement = NO;
        assert(!menu.enabled && !menu.target);
        assert(!shortcuts.enabled && !shortcuts.target && !shortcuts.action);
        (void)droppedCount;
        for (auto target : {i::KeyTarget::mac, i::KeyTarget::desktop, i::KeyTarget::android}) {
            auto next = [[ADViewport alloc] initWithFrame:area.bounds video:[NSView new]];
            win.contentView = next;
            [next enableControl:[&](const i::Frame &f) {
                received.push_back(i::decode(f.pointer, f.bytes));
                return true;
            }
                         target:target];
            NSPopUpButton *nextMenu = nil;
            for (NSView *sub in next.subviews)
                if (sub.subviews.count > 0)
                    for (NSView *inner in sub.subviews)
                        if ([inner isKindOfClass:NSPopUpButton.class])
                            nextMenu = (NSPopUpButton *)inner;
            assert(nextMenu && nextMenu.numberOfItems == 11 && ![nextMenu selectItemWithTag:1] &&
                   ![nextMenu selectItemWithTag:2] && ![nextMenu selectItemWithTag:3]);
            [win makeFirstResponder:next];
            assert([next controlling]);
            assert([nextMenu selectItemWithTag:5]);
            auto n = received.size();
            assert([nextMenu sendAction:nextMenu.action to:nextMenu.target] && received.size() == n + 4);
            assert(std::get<i::Key>(received[n]).usage == (target == i::KeyTarget::mac ? 0xe3u : 0xe0u));
            assert(std::get<i::Key>(received[n + 1]).usage == 6 && !std::get<i::Key>(received.back()).down);
            if (target == i::KeyTarget::mac) {
                auto start = received.size();
                [next flagsChanged:key(55, NSEventModifierFlagCommand)];
                assert([next performKeyEquivalent:key(8, NSEventModifierFlagCommand)]);
                [next flagsChanged:key(55, 0)];
                assert(received.size() == start + 4 && std::get<i::Key>(received[start + 2]).usage == 6 &&
                       !std::get<i::Key>(received[start + 2]).down && !std::get<i::Key>(received.back()).down);
                [next keyUp:key(8, 0)]; // a late keyUp must not release twice
                assert(received.size() == start + 4);
                assert([nextMenu sendAction:nextMenu.action to:nextMenu.target] && received.size() == start + 8);
            }
            auto count = received.size();
            [next setFilePaste:[&] { ++pastes; return true; }];
            auto priorPastes = pastes;
            [next setMarkedText:@"候选" selectedRange:NSMakeRange(0, 2) replacementRange:NSMakeRange(0, 0)];
            [next doCommandBySelector:@selector(insertNewline:)];
            [next performKeyEquivalent:key(9, NSEventModifierFlagCommand)];
            assert(pastes == priorPastes && [next controlling] && received.size() == count);
            auto prefix = [@"" stringByPaddingToLength:4095 withString:@"m" startingAtIndex:0];
            auto commit = [prefix stringByAppendingString:@"🙂中文"];
            [next insertText:commit replacementRange:NSMakeRange(NSNotFound, 0)];
            assert(![next hasMarkedText] && received.size() == count + 2);
            assert(std::get<i::Text>(received[count]).content == std::string(4095, 'm'));
            assert(std::get<i::Text>(received[count + 1]).content == "🙂中文");
            [next disconnect];
        }
        [win close];
        std::cout << "PASS offscreen AppKit viewport: auto-control, F8 pause/resume, toolbar pill/handle hitTest, "
                     "metrics, clipboard toggle, drag, right click, IME commit, Android Cmd+A, explicit system "
                     "actions, peer editing keys, pinch, rotation, scale, unplug, deferred placement, fullscreen, "
                     "IME isolation, long commits, command release, pause and release\n";
    }
}
