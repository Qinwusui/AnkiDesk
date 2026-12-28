#pragma once
#include "window_placement.hpp"
#include "trackpad_mac.hpp"
#include "../ui/desktop_theme.hpp"
#include <array>
#include <atomic>
#include <string>
#include <vector>
#include "../session/input_session.hpp"

// The containing view clips the enlarged Metal surface. A pinch is always
// local even during authorized remote input.
@interface ADViewport : NSView <NSTextInputClient, NSDraggingDestination> {
    ad::input::ViewerInput remote;
    std::function<bool()> pasteFiles;
    std::function<void(const std::vector<std::string> &)> dropFiles;
    std::function<void(bool)> toggleClipboard;
    NSView *toolbarPill, *toolbarHandle;
    NSTextField *statusLabel;
    NSButton *clipButton, *fileButton, *disconnectButton;
    NSButton *padButton, *dragButton;
    ADPadCursor *padCursor;
    ADScreenPadRecognizer *screenPad;
    ad::display::VirtualTrackpad pad;
    BOOL padEnabled, mousePadContact;
    NSPopUpButton *localDisplays, *remoteDisplays, *shortcutMenu;
    NSTimer *toolbarTimer;
    NSOpenPanel *filePicker;
    BOOL toolbarExpanded, clipboardAutoOn, controlEnabled, draggingFiles;
    NSTrackingArea *hoverArea;
    std::function<void(unsigned)> chooseDisplays;
    NSString *marked;
    std::array<bool, 256> commandKeys;
    BOOL interpretingMarked;
    NSString *screenName;
    BOOL suspended, repairPending, needsRepair, repairOnExit, placing;
    std::atomic_uint pendingMappings;
    ad::display::Viewport geometry;
    CGSize videoSize;
    RTCMTLNSVideoView *surface;
    NSArray<RTCMTLNSVideoView *> *tiles;
    NSArray<NSValue *> *tileRects;
}
- (instancetype)initWithFrame:(NSRect)frame video:(RTCMTLNSVideoView *)video;
- (void)videoSizeChanged:(CGSize)size;
- (void)enqueueVideoSize:(CGSize)size remapped:(BOOL)changed forSurface:(RTCMTLNSVideoView *)target;
- (void)displayMappingChanged:(NSNotification *)notification;
- (void)repairPlacement;
- (void)releaseSurfaces;
- (BOOL)restoreSurfaces:(NSArray<RTCMTLNSVideoView *> *)views;
- (void)stitch:(NSArray *)surfaces frames:(NSArray *)frames extent:(CGSize)size;
- (void)enableControl:(std::function<bool(const ad::input::Frame &)>)send target:(ad::input::KeyTarget)target;
- (void)chooseShortcut:(NSPopUpButton *)sender;
- (void)setFilePaste:(std::function<bool()>)request;
- (void)setDropFiles:(std::function<void(const std::vector<std::string> &)>)cb;
- (void)setClipboardToggle:(std::function<void(bool)>)cb initial:(BOOL)enabled;
- (void)updateToolbarMetrics:(NSString *)summary;
- (void)updateClipboardState:(BOOL)autoEnabled;
- (void)setSuspended:(BOOL)value;
- (void)disconnect;
- (BOOL)remoteHealthy;
- (void)enableLocalDisplays;
- (void)displayMenu:(unsigned)count index:(unsigned)index choose:(std::function<void(unsigned)>)choose;
- (void)lostFocus:(NSNotification *)notification;
- (void)gainedFocus:(NSNotification *)notification;
- (BOOL)controlling;
- (void)refreshPad;
@end

