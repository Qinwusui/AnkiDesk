#pragma once
#import <AppKit/AppKit.h>
#import <CoreServices/CoreServices.h>
#include "login_item.hpp"
#ifndef AD_TEST_ORIGIN
#import <ServiceManagement/ServiceManagement.h>
#endif

namespace ad::login {
inline bool loginEvent(NSAppleEventDescriptor *event) {
    if (!event || event.eventClass != kCoreEventClass || event.eventID != kAEOpenApplication)
        return false;
    NSAppleEventDescriptor *reason = [event paramDescriptorForKeyword:keyAEPropData];
    return reason.enumCodeValue == keyAELaunchedAsLogInItem ||
           [event paramDescriptorForKeyword:keyAELaunchedAsLogInItem] != nil;
}
#ifndef AD_TEST_ORIGIN
inline bool installed() {
    auto bundle = NSBundle.mainBundle;
    if (![bundle.bundleIdentifier isEqualToString:@"io.github.ankidesk.native.preview"] ||
        ![bundle.executableURL.lastPathComponent isEqualToString:@"AnkiDesk"])
        return false;
    auto parent = bundle.bundleURL.URLByResolvingSymlinksInPath.URLByDeletingLastPathComponent.path;
    return [parent isEqualToString:@"/Applications"] ||
           [parent isEqualToString:[NSHomeDirectory() stringByAppendingPathComponent:@"Applications"]];
}
inline Status status() {
    if (!installed())
        return Status::notInstalled;
    if (@available(macOS 13.0, *)) {
        switch (SMAppService.mainAppService.status) {
        case SMAppServiceStatusNotRegistered:
            return Status::off;
        case SMAppServiceStatusEnabled:
            return Status::on;
        case SMAppServiceStatusRequiresApproval:
            return Status::needsApproval;
        case SMAppServiceStatusNotFound:
            return Status::unavailable;
        }
    }
    return Status::unavailable;
}
inline bool update(bool enable) {
    if (@available(macOS 13.0, *)) {
        NSError *error = nil;
        auto service = SMAppService.mainAppService;
        return enable ? [service registerAndReturnError:&error] : [service unregisterAndReturnError:&error];
    }
    return false;
}
inline bool confirm(bool enable) {
    NSAlert *alert = [NSAlert new];
    alert.messageText = enable ? @"登录 Mac 时启动 AnkiDesk？" : @"取消登录时启动？";
    alert.informativeText = enable ? @"仅当前用户。启动后显示菜单栏图标，已有账号会恢复在线。不会自动打开主窗"
                                     @"口，也不授予新的远控或文件权限。"
                                   : @"下次登录不再自动启动，当前连接不受影响。";
    [alert addButtonWithTitle:@"取消"];
    [alert addButtonWithTitle:enable ? @"开启" : @"关闭"];
    return [alert runModal] == NSAlertSecondButtonReturn;
}
#endif
} // namespace ad::login
