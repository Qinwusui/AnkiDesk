#import <AppKit/AppKit.h>
#include "login_mac.hpp"
#include "key_recovery.hpp"
#include <thread>

@interface M1Menu : NSObject <NSApplicationDelegate, NSMenuDelegate>
@property(nonatomic, assign) ad::State *state;
@property(nonatomic, strong) NSStatusItem *item;
@property(nonatomic, strong) NSMenuItem *status;
#ifndef AD_TEST_ORIGIN
@property(nonatomic, strong) NSMenuItem *loginItem;
@property(nonatomic, strong) NSMenuItem *keyItem;
@property(nonatomic, strong) NSMenuItem *logoutItem;
@property(nonatomic, assign) ad::login::Status loginStatus;
#endif
@end
@implementation M1Menu
- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    bool login = _state->loginLaunch;
#ifndef AD_TEST_ORIGIN
    login = ad::login::loginEvent(NSAppleEventManager.sharedAppleEventManager.currentAppleEvent);
#endif
    ad::login::present(*_state, login);
}
- (BOOL)applicationShouldHandleReopen:(NSApplication *)sender hasVisibleWindows:(BOOL)visible {
    if (_state->interactive && !_state->quit)
        _state->windowRequests.request();
    return NO;
}
#ifndef AD_TEST_ORIGIN
- (void)menuNeedsUpdate:(NSMenu *)menu {
    using namespace ad::login;
    const bool locked = _state->phase == ad::Phase::keychain;
    _keyItem.hidden = !locked;
    _keyItem.enabled = ad::canRecover(*_state) && _state->keyGate.pending();
    _logoutItem.enabled = !locked;
    _loginStatus = status();
    _state->loginStatus = _loginStatus;
    _loginItem.state = _loginStatus == Status::on ? NSControlStateValueOn : NSControlStateValueOff;
    _loginItem.enabled =
        !locked && available(*_state) && (actionable(_loginStatus) || _loginStatus == Status::needsApproval);
    switch (_loginStatus) {
    case Status::notInstalled:
        _loginItem.title = @"移至“应用程序”后可设为登录项";
        break;
    case Status::needsApproval:
        _loginItem.title = @"登录时启动 · 前往系统设置批准…";
        break;
    case Status::on:
    case Status::off:
        _loginItem.title = @"登录时启动到菜单栏";
        break;
    default:
        _loginItem.title = @"登录项暂不可用";
        break;
    }
}
- (void)recoverKey:(id)sender {
    ad::recoverFromMenu(*_state, [](ad::KeyResult problem) {
        NSAlert *alert = [NSAlert new];
        alert.messageText = @"从钥匙串恢复本机身份";
        if (problem == ad::KeyResult::access) {
            alert.informativeText = @"钥匙串可能已锁定，或此版本尚未获准读取。可先解锁后重试。仅当你信任此应用时才请求系统授权。请勿把钥匙串密码输入 AnkiDesk。";
        } else if (problem == ad::KeyResult::missing) {
            alert.informativeText = @"未找到原来的钥匙串项目。请检查是否使用原 Mac 账户并解锁登录钥匙串。已保留原身份，不会创建替代密钥。";
        } else {
            alert.informativeText = @"暂时无法使用本机身份密钥。请检查登录钥匙串是否可用。不会覆盖原身份或注册新设备。";
        }
        [alert addButtonWithTitle:@"取消"];
        [alert addButtonWithTitle:@"重试"];
        if (problem == ad::KeyResult::access)
            [alert addButtonWithTitle:@"请求系统授权"];
        switch ([alert runModal]) {
        case NSAlertSecondButtonReturn:
            return ad::KeyChoice::retry;
        case NSAlertThirdButtonReturn:
            return ad::KeyChoice::authorize;
        default:
            return ad::KeyChoice::stop;
        }
    });
}
- (void)changeLogin:(id)sender {
    [self confirmLoginChange:_loginStatus];
    _state->loginStatus = ad::login::status();
}
- (void)confirmLoginChange:(ad::login::Status)shown {
    using namespace ad::login;
    if (_state->phase == ad::Phase::keychain || !available(*_state))
        return;
    if (shown == Status::needsApproval) {
        if (@available(macOS 13.0, *))
            [SMAppService openSystemSettingsLoginItems];
        return;
    }
    auto result = change(*_state, shown, [] { return ad::login::status(); }, [](bool) { return true; }, update);
    if (result == Result::cancelled || result == Result::changed || !available(*_state))
        return;
    NSAlert *alert = [NSAlert new];
    alert.messageText = result == Result::approval ? @"请在系统设置中批准登录项" : @"无法确认登录项变更";
    alert.informativeText = @"请检查“系统设置 → 通用 → 登录项与扩展”，以系统显示的状态为准。";
    [alert addButtonWithTitle:@"关闭"];
    [alert addButtonWithTitle:@"打开系统设置"];
    [NSApp activate];
    if ([alert runModal] == NSAlertSecondButtonReturn && available(*_state)) {
        if (@available(macOS 13.0, *))
            [SMAppService openSystemSettingsLoginItems];
    }
}
#endif
- (void)stopSharing:(id)sender {
    _state->stopSharing = true;
}
- (void)openLab:(id)sender {
    _state->windowRequests.request();
}
- (void)logoutLab:(id)sender {
    if (_state->phase == ad::Phase::keychain)
        return;
    _state->logout = true;
    _state->quit = true;
}
- (void)exitLab:(id)sender {
    _state->quit = true;
}
- (void)tick:(NSTimer *)timer {
    if (_state->quit) {
        [timer invalidate];
        [NSApp stop:nil];
        [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                            location:NSZeroPoint
                                       modifierFlags:0
                                           timestamp:0
                                        windowNumber:0
                                             context:nil
                                             subtype:0
                                               data1:0
                                               data2:0]
                 atStart:YES];
        return;
    }