@implementation ADViewport
- (instancetype)initWithFrame:(NSRect)frame video:(RTCMTLNSVideoView *)video {
    if ((self = [super initWithFrame:frame])) {
        self.wantsLayer = YES;
        self.layer.masksToBounds = YES;
        self.layer.backgroundColor = NSColor.blackColor.CGColor;
        surface = video;
        videoSize = CGSizeMake(1920, 1080);
        clipboardAutoOn = YES;
        toolbarExpanded = YES;
        controlEnabled = NO;
        [self addSubview:surface];
        [self buildToolbar];
        [self registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
        [self scheduleToolbarCollapse];
    }
    return self;
}
- (BOOL)isDarkToolbar {
    return ad::theme::isDark();
}
- (void)setButton:(NSButton *)btn title:(NSString *)title imageOnly:(BOOL)only {
    if (!btn)
        return;
    btn.title = title;
    btn.imagePosition = only ? NSImageOnly : NSImageLeft;
    btn.imageHugsTitle = YES;
    [btn setAccessibilityLabel:title];
}
- (void)styleSymbol:(NSButton *)btn name:(NSString *)symbol imageOnly:(BOOL)only {
    if (@available(macOS 11.0, *)) {
        NSImage *img = [NSImage imageWithSystemSymbolName:symbol accessibilityDescription:btn.title];
        if (img) {
            auto cfg = [NSImageSymbolConfiguration configurationWithPointSize:12.5 weight:NSFontWeightMedium];
            NSImage *styled = [img imageWithSymbolConfiguration:cfg];
            if (!only && styled) {
                NSSize sz = styled.size;
                const CGFloat gap = 5.0;
                NSImage *padded = [NSImage imageWithSize:NSMakeSize(sz.width + gap, sz.height)
                                                 flipped:NO
                                          drawingHandler:^BOOL(NSRect) {
                    [styled drawInRect:NSMakeRect(0, 0, sz.width, sz.height)];
                    return YES;
                }];
                [padded setTemplate:YES];
                btn.image = padded;
            } else {
                btn.image = styled;
            }
            btn.imagePosition = only ? NSImageOnly : NSImageLeft;
            btn.imageHugsTitle = YES;
            [btn setAccessibilityLabel:btn.title];
        }
    }
}
- (void)styleButton:(NSButton *)btn tone:(int)tone {
    if (!btn)
        return;
    if (btn == clipButton || btn == fileButton || btn == padButton)
        btn.imagePosition = NSImageOnly;
    else if (btn == dragButton || btn == disconnectButton) {
        btn.imagePosition = NSImageLeft;
        btn.imageHugsTitle = YES;
    }
    const BOOL dark = [self isDarkToolbar];
    btn.wantsLayer = YES;
    btn.layer.borderWidth = 1.0;
    if (tone == 3) { // danger
        btn.layer.backgroundColor = (dark ? [NSColor colorWithRed:0.863 green:0.149 blue:0.149 alpha:1.0]
                                          : [NSColor colorWithRed:0.784 green:0.118 blue:0.118 alpha:1.0]).CGColor;
        btn.layer.borderColor = btn.layer.backgroundColor;
        btn.contentTintColor = NSColor.whiteColor;
    } else if (tone == 1) { // active teal
        btn.layer.backgroundColor = (dark ? [NSColor colorWithRed:0.063 green:0.157 blue:0.153 alpha:1.0]
                                          : [NSColor colorWithRed:0.906 green:0.961 blue:0.953 alpha:1.0]).CGColor;
        btn.layer.borderColor = (dark ? [NSColor colorWithRed:0.114 green:0.353 blue:0.329 alpha:1.0]
                                      : [NSColor colorWithRed:0.659 green:0.863 blue:0.839 alpha:1.0]).CGColor;
        btn.contentTintColor = dark ? [NSColor colorWithRed:0.078 green:0.722 blue:0.651 alpha:1.0]
                                    : [NSColor colorWithRed:0.047 green:0.455 blue:0.424 alpha:1.0];
    } else if (tone == 2) { // warning paused
        btn.layer.backgroundColor = (dark ? [NSColor colorWithRed:0.157 green:0.122 blue:0.055 alpha:1.0]
                                          : [NSColor colorWithRed:0.996 green:0.957 blue:0.902 alpha:1.0]).CGColor;
        btn.layer.borderColor = (dark ? [NSColor colorWithRed:0.541 green:0.369 blue:0.086 alpha:1.0]
                                      : [NSColor colorWithRed:0.902 green:0.729 blue:0.400 alpha:1.0]).CGColor;
        btn.contentTintColor = dark ? [NSColor colorWithRed:0.961 green:0.620 blue:0.043 alpha:1.0]
                                    : [NSColor colorWithRed:0.706 green:0.325 blue:0.035 alpha:1.0];
    } else { // neutral matte button
        btn.layer.backgroundColor = (dark ? [NSColor colorWithRed:0.118 green:0.137 blue:0.169 alpha:1.0]
                                          : [NSColor colorWithRed:0.945 green:0.957 blue:0.965 alpha:1.0]).CGColor;
        btn.layer.borderColor = (dark ? [NSColor colorWithRed:0.169 green:0.192 blue:0.235 alpha:1.0]
                                      : [NSColor colorWithRed:0.835 green:0.867 blue:0.894 alpha:1.0]).CGColor;
        btn.contentTintColor = dark ? [NSColor colorWithRed:0.835 green:0.867 blue:0.894 alpha:1.0]
                                    : [NSColor colorWithRed:0.067 green:0.086 blue:0.098 alpha:1.0];
    }
}
- (void)applyToolbarTheme {
    const BOOL dark = [self isDarkToolbar];
    if (toolbarHandle) {
        toolbarHandle.layer.backgroundColor = (dark ? [NSColor colorWithRed:0.078 green:0.090 blue:0.110 alpha:0.96]
                                                    : [NSColor colorWithRed:1.0 green:1.0 blue:1.0 alpha:0.98]).CGColor;
        toolbarHandle.layer.borderColor = (dark ? [NSColor colorWithRed:0.078 green:0.722 blue:0.651 alpha:0.75]
                                                : [NSColor colorWithRed:0.047 green:0.455 blue:0.424 alpha:0.75]).CGColor;
    }
    if (toolbarPill) {
        toolbarPill.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        toolbarPill.layer.backgroundColor = (dark ? [NSColor colorWithRed:0.078 green:0.090 blue:0.110 alpha:0.96]
                                                  : [NSColor colorWithRed:1.0 green:1.0 blue:1.0 alpha:0.98]).CGColor;
        toolbarPill.layer.borderColor = (dark ? [NSColor colorWithRed:0.169 green:0.192 blue:0.235 alpha:1.0]
                                              : [NSColor colorWithRed:0.835 green:0.867 blue:0.894 alpha:1.0]).CGColor;
    }
    if (statusLabel) {
        statusLabel.textColor = dark ? [NSColor colorWithRed:0.929 green:0.945 blue:0.949 alpha:1.0]
                                     : [NSColor colorWithRed:0.067 green:0.086 blue:0.098 alpha:1.0];
    }
    [self styleButton:clipButton tone:clipboardAutoOn ? 1 : 2];
    [self styleButton:fileButton tone:0];
    [self styleButton:disconnectButton tone:3];
    [self styleButton:padButton tone:padEnabled ? 1 : 0];
    [self styleButton:dragButton tone:pad.dragging() ? 1 : 0];
}
- (void)viewDidChangeEffectiveAppearance {
    [super viewDidChangeEffectiveAppearance];
    [self applyToolbarTheme];
}
- (NSButton *)makePillButton:(NSString *)title width:(CGFloat)width action:(SEL)sel danger:(BOOL)danger {
    NSButton *btn = [[NSButton alloc] initWithFrame:NSMakeRect(0, 0, width, 32)];
    btn.title = title;
    btn.bordered = NO;
    btn.wantsLayer = YES;
    btn.layer.cornerRadius = 16;
    btn.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    btn.target = self;
    btn.action = sel;
    [self styleButton:btn tone:danger ? 3 : 0];
    return btn;
}
- (void)buildToolbar {
    toolbarHandle = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 76, 8)];
    toolbarHandle.wantsLayer = YES;
    toolbarHandle.layer.cornerRadius = 4;
    toolbarHandle.layer.borderWidth = 1.0;
    toolbarHandle.hidden = YES;
    NSClickGestureRecognizer *expand = [[NSClickGestureRecognizer alloc] initWithTarget:self
                                                                                 action:@selector(expandToolbar)];
    [toolbarHandle addGestureRecognizer:expand];
    [self addSubview:toolbarHandle];

    toolbarPill = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 560, 46)];
    toolbarPill.wantsLayer = YES;
    toolbarPill.layer.cornerRadius = 23;
    toolbarPill.layer.borderWidth = 1.0;

    statusLabel = [NSTextField labelWithString:@"连接中"];
    statusLabel.font = [NSFont monospacedDigitSystemFontOfSize:11.5 weight:NSFontWeightMedium];
    statusLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [toolbarPill addSubview:statusLabel];

    clipButton = [self makePillButton:@"剪贴板: 开" width:34 action:@selector(onToggleClipboard:) danger:NO];
    clipButton.toolTip = @"双向剪贴板同步：开";
    [self styleSymbol:clipButton name:@"doc.on.clipboard" imageOnly:YES];
    clipButton.hidden = YES;
    [toolbarPill addSubview:clipButton];

    fileButton = [self makePillButton:@"发文件" width:34 action:@selector(onSendFile:) danger:NO];
    fileButton.toolTip = @"发送文件或文件夹";
    [self styleSymbol:fileButton name:@"arrow.up.doc" imageOnly:YES];
    fileButton.hidden = YES;
    [toolbarPill addSubview:fileButton];

    disconnectButton = [self makePillButton:@"断开" width:86 action:@selector(onDisconnect:) danger:YES];
    disconnectButton.toolTip = @"断开远程会话";
    [self styleSymbol:disconnectButton name:@"phone.down.fill" imageOnly:NO];
    [toolbarPill addSubview:disconnectButton];

    [self applyToolbarTheme];
    [self addSubview:toolbarPill];
    [self layoutToolbar];
}
- (void)layoutToolbar {
    if (!toolbarPill || !toolbarHandle)
        return;
    const CGFloat W = self.bounds.size.width;
    toolbarHandle.frame = NSMakeRect(std::round((W - 76) * 0.5), 4, 76, 7);

    auto fitWidth = [](NSButton *b, CGFloat minW) -> CGFloat {
        return b ? std::max(minW, std::ceil(b.fittingSize.width) + 26.0) : minW;
    };
    const CGFloat dragW = fitWidth(dragButton, 84.0);
    const CGFloat discW = fitWidth(disconnectButton, 86.0);

    // Truncate the changing metrics before splitting off the control group;
    // never push just the disconnect button into a row of its own.
    struct Slot {
        NSView *view;
        CGFloat width, height;
    };
    const CGFloat gap = 10.0, padX = 16.0, rowH = 46.0;
    Slot items[] = {{remoteDisplays, 128, 28}, {statusLabel, 0, 18}, {clipButton, 34, 32},
                    {fileButton, 34, 32}, {shortcutMenu, 104, 28}, {padButton, 34, 32},
                    {dragButton, dragW, 32}, {disconnectButton, discW, 32}};
    CGFloat fixed = padX * 2.0 - gap, controls = 0;
    for (const auto &slot : items) {
        if (slot.view && !slot.view.hidden) {
            fixed += slot.width + gap;
            if (slot.view == padButton || slot.view == dragButton || slot.view == disconnectButton)
                controls += slot.width + gap;
        }
    }
    const CGFloat limit = W - 16.0;
    const bool split = limit < fixed + 80.0;
    const CGFloat maxStatus = std::clamp(limit - fixed + (split ? controls : 0), 80., 210.);
    const CGFloat idealStatus = statusLabel ? std::ceil(statusLabel.fittingSize.width) + 8.0 : 80.0;
    const CGFloat available = std::clamp(idealStatus, 64., maxStatus);
    CGFloat x = padX, y = 0, totalW = 0;
    for (auto &slot : items) {
        NSView *v = slot.view;
        if (!v || v.hidden)
            continue;
        if (v == statusLabel)
            slot.width = available;
        if (x > padX && ((split && v == padButton) || x + slot.width + padX > limit)) {
            x = padX;
            y += rowH;
        }
        v.frame = NSMakeRect(x, y + (rowH - slot.height) / 2.0, slot.width, slot.height);
        x += slot.width + gap;
        totalW = std::max(totalW, x - gap + padX);
    }
    toolbarPill.layer.cornerRadius = y > 0 ? 16.0 : 23.0;
    toolbarPill.frame = NSMakeRect(std::round((W - totalW) * 0.5), 8, totalW, y + rowH);
    if (y == rowH && padButton && padButton.frame.origin.y >= rowH) {
        const CGFloat offset = std::round((totalW - (controls - gap) - padX * 2.0) / 2.0);
        for (auto &slot : items) {
            if (slot.view && !slot.view.hidden && slot.view.frame.origin.y >= rowH)
                slot.view.frame = NSOffsetRect(slot.view.frame, offset, 0);
        }
    }
    toolbarPill.hidden = !toolbarExpanded;
    toolbarHandle.hidden = toolbarExpanded;
    if (toolbarPill.superview == self)
        [self addSubview:toolbarPill positioned:NSWindowAbove relativeTo:nil];
    if (toolbarHandle.superview == self)
        [self addSubview:toolbarHandle positioned:NSWindowAbove relativeTo:nil];
}
- (void)scheduleToolbarCollapse {
    [toolbarTimer invalidate];
    toolbarTimer = [NSTimer scheduledTimerWithTimeInterval:2.5
                                                    target:self
                                                  selector:@selector(collapseToolbarIfAway:)
                                                  userInfo:nil
                                                   repeats:NO];
}
- (void)expandToolbar {
    [self applyToolbarTheme];
    if (!toolbarExpanded) {
        toolbarExpanded = YES;
        [self layoutToolbar];
    }
    [self scheduleToolbarCollapse];
}
- (void)collapseToolbarIfAway:(NSTimer *)timer {
    toolbarTimer = nil;
    if (!self.window || draggingFiles)
        return;
    NSPoint local = [self convertPoint:self.window.mouseLocationOutsideOfEventStream fromView:nil];
    if (NSPointInRect(local, NSInsetRect(toolbarPill.frame, -10, -10))) {
        [self scheduleToolbarCollapse];
        return;
    }
    toolbarExpanded = NO;
    [self layoutToolbar];
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (hoverArea)
        [self removeTrackingArea:hoverArea];
    hoverArea = [[NSTrackingArea alloc]
        initWithRect:self.bounds
             options:NSTrackingMouseMoved | NSTrackingActiveAlways | NSTrackingInVisibleRect
               owner:self
            userInfo:nil];
    [self addTrackingArea:hoverArea];
}
- (void)onToggleClipboard:(id)sender {
    clipboardAutoOn = !clipboardAutoOn;
    [self setButton:clipButton title:(clipboardAutoOn ? @"剪贴板: 开" : @"剪贴板: 停") imageOnly:YES];
    clipButton.toolTip = clipboardAutoOn ? @"双向剪贴板同步：开" : @"双向剪贴板同步：停";
    [self styleButton:clipButton tone:clipboardAutoOn ? 1 : 2];
    if (toggleClipboard)
        toggleClipboard(clipboardAutoOn);
    [self.window makeFirstResponder:self];
    [self scheduleToolbarCollapse];
}
- (void)onSendFile:(id)sender {
    if (!dropFiles || filePicker || !self.window || self.window.attachedSheet)
        return;
    [self lostFocus:nil];
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    filePicker = panel;
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = YES;
    panel.allowsMultipleSelection = YES;
    panel.resolvesAliases = NO;
    panel.title = @"选择要发送到远端的文件或文件夹";
    panel.prompt = @"发送";
    // The viewer's outer event loop owns the authenticated heartbeat. A nested
    // runModal here used to stall it for the entire time spent choosing files.
    __weak ADViewport *weak = self;
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse result) {
        ADViewport *view = weak;
        if (!view || view->filePicker != panel)
            return;
        view->filePicker = nil;
        if (result == NSModalResponseOK && view->dropFiles && view.window && !view->suspended) {
            std::vector<std::string> paths;
            for (NSURL *url in panel.URLs) {
                if (url.isFileURL && paths.size() < 64)
                    paths.emplace_back(url.fileSystemRepresentation);
            }
            if (!paths.empty())
                view->dropFiles(paths);
        }
        [view.window makeFirstResponder:view];
        [view engageControl];
        [view scheduleToolbarCollapse];
    }];
}
- (void)onDisconnect:(id)sender {
    if (self.window)
        [self.window performClose:nil];
}
- (void)setDropFiles:(std::function<void(const std::vector<std::string> &)>)cb {
    dropFiles = std::move(cb);
    fileButton.hidden = !bool(dropFiles);
    [self layoutToolbar];
}
- (void)setClipboardToggle:(std::function<void(bool)>)cb initial:(BOOL)enabled {
    toggleClipboard = std::move(cb);
    clipboardAutoOn = enabled;
    [self setButton:clipButton title:(enabled ? @"剪贴板: 开" : @"剪贴板: 停") imageOnly:YES];
    clipButton.toolTip = enabled ? @"双向剪贴板同步：开" : @"双向剪贴板同步：停";
    [self styleButton:clipButton tone:enabled ? 1 : 2];
    clipButton.hidden = !bool(toggleClipboard);
    [self layoutToolbar];
}
- (void)updateClipboardState:(BOOL)autoEnabled {
    clipboardAutoOn = autoEnabled;
    [self setButton:clipButton title:(autoEnabled ? @"剪贴板: 开" : @"剪贴板: 停") imageOnly:YES];
    clipButton.toolTip = autoEnabled ? @"双向剪贴板同步：开" : @"双向剪贴板同步：停";
    [self styleButton:clipButton tone:autoEnabled ? 1 : 2];
}
- (void)updateToolbarMetrics:(NSString *)summary {
    if (statusLabel && summary.length) {
        statusLabel.stringValue = summary;
        [self layoutToolbar];
    }
}
- (BOOL)isFlipped {
    return YES;
}
- (BOOL)acceptsFirstResponder {
    return YES;
}
- (NSView *)hitTest:(NSPoint)point {
    NSPoint local = [self convertPoint:point fromView:self.superview];
    if (toolbarExpanded && toolbarPill && !toolbarPill.hidden && NSPointInRect(local, toolbarPill.frame)) {
        NSView *hit = [toolbarPill hitTest:local];
        if (hit)
            return hit;
    }
    if (!toolbarExpanded && toolbarHandle && !toolbarHandle.hidden &&
        NSPointInRect(local, NSInsetRect(toolbarHandle.frame, -12, -17)))
        return toolbarHandle;
    return [super hitTest:point] ? self : nil;
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    if (!dropFiles || ![sender.draggingPasteboard.types containsObject:NSPasteboardTypeFileURL])
        return NSDragOperationNone;
    draggingFiles = YES;
    self.layer.borderWidth = 3.0;
    self.layer.borderColor = [NSColor colorWithRed:0.0 green:0.62 blue:0.60 alpha:0.95].CGColor;
    return NSDragOperationCopy;
}
- (void)draggingExited:(id<NSDraggingInfo>)sender {
    draggingFiles = NO;
    self.layer.borderWidth = 0;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    draggingFiles = NO;
    self.layer.borderWidth = 0;
    if (!dropFiles)
        return NO;
    NSArray<NSURL *> *urls = [sender.draggingPasteboard readObjectsForClasses:@[ NSURL.class ]
                                                                      options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
    std::vector<std::string> paths;
    for (NSURL *url in urls) {
        if (url.isFileURL && paths.size() < 64)
            paths.emplace_back(url.fileSystemRepresentation);
    }
    if (paths.empty())
        return NO;
    dropFiles(paths);
    return YES;
}
- (void)stitch:(NSArray *)surfaces frames:(NSArray *)frames extent:(CGSize)size {
    if (tiles || surfaces.count < 2 || surfaces.count > 3 || frames.count != surfaces.count ||
        surface != surfaces.firstObject)
        return;
    screenName = @"拼接显示";
    remoteDisplays.itemArray.firstObject.title = screenName;
    tiles = [surfaces copy];
    tileRects = [frames copy];
    videoSize = size;
    for (NSView *item in tiles)
        if (item != surface)
            [self addSubview:item positioned:NSWindowBelow relativeTo:toolbarPill];
    [self applyView];
}
- (void)releaseSurfaces {
    [self setSuspended:YES];
    if (tiles) {
        for (NSView *item in tiles)
            [item removeFromSuperview];
        tiles = nil;
    } else
        [surface removeFromSuperview];
    surface = nil;
}
- (BOOL)restoreSurfaces:(NSArray<RTCMTLNSVideoView *> *)views {
    if (!suspended || surface || tiles || views.count != (tileRects ? tileRects.count : 1))
        return NO;
    for (NSView *item in views)
        if (item.superview)
            return NO;
    surface = views.firstObject;
    if (tileRects)
        tiles = [views copy];
    for (NSView *item in views)
        [self addSubview:item positioned:NSWindowBelow relativeTo:toolbarPill];
    [self applyView];
    return YES;
}
- (void)enqueueVideoSize:(CGSize)size remapped:(BOOL)changed forSurface:(RTCMTLNSVideoView *)target {
    if (changed)
        ++pendingMappings;
    dispatch_async(dispatch_get_main_queue(), ^{
      if (changed) {
          if (self->remote.enabled())
              [self lostFocus:nil];
          if (target && target == self->surface && !self->tileRects)
              self->geometry.reset();
          --self->pendingMappings;
      }
      if (target && target == self->surface)
          [self videoSizeChanged:size];
      if (!self->pendingMappings.load() && [self stableMapping])
          [self engageControl];
    });
}
- (BOOL)stableMapping {
    return !suspended && !needsRepair && !placing && !pendingMappings.load() &&
           !self.window.inLiveResize && !self.window.miniaturized;
}
- (void)videoSizeChanged:(CGSize)size {
    if (tileRects || !surface || !(size.width >= 1 && size.width <= 65536 &&
                                   size.height >= 1 && size.height <= 65536))
        return;
    if (ad::display::remapped({videoSize.width, videoSize.height}, {size.width, size.height})) {
        [self lostFocus:nil];
        geometry.reset();
    }
    videoSize = size;
    [self applyView];
    if ([self stableMapping])
        [self engageControl];
}
- (void)applyView {
    if (!surface)
        return;
    geometry.resize(self.bounds.size.width, self.bounds.size.height, videoSize.width, videoSize.height);
    auto r = geometry.rect();
    if (!tiles)
        surface.frame = NSMakeRect(r.x, r.y, r.w, r.h);
    else
        for (NSUInteger i = 0; i < tiles.count; i++) {
            auto t = tileRects[i].rectValue;
            tiles[i].frame = NSMakeRect(r.x + t.origin.x * r.w, r.y + t.origin.y * r.h, t.size.width * r.w,
                                        t.size.height * r.h);
        }
    [self refreshPad];
    [self layoutToolbar];
}
- (void)layout {
    [super layout];
    [self applyView];
}
- (void)magnifyWithEvent:(NSEvent *)event {
    if (![self stableMapping] || pad.active())
        return;
    auto p = [self convertPoint:event.locationInWindow fromView:nil];
    geometry.magnify(1 + event.magnification, {p.x, p.y});
    [self applyView];
}
- (void)moveToDisplay:(NSPopUpButton *)sender {
    if (sender != localDisplays || !self.window.isKeyWindow || needsRepair || placing || self.window.miniaturized ||
        (self.window.styleMask & NSWindowStyleMaskFullScreen))
        return;
    NSNumber *number = sender.selectedItem.representedObject;
    if (!number)
        return;
    for (NSScreen *screen in NSScreen.screens) {
        if (![number isEqual:screen.deviceDescription[@"NSScreenNumber"]])
            continue;
        auto work = screen.visibleFrame;
        auto outer = self.window.frame;
        auto inner = [self.window contentRectForFrameRect:outer];
        auto target = ad::display::fitWindow(
            {work.origin.x, work.origin.y, work.size.width, work.size.height},
            {videoSize.width, videoSize.height},
            {outer.size.width - inner.size.width, outer.size.height - inner.size.height}, 460);
        if (!target)
            return;
        [self lostFocus:nil];
        geometry.reset();
        [self.window setFrame:NSMakeRect(target->x, target->y, target->w, target->h) display:YES];
        [self applyView];
        return;
    }
}
- (void)displayMappingChanged:(NSNotification *)notification {
    [self lostFocus:nil];
    geometry.reset();
    [self applyView];
    if ([self stableMapping])
        [self engageControl];
}
- (void)repairPlacement {
    NSWindow *window = self.window;
    if (!needsRepair || !window || placing || !localDisplays || window.miniaturized || window.inLiveResize)
        return;
    if (window.styleMask & NSWindowStyleMaskFullScreen) {
        if (window.screen && NSIntersectsRect(window.frame, window.screen.frame)) {
            needsRepair = NO;
            repairOnExit = YES;
        }
        return;
    }
    std::array<ad::display::Rect, 64> areas{};
    size_t count = 0;
    for (NSScreen *screen in NSScreen.screens) {
        if (count == areas.size())
            return;
        auto r = screen.visibleFrame;
        areas[count++] = {r.origin.x, r.origin.y, r.size.width, r.size.height};
    }
    auto frame = window.frame;
    auto target = ad::display::recoverWindow({frame.origin.x, frame.origin.y, frame.size.width, frame.size.height},
                                              std::span(areas).first(count));
    if (!target)
        return;
    needsRepair = NO;
    repairOnExit = NO;
    auto next = NSMakeRect(target->x, target->y, target->w, target->h);
    if (!NSEqualRects(frame, next)) {
        placing = YES;
        [window setFrame:next display:YES];
        placing = NO;
    }
    [self applyView];
    if ([self stableMapping])
        [self engageControl];
}
- (void)refreshDisplays:(NSNotification *)note {
    if (note) {
        [self displayMappingChanged:note];
        if ([note.name isEqual:NSApplicationDidChangeScreenParametersNotification] ||
            (repairOnExit && [note.name isEqual:NSWindowDidExitFullScreenNotification]))
            needsRepair = YES;
        if (needsRepair && !repairPending) {
            repairPending = YES;
            __weak ADViewport *weak = self;
            dispatch_async(dispatch_get_main_queue(), ^{
              ADViewport *view = weak;
              if (view) {
                  view->repairPending = NO;
                  [view repairPlacement];
              }
            });
        } else if (!needsRepair && [self stableMapping]) {
            [self engageControl];
        }
    }
    [localDisplays removeAllItems];
    [localDisplays addItemWithTitle:@"移到本机屏幕"];
    NSArray<NSScreen *> *screens = NSScreen.screens;
    NSUInteger index = 0;
    for (NSScreen *screen in screens) {
        NSNumber *number = screen.deviceDescription[@"NSScreenNumber"];
        if (!number)
            continue;
        [localDisplays
            addItemWithTitle:[NSString stringWithFormat:@"%lu · %@  %.0f × %.0f", (unsigned long)++index,
                                                        screen.localizedName, screen.frame.size.width,
                                                        screen.frame.size.height]];
        localDisplays.lastItem.representedObject = number;
    }
    localDisplays.enabled = index > 1 && !(self.window.styleMask & NSWindowStyleMaskFullScreen);
    localDisplays.hidden = index <= 1;
    auto frame = localDisplays.frame;
    frame.size.width = index > 1 ? 142 : 0;
    localDisplays.frame = frame;
}
- (void)chooseDisplay:(NSPopUpButton *)sender {
    if (suspended || !self.window.isKeyWindow || sender != remoteDisplays || !chooseDisplays ||
        !sender.selectedItem.representedObject)
        return;
    [self lostFocus:nil];
    chooseDisplays([sender.selectedItem.representedObject unsignedIntValue]);
    [self.window makeFirstResponder:self];
    [self engageControl];
    [self scheduleToolbarCollapse];
}
- (void)displayMenu:(unsigned)count index:(unsigned)index choose:(std::function<void(unsigned)>)choose {
    if (!self.window || remoteDisplays || index >= count || count > 3)
        return;
    chooseDisplays = std::move(choose);
    remoteDisplays = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 0, 118, 22) pullsDown:YES];
    remoteDisplays.controlSize = NSControlSizeSmall;
    remoteDisplays.target = self;
    remoteDisplays.action = @selector(chooseDisplay:);
    screenName = [NSString stringWithFormat:@"屏幕 %u / %u", index + 1, count];
    [remoteDisplays addItemWithTitle:screenName];
    for (unsigned i = 0; i < count; i++) {
        [remoteDisplays addItemWithTitle:[NSString stringWithFormat:@"切换至屏幕 %u", i + 1]];
        remoteDisplays.lastItem.representedObject = @(1u << i);
    }
    [remoteDisplays addItemWithTitle:@"全部屏幕 · 独立窗口"];
    remoteDisplays.lastItem.representedObject = @((1u << count) - 1);
    [remoteDisplays addItemWithTitle:@"全部屏幕 · 拼接显示"];
    remoteDisplays.lastItem.representedObject = @(ad::display::joinScreens);
    [toolbarPill addSubview:remoteDisplays];
    [self layoutToolbar];
}
- (void)enableLocalDisplays {
    if (localDisplays || !self.window)
        return;
    localDisplays = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 0, 142, 24) pullsDown:YES];
    localDisplays.target = self;
    localDisplays.action = @selector(moveToDisplay:);
    localDisplays.toolTip = @"将当前远程画面移到指定的本机显示器";
    [localDisplays setAccessibilityLabel:@"移到本机屏幕"];
    auto accessory = [NSTitlebarAccessoryViewController new];
    accessory.layoutAttribute = NSLayoutAttributeRight;
    accessory.view = localDisplays;
    [self.window addTitlebarAccessoryViewController:accessory];
    [self refreshDisplays:nil];
    auto center = NSNotificationCenter.defaultCenter;
    [center addObserver:self
               selector:@selector(refreshDisplays:)
                   name:NSApplicationDidChangeScreenParametersNotification
                 object:nil];
    for (NSString *event in @[ NSWindowDidEnterFullScreenNotification, NSWindowDidExitFullScreenNotification,
                               NSWindowDidDeminiaturizeNotification, NSWindowDidEndLiveResizeNotification ])
        [center addObserver:self selector:@selector(refreshDisplays:) name:event object:self.window];
    for (NSString *event in @[ NSWindowDidChangeScreenNotification, NSWindowDidChangeBackingPropertiesNotification,
                               NSWindowWillStartLiveResizeNotification, NSWindowWillMiniaturizeNotification ])
        [center addObserver:self selector:@selector(displayMappingChanged:) name:event object:self.window];
}
- (void)chooseShortcut:(NSPopUpButton *)sender {
    if (!sender || sender != shortcutMenu || !sender.enabled || ![self stableMapping] ||
        !self.window.isKeyWindow || marked.length || !remote.canChoose())
        return;
    auto item = sender.selectedItem;
    if (!item || item.tag <= 0 || NSUInteger(item.tag) > ad::input::shortcuts.size())
        return;
    auto responder = self.window.firstResponder;
    if (responder == sender)
        [self.window makeFirstResponder:self];
    if ([self controlling])
        remote.choose(unsigned(item.tag - 1));
    [self scheduleToolbarCollapse];
}
- (void)refreshPad {
    if (!padButton)
        return;
    const BOOL control = [self controlling];
    padButton.enabled = control;
    dragButton.enabled = control;
    dragButton.hidden = !padEnabled;
    NSString *title = pad.dragging() ? @"松开" : @"拖动";
    if (![dragButton.title isEqual:title]) {
        [self setButton:dragButton title:title imageOnly:NO];
        [self layoutToolbar];
    }
    [self styleButton:dragButton tone:pad.dragging() ? 1 : 0];
    const BOOL visible = control && padEnabled && !NSIsEmptyRect(self.bounds);
    if (screenPad.enabled != visible)
        screenPad.enabled = visible;
    if (!visible) {
        padCursor.hidden = YES;
        return;
    }
    if (!padCursor) {
        padCursor = [[ADPadCursor alloc] initWithFrame:NSMakeRect(0, 0, 52, 52)];
        [padCursor setAccessibilityElement:NO];
    }
    if (padCursor.hidden || !padCursor.superview)
        [self addSubview:padCursor positioned:NSWindowBelow relativeTo:toolbarPill];
    padCursor.hidden = NO;
    const auto p = pad.project(geometry.rect(), {self.bounds.size.width, self.bounds.size.height});
    [padCursor setFrameOrigin:NSMakePoint(p.x - 26, p.y - 26)];
    padCursor.held = pad.dragging();
    padCursor.needsDisplay = YES;
}
- (void)cancelPad {
    pad.cancel(remote);
    mousePadContact = NO;
}
- (void)handlePad:(ad::display::PadSample)sample first:(BOOL)first mouse:(BOOL)mouse {
    if (!padEnabled || ![self controlling] || !std::isfinite(sample.center.x) || !std::isfinite(sample.center.y) ||
        !std::isfinite(sample.span) || !std::isfinite(sample.time)) {
        [self cancelPad];
        return;
    }
    if (first) {
        if (pad.active() || (remote.dragging() && !pad.dragging()))
            return;
        mousePadContact = mouse;
        pad.begin(sample, remote);
    } else if (pad.active() && mousePadContact == mouse) {
        if (!sample.fingers) {
            pad.finish(sample.time, remote);
            mousePadContact = NO;
        } else if (pad.update(sample, remote, geometry, {self.bounds.size.width, self.bounds.size.height})) {
            [self applyView];
            return;
        }
    }
    [self refreshPad];
}
- (void)setPadEnabled:(BOOL)value {
    [self cancelPad];
    padEnabled = value;
    [self setButton:padButton title:(value ? @"触控板：开" : @"触控板：关") imageOnly:YES];
    padButton.toolTip = value ? @"虚拟触控板：开（单指移动、轻点左键、双指滚动/捏合）"
                              : @"虚拟触控板：关（点击开启）";
    [self styleButton:padButton tone:value ? 1 : 0];
    [self refreshPad];
    [self layoutToolbar];
}
- (void)togglePad:(id)sender {
    if (![self.window makeFirstResponder:self] || ![self controlling] || (remote.dragging() && !pad.dragging()))
        return;
    [self setPadEnabled:!padEnabled];
    [NSUserDefaults.standardUserDefaults setBool:padEnabled forKey:@"AnkiDeskViewerVirtualTrackpad"];
    [self scheduleToolbarCollapse];
}
- (void)togglePadDrag:(id)sender {
    if (!padEnabled || ![self.window makeFirstResponder:self] || ![self controlling])
        return;
    pad.toggleDrag(remote);
    [self refreshPad];
    [self scheduleToolbarCollapse];
}
- (void)screenPadGesture:(ADScreenPadRecognizer *)sender {
    if (sender.state == NSGestureRecognizerStateCancelled) {
        if (!mousePadContact) {
            [self cancelPad];
            [self refreshPad];
        }
        return;
    }
    auto sample = sender.sample;
    // A very fast stroke may have no intermediate move events.
    if (!sample.fingers && pad.singleContact()) {
        sample.fingers = 1;
        [self handlePad:sample first:NO mouse:NO];
    }
    [self handlePad:sender.sample first:sender.state == NSGestureRecognizerStateBegan mouse:NO];
}
- (void)installPad {
    padButton = [self makePillButton:@"触控板" width:34 action:@selector(togglePad:) danger:NO];
    [self styleSymbol:padButton name:@"hand.point.up.left" imageOnly:YES];
    padButton.toolTip = @"虚拟触控板：单指移动、轻点左键、长按或双指轻点右键、轻点两次后拖动、双指滚动或捏合缩放";
    dragButton = [self makePillButton:@"拖动" width:84 action:@selector(togglePadDrag:) danger:NO];
    [self styleSymbol:dragButton name:@"hand.tap" imageOnly:NO];
    dragButton.toolTip = @"按住远端左键，滑动移动指针，轻点或按「松开」结束";
    [toolbarPill addSubview:padButton];
    [toolbarPill addSubview:dragButton];
    screenPad = [[ADScreenPadRecognizer alloc] initWithTarget:self action:@selector(screenPadGesture:)];
    screenPad.allowedTouchTypes = NSTouchTypeMaskDirect;
    screenPad.delaysPrimaryMouseButtonEvents = YES;
    screenPad.delegate = screenPad;
    [self addGestureRecognizer:screenPad];
    [self setPadEnabled:[NSUserDefaults.standardUserDefaults boolForKey:@"AnkiDeskViewerVirtualTrackpad"]];
}
- (void)enableControl:(std::function<bool(const ad::input::Frame &)>)send target:(ad::input::KeyTarget)target {
    remote.bind(std::move(send), target);
    self.window.acceptsMouseMovedEvents = YES;
    auto center = NSNotificationCenter.defaultCenter;
    [center addObserver:self
               selector:@selector(gainedFocus:)
                   name:NSWindowDidBecomeKeyNotification
                 object:self.window];
    [center addObserver:self
               selector:@selector(lostFocus:)
                   name:NSWindowDidResignKeyNotification
                 object:self.window];
    [center addObserver:self
               selector:@selector(lostFocus:)
                   name:NSWindowWillCloseNotification
                 object:self.window];

    shortcutMenu = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(0, 0, 104, 28) pullsDown:YES];
    shortcutMenu.controlSize = NSControlSizeSmall;
    shortcutMenu.target = self;
    shortcutMenu.action = @selector(chooseShortcut:);
    shortcutMenu.autoenablesItems = NO;
    shortcutMenu.toolTip = @"向远端发送快捷按键";
    [shortcutMenu setAccessibilityLabel:@"发送远端按键"];
    [shortcutMenu addItemWithTitle:@"发送按键"];
    for (unsigned j = 0; j < ad::input::shortcuts.size(); ++j) {
        auto item = ad::input::shortcut(target, j);
        if (!item)
            continue;
        if (shortcutMenu.numberOfItems > 1 && (j == 3 || j == 8 || j == 12))
            [shortcutMenu.menu addItem:NSMenuItem.separatorItem];
        NSString *name = [NSString stringWithUTF8String:item->label];
        if (item->edit)
            name = [NSString stringWithFormat:@"%@    %@%C", name, target == ad::input::KeyTarget::mac ? @"⌘" : @"Ctrl+",
                                               unichar('A' + item->usage - 4)];
        [shortcutMenu addItemWithTitle:name];
        shortcutMenu.lastItem.tag = j + 1;
    }
    [toolbarPill addSubview:shortcutMenu];
    [self installPad];
    controlEnabled = YES;
    [self gainedFocus:nil];
}
- (void)engageControl {
    if (!controlEnabled || filePicker || suspended || !self.window.isKeyWindow || ![self stableMapping])
        return;
    if (![self.window makeFirstResponder:self])
        return;
    remote.focus(true);
    [self refreshPad];
    shortcutMenu.enabled = remote.enabled();
    self.window.title = screenName ? [NSString stringWithFormat:@"AnkiDesk · %@", screenName]
                                   : @"AnkiDesk · 远程控制";
}
- (void)gainedFocus:(NSNotification *)notification {
    [self engageControl];
}
- (void)lostFocus:(NSNotification *)notification {
    remote.focus(false);
    [self cancelPad];
    [self refreshPad];
    commandKeys.fill(false);
    shortcutMenu.enabled = NO;
    marked = nil;
    if (!controlEnabled || suspended)
        return;
    self.window.title = screenName ? [NSString stringWithFormat:@"AnkiDesk · %@", screenName]
                                   : @"AnkiDesk · 远程控制";
}
- (void)setSuspended:(BOOL)value {
    [self lostFocus:nil];
    value = value || !surface;
    suspended = value;
    remoteDisplays.enabled = !value;
    self.window.title = value ? @"AnkiDesk · 数据中断，正在恢复"
                              : (screenName ? [NSString stringWithFormat:@"AnkiDesk · %@", screenName]
                                            : @"AnkiDesk · 远程控制");
    if (!value)
        [self engageControl];
}
- (BOOL)remoteHealthy {
    return remote.good();
}
- (void)setFilePaste:(std::function<bool()>)request {
    pasteFiles = std::move(request);
}
- (void)disconnect {
    [toolbarTimer invalidate];
    toolbarTimer = nil;
    pasteFiles = {};
    dropFiles = {};
    NSOpenPanel *picker = filePicker;
    filePicker = nil;
    [picker cancel:nil];
    toggleClipboard = {};
    needsRepair = NO;
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    remote.disconnect();
    [self cancelPad];
    [self refreshPad];
    if (screenPad)
        [self removeGestureRecognizer:screenPad];
    screenPad = nil;
    padButton.target = dragButton.target = nil;
    padButton.action = dragButton.action = nil;
    [clipButton setTarget:nil];
    [clipButton setAction:nil];
    clipButton = nil;
    [fileButton setTarget:nil];
    [fileButton setAction:nil];
    fileButton = nil;
    [disconnectButton setTarget:nil];
    [disconnectButton setAction:nil];
    disconnectButton = nil;
    shortcutMenu.enabled = NO;
    shortcutMenu.target = nil;
    shortcutMenu.action = nil;
    shortcutMenu = nil;
    controlEnabled = NO;
    chooseDisplays = {};
    remoteDisplays.target = nil;
    remoteDisplays.action = nil;
    remoteDisplays.enabled = NO;
    remoteDisplays = nil;
    localDisplays.target = nil;
    localDisplays.action = nil;
    localDisplays.enabled = NO;
    localDisplays = nil;
}
- (BOOL)controlling {
    return [self stableMapping] && self.window.isKeyWindow && self.window.firstResponder == self && remote.enabled();
}
- (std::optional<ad::input::Position>)location:(NSEvent *)e {
    if (padEnabled)
        return pad.position();
    auto p = [self convertPoint:e.locationInWindow fromView:nil];
    auto point = geometry.map({p.x, p.y});
    if (!point)
        return {};
    return ad::input::Position{float(point->x), float(point->y)};
}
- (void)mouseMoved:(NSEvent *)e {
    NSPoint local = [self convertPoint:e.locationInWindow fromView:nil];
    if (!toolbarExpanded && local.y >= 0 && local.y <= 14 &&
        std::abs(local.x - self.bounds.size.width * 0.5) <= 130) {
        [self expandToolbar];
    }
    if (controlEnabled && ![self controlling])
        [self engageControl];
    if (![self controlling] || padEnabled)
        return;
    auto p = [self location:e];
    if (p)
        remote.move(*p);
}
// Some external displays only expose a primary pointer. In pad mode a
// press/slide/release is one contact, never an absolute remote mouse-down.
- (void)mousePad:(NSEvent *)event {
    const auto p = [self convertPoint:event.locationInWindow fromView:nil];
    [self handlePad:{1, {p.x, p.y}, 0, event.timestamp} first:event.type == NSEventTypeLeftMouseDown mouse:YES];
    if (event.type == NSEventTypeLeftMouseUp)
        [self handlePad:{0, {}, 0, event.timestamp} first:NO mouse:YES];
}
- (void)mouseCancelled:(NSEvent *)event {
    if (mousePadContact) {
        [self cancelPad];
        [self refreshPad];
    } else if (remote.dragging()) {
        [self lostFocus:nil];
    }
}
- (void)mouseUp:(NSEvent *)e {
    if (mousePadContact)
        [self mousePad:e];
    else if (!padEnabled && [self controlling])
        remote.button(1, false, [self location:e]);
}
- (void)rightMouseDown:(NSEvent *)e {
    if ([self controlling])
        remote.button(2, true, [self location:e]);
}
- (void)rightMouseUp:(NSEvent *)e {
    if ([self controlling])
        remote.button(2, false, [self location:e]);
}
- (void)otherMouseDown:(NSEvent *)e {
    if ([self controlling] && e.buttonNumber == 2)
        remote.button(3, true, [self location:e]);
}
- (void)otherMouseUp:(NSEvent *)e {
    if ([self controlling] && e.buttonNumber == 2)
        remote.button(3, false, [self location:e]);
}
- (void)rightMouseDragged:(NSEvent *)e {
    [self mouseMoved:e];
}
- (void)otherMouseDragged:(NSEvent *)e {
    [self mouseMoved:e];
}
- (void)flagsChanged:(NSEvent *)e {
    if (![self controlling])
        return;
    auto usage = ad::input::appleUsage(e.keyCode);
    if (usage < 0xe0)
        return;
    auto flags = e.modifierFlags;
    static constexpr NSEventModifierFlags mask[] = {NSEventModifierFlagControl, NSEventModifierFlagShift,
                                                    NSEventModifierFlagOption, NSEventModifierFlagCommand};
    bool down = (flags & mask[usage & 3]) && !remote.pressed(usage);
    if (ad::input::mobileTarget(remote.peer()) && (usage == 0xe3 || usage == 0xe7))
        return;
    if (!down && (usage == 0xe3 || usage == 0xe7) && !(flags & NSEventModifierFlagCommand)) {
        for (unsigned code = 0; code < commandKeys.size(); ++code)
            if (commandKeys[code]) {
                remote.key(code, false);
                commandKeys[code] = false;
            }
    }
    if (!marked.length || !down)
        remote.key(usage, down);
}
- (BOOL)performKeyEquivalent:(NSEvent *)event {
    if (marked.length || interpretingMarked)
        return NO;
    if ([self stableMapping] && event.type == NSEventTypeKeyDown && event.keyCode == 9 && self.window.isKeyWindow &&
        self.window.firstResponder == self &&
        (event.modifierFlags & (NSEventModifierFlagControl | NSEventModifierFlagCommand |
                                NSEventModifierFlagOption | NSEventModifierFlagShift)) ==
            NSEventModifierFlagCommand &&
        !event.isARepeat) {
        if (dropFiles && [NSPasteboard.generalPasteboard.types containsObject:NSPasteboardTypeFileURL]) {
            NSArray<NSURL *> *urls = [NSPasteboard.generalPasteboard
                readObjectsForClasses:@[ NSURL.class ]
                              options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
            std::vector<std::string> paths;
            for (NSURL *url in urls) {
                if (url.isFileURL && paths.size() < 64)
                    paths.emplace_back(url.fileSystemRepresentation);
            }
            if (!paths.empty()) {
                dropFiles(paths);
                return YES;
            }
        }
        if (pasteFiles && pasteFiles()) {
            [self lostFocus:nil];
            return YES;
        }
    }
    if ([self controlling] && event.type == NSEventTypeKeyDown &&
        (event.modifierFlags & NSEventModifierFlagCommand)) {
        [self keyDown:event];
        return YES;
    }
    return [super performKeyEquivalent:event];
}
- (void)keyDown:(NSEvent *)event {
    if (![self controlling]) {
        if ([event.charactersIgnoringModifiers isEqual:@"0"]) {
            geometry.reset();
            [self applyView];
        } else
            [super keyDown:event];
        return;
    }
    auto usage = ad::input::appleUsage(event.keyCode);
    auto flags = event.modifierFlags;
    if (marked.length) {
        interpretingMarked = YES;
        @try {
            [self interpretKeyEvents:@[ event ]];
        } @finally {
            interpretingMarked = NO;
        }
        return;
    }
    if (ad::input::mobileTarget(remote.peer()) && (flags & NSEventModifierFlagCommand)) {
        if (usage == 4 || usage == 6 || usage == 25 || usage == 27 || usage == 29) {
            bool owned = !remote.pressed(0xe0);
            if (owned)
                remote.key(0xe0, true);
            remote.key(usage, true);
            remote.key(usage, false);
            if (owned)
                remote.key(0xe0, false);
        }
        return;
    }
    bool shortcut =
        flags & (NSEventModifierFlagControl | NSEventModifierFlagCommand | NSEventModifierFlagOption);
    if (!shortcut && (!usage || usage < 40 || (usage >= 44 && usage <= 56))) {
        [self interpretKeyEvents:@[ event ]];
        return;
    }
    const bool command = (flags & NSEventModifierFlagCommand) != 0;
    if (command && !remote.pressed(0xe3) && !remote.pressed(0xe7))
        return;
    remote.key(usage, true);
    if (command && usage < 0xe0 && remote.pressed(usage))
        commandKeys[usage] = true;
}
- (void)keyUp:(NSEvent *)event {
    if ([self controlling]) {
        auto code = ad::input::appleUsage(event.keyCode);
        if (code < commandKeys.size())
            commandKeys[code] = false;
        remote.key(code, false);
    }
}
- (void)insertText:(id)value replacementRange:(NSRange)range {
    marked = nil;
    if (![self controlling])
        return;
    NSString *text = [value isKindOfClass:NSAttributedString.class] ? [value string] : value;
    if (text.length > ad::input::maxTextCommit)
        return;
    auto utf8 = [text dataUsingEncoding:NSUTF8StringEncoding];
    if (utf8.length && utf8.length <= ad::input::maxTextCommit)
        remote.text({static_cast<const char *>(utf8.bytes), utf8.length});
}
- (void)setMarkedText:(id)value selectedRange:(NSRange)selected replacementRange:(NSRange)range {
    marked = [value isKindOfClass:NSAttributedString.class] ? [value string] : [value copy];
}
- (void)unmarkText {
    marked = nil;
}
- (BOOL)hasMarkedText {
    return marked.length != 0;
}
- (NSRange)markedRange {
    return marked.length ? NSMakeRange(0, marked.length) : NSMakeRange(NSNotFound, 0);
}
- (NSRange)selectedRange {
    return NSMakeRange(marked.length, 0);
}
- (NSArray *)validAttributesForMarkedText {
    return @[];
}
- (NSAttributedString *)attributedSubstringForProposedRange:(NSRange)range
                                                actualRange:(NSRangePointer)actual {
    return nil;
}
- (NSUInteger)characterIndexForPoint:(NSPoint)point {
    return NSNotFound;
}
- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actual {
    return
        [self.window convertRectToScreen:[self convertRect:NSMakeRect(12, self.bounds.size.height - 30, 2, 20)
                                                    toView:nil]];
}
- (void)doCommandBySelector:(SEL)selector {
    if (marked.length || interpretingMarked || ![self controlling])
        return;
    unsigned usage = selector == @selector(insertNewline:)    ? 40
                     : selector == @selector(insertTab:)      ? 43
                     : selector == @selector(deleteBackward:) ? 42
                                                              : 0;
    if (usage) {
        remote.key(usage, true);
        remote.key(usage, false);
    }
}
- (void)scrollWheel:(NSEvent *)event {
    if (![self stableMapping] || pad.active())
        return;
    if ([self controlling]) {
        auto p = [self location:event];
        auto k = event.hasPreciseScrollingDeltas ? 0.028 : 1.;
        if (p)
            remote.wheel(float(event.scrollingDeltaX * k), float(event.scrollingDeltaY * k), *p);
        return;
    }
    if (event.modifierFlags & NSEventModifierFlagCommand) {
        auto p = [self convertPoint:event.locationInWindow fromView:nil];
        geometry.magnify(std::exp(event.scrollingDeltaY * .02), {p.x, p.y});
    } else
        geometry.pan(event.scrollingDeltaX, event.scrollingDeltaY);
    [self applyView];
}
- (void)mouseDown:(NSEvent *)event {
    if (controlEnabled && ![self controlling])
        [self engageControl];
    if ([self controlling]) {
        if (padEnabled)
            [self mousePad:event];
        else
            remote.button(1, true, [self location:event]);
        return;
    }
    if (event.clickCount == 2) {
        geometry.reset();
        [self applyView];
    }
}
- (void)mouseDragged:(NSEvent *)event {
    if (mousePadContact) {
        [self mousePad:event];
        return;
    }
    if (![self stableMapping])
        return;
    if ([self controlling]) {
        [self mouseMoved:event];
        return;
    }
    geometry.pan(event.deltaX, event.deltaY);
    [self applyView];
}
@end