#ifndef AD_TEST_ORIGIN
    ad::login::service(*_state, ad::login::status, [self](ad::login::Status shown) {
        [self confirmLoginChange:shown];
    });
#endif
    NSString *text = @"正在登录";
    NSString *title = _state->phase == ad::Phase::keychain ? @"AD · 待解锁" :
                      _state->sharing ? @"停止共享 · AD" : @"AD";
    if (![_item.button.title isEqualToString:title])
        _item.button.title = title;
    switch (_state->phase.load()) {
    case ad::Phase::keychain:
        text = @"离线 · 等待本机钥匙串";
        break;
    case ad::Phase::signIn:
    case ad::Phase::verify:
    case ad::Phase::denied:
    case ad::Phase::unavailable:
        text = @"等待登录";
        break;
    case ad::Phase::online:
        text = _state->controlling ? @"正在共享 · 远程控制中"
               : _state->sharing   ? @"正在共享 · 仅查看"
                                   : (_state->desktop ? @"在线 · 可被控" : @"已在线 · 不接受远控");
        break;
    case ad::Phase::retrying:
        text = _state->sharing ? @"正在共享 · 重新连接中" : @"正在重新连接";
        break;
    default:
        break;
    }
    if (!_state->sharing && _state->renewal == ad::RenewalCommit::memory)
        text = @"登录续期未保存 · 请勿退出";
    else if (!_state->sharing && _state->renewal == ad::RenewalCommit::journal)
        text = @"登录续期已暂存 · 正在重试";
    if (![_status.title isEqualToString:text]) {
        _status.title = text;
        _item.button.toolTip = text;
    }
}
@end
int ad::tray(State &state, std::function<void()> work) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        M1Menu *owner = [M1Menu new];
        owner.state = &state;
        NSApp.delegate = owner;
        owner.item = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
        if (!owner.item.button)
            return 2;
        owner.item.button.title = @"AD";
        NSMenu *menu = [[NSMenu alloc] initWithTitle:@"AnkiDesk"];
        owner.status = [menu addItemWithTitle:@"正在登录" action:nil keyEquivalent:@""];
        [menu addItem:[NSMenuItem separatorItem]];
        if (state.frontend)
            [menu addItemWithTitle:@"打开 AnkiDesk" action:@selector(openLab:) keyEquivalent:@""].target =
                owner;
#ifndef AD_TEST_ORIGIN
        menu.autoenablesItems = NO;
        owner.status.enabled = NO;
        menu.delegate = owner;
        owner.keyItem = [menu addItemWithTitle:@"从钥匙串恢复本机身份…" action:@selector(recoverKey:) keyEquivalent:@""];
        owner.keyItem.target = owner;
        owner.keyItem.hidden = YES;
        owner.loginItem = [menu addItemWithTitle:@"登录时启动到菜单栏"
                                          action:@selector(changeLogin:)
                                   keyEquivalent:@""];
        owner.loginItem.target = owner;
#endif
        if (state.desktop)
            [menu addItemWithTitle:@"立即停止共享" action:@selector(stopSharing:) keyEquivalent:@""].target =
                owner;
        auto logout = [menu addItemWithTitle:@"注销并退出" action:@selector(logoutLab:) keyEquivalent:@""];
        logout.target = owner;
#ifndef AD_TEST_ORIGIN
        owner.logoutItem = logout;
#endif
        [menu addItemWithTitle:@"退出 AnkiDesk" action:@selector(exitLab:) keyEquivalent:@""].target = owner;
        owner.item.menu = menu;
        NSTimer *timer = [NSTimer timerWithTimeInterval:0.15
                                                 target:owner
                                               selector:@selector(tick:)
                                               userInfo:nil
                                                repeats:YES];
        [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
#ifndef AD_TEST_ORIGIN
        state.loginStatus = ad::login::status();
#endif
        std::thread worker(std::move(work));
        [NSApp run];
        state.quit = true;
        worker.join();
        [timer invalidate];
        NSApp.delegate = nil;
        [[NSStatusBar systemStatusBar] removeStatusItem:owner.item];
        return 0;
    }
}
