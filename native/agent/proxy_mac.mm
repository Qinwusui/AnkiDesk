#import <CFNetwork/CFNetwork.h>
#import <Foundation/Foundation.h>
#import <LocalAuthentication/LocalAuthentication.h>
#import <Security/Security.h>
#include "proxy.hpp"
#include <mutex>
#include <sodium.h>

namespace ad::proxy {
namespace {

#ifdef AD_TEST_ORIGIN
std::mutex gLabMutex;
std::string gLabPassword;
#endif

static NSString *const kProxyService = @"io.github.ankidesk.native.proxy.v1";
static NSString *const kProxyAccount = @"default";

struct PacContext {
    bool done = false;
    CFArrayRef proxies = nullptr;
    CFRunLoopRef loop = nullptr;
};

void pacCallback(void *client, CFArrayRef proxyList, CFErrorRef) {
    auto *ctx = static_cast<PacContext *>(client);
    if (!ctx->done) {
        ctx->done = true;
        if (proxyList)
            ctx->proxies = static_cast<CFArrayRef>(CFRetain(proxyList));
        if (ctx->loop)
            CFRunLoopStop(ctx->loop);
    }
}

void pacTimeout(CFRunLoopTimerRef, void *info) {
    auto *ctx = static_cast<PacContext *>(info);
    if (!ctx->done) {
        ctx->done = true;
        if (ctx->loop)
            CFRunLoopStop(ctx->loop);
    }
}

WireProxy extractProxyFromList(CFArrayRef list) {
    if (!list)
        return {};
    CFIndex count = CFArrayGetCount(list);
    for (CFIndex i = 0; i < count; ++i) {
        auto dict = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(list, i));
        if (!dict || CFGetTypeID(dict) != CFDictionaryGetTypeID())
            continue;
        auto type = static_cast<CFStringRef>(CFDictionaryGetValue(dict, kCFProxyTypeKey));
        if (!type)
            continue;
        if (CFEqual(type, kCFProxyTypeNone))
            return {};
        Mode mode = Mode::Direct;
        if (CFEqual(type, kCFProxyTypeHTTPS) || CFEqual(type, kCFProxyTypeHTTP))
            mode = Mode::Http;
        else if (CFEqual(type, kCFProxyTypeSOCKS))
            mode = Mode::Socks5;
        else
            continue;
        auto hostRef = static_cast<CFStringRef>(CFDictionaryGetValue(dict, kCFProxyHostNameKey));
        auto portRef = static_cast<CFNumberRef>(CFDictionaryGetValue(dict, kCFProxyPortNumberKey));
        if (!hostRef || !portRef)
            continue;
        int portVal = 0;
        if (!CFNumberGetValue(portRef, kCFNumberIntType, &portVal) || portVal <= 0 || portVal > 65535)
            continue;
        NSString *hostNs = (__bridge NSString *)hostRef;
        std::string host = hostNs.UTF8String ? hostNs.UTF8String : "";
        if (!validHostChars(host))
            continue;
        std::string user, pass;
        if (auto u = static_cast<CFStringRef>(CFDictionaryGetValue(dict, kCFProxyUsernameKey))) {
            NSString *un = (__bridge NSString *)u;
            if (un.UTF8String && validCredChars(un.UTF8String))
                user = un.UTF8String;
        }
        if (auto pw = static_cast<CFStringRef>(CFDictionaryGetValue(dict, kCFProxyPasswordKey))) {
            NSString *pn = (__bridge NSString *)pw;
            if (pn.UTF8String && validCredChars(pn.UTF8String))
                pass = pn.UTF8String;
        }
        return WireProxy{mode, std::move(host), uint16_t(portVal), std::move(user), std::move(pass)};
    }
    return {};
}

WireProxy evaluatePacUrl(CFURLRef pacUrl, CFURLRef targetUrl) {
    PacContext ctx;
    ctx.loop = CFRunLoopGetCurrent();
    CFStreamClientContext clientCtx{0, &ctx, nullptr, nullptr, nullptr};
    CFRunLoopSourceRef src = CFNetworkExecuteProxyAutoConfigurationURL(pacUrl, targetUrl, pacCallback, &clientCtx);
    if (!src)
        return {};
    CFStringRef mode = CFSTR("AnkiDeskPACProbe");
    CFRunLoopTimerContext timerCtx{0, &ctx, nullptr, nullptr, nullptr};
    CFRunLoopTimerRef timer =
        CFRunLoopTimerCreate(kCFAllocatorDefault, CFAbsoluteTimeGetCurrent() + 2.5, 0, 0, 0, pacTimeout, &timerCtx);
    CFRunLoopAddSource(ctx.loop, src, mode);
    if (timer)
        CFRunLoopAddTimer(ctx.loop, timer, mode);
    while (!ctx.done) {
        if (CFRunLoopRunInMode(mode, 2.5, false) == kCFRunLoopRunFinished)
            break;
    }
    if (timer) {
        CFRunLoopRemoveTimer(ctx.loop, timer, mode);
        CFRunLoopTimerInvalidate(timer);
        CFRelease(timer);
    }
    CFRunLoopRemoveSource(ctx.loop, src, mode);
    CFRunLoopSourceInvalidate(src);
    CFRelease(src);
    WireProxy result = extractProxyFromList(ctx.proxies);
    if (ctx.proxies)
        CFRelease(ctx.proxies);
    return result;
}

} // namespace

std::optional<std::string> loadStoredPassword(const std::filesystem::path &) {
#ifdef AD_TEST_ORIGIN
    std::lock_guard lock(gLabMutex);
    if (gLabPassword.empty())
        return std::nullopt;
    return gLabPassword;
#else
    @autoreleasepool {
        LAContext *context = [LAContext new];
        context.interactionNotAllowed = YES;
        NSDictionary *query = @{
            (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService : kProxyService,
            (__bridge id)kSecAttrAccount : kProxyAccount,
            (__bridge id)kSecUseAuthenticationContext : context,
            (__bridge id)kSecReturnData : @YES
        };
        CFTypeRef found = nullptr;
        OSStatus st = SecItemCopyMatching((__bridge CFDictionaryRef)query, &found);
        if (st != errSecSuccess || !found)
            return std::nullopt;
        NSData *data = CFBridgingRelease(found);
        if (![data isKindOfClass:NSData.class] || data.length == 0 || data.length > 256)
            return std::nullopt;
        std::string out(static_cast<const char *>(data.bytes), data.length);
        return out;
    }
#endif
}

bool storePassword(const std::filesystem::path &, const std::string &password) {
    if (password.empty() || !validCredChars(password))
        return false;
#ifdef AD_TEST_ORIGIN
    std::lock_guard lock(gLabMutex);
    wipeString(gLabPassword);
    gLabPassword = password;
    return true;
#else
    @autoreleasepool {
        NSData *data = [NSData dataWithBytes:password.data() length:password.size()];
        NSDictionary *item = @{
            (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService : kProxyService,
            (__bridge id)kSecAttrAccount : kProxyAccount
        };
        NSDictionary *attrs = @{
            (__bridge id)kSecValueData : data,
            (__bridge id)kSecAttrAccessible : (__bridge id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        };
        OSStatus st = SecItemUpdate((__bridge CFDictionaryRef)item, (__bridge CFDictionaryRef)attrs);
        if (st == errSecItemNotFound) {
            NSMutableDictionary *add = [item mutableCopy];
            [add addEntriesFromDictionary:attrs];
            st = SecItemAdd((__bridge CFDictionaryRef)add, nullptr);
        }
        return st == errSecSuccess;
    }
#endif
}

void clearStoredPassword(const std::filesystem::path &) {
#ifdef AD_TEST_ORIGIN
    std::lock_guard lock(gLabMutex);
    wipeString(gLabPassword);
#else
    @autoreleasepool {
        NSDictionary *item = @{
            (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService : kProxyService,
            (__bridge id)kSecAttrAccount : kProxyAccount
        };
        SecItemDelete((__bridge CFDictionaryRef)item);
    }
#endif
}

WireProxy resolveSystemProxy(std::string_view targetUrl) {
    @autoreleasepool {
        if (targetUrl.empty())
            return {};
        NSString *urlStr = [[NSString alloc] initWithBytes:targetUrl.data()
                                                    length:targetUrl.size()
                                                  encoding:NSUTF8StringEncoding];
        if (!urlStr)
            return {};
        NSURL *nsUrl = [NSURL URLWithString:urlStr];
        if (!nsUrl)
            return {};
        CFDictionaryRef settings = CFNetworkCopySystemProxySettings();
        if (!settings)
            return {};
        WireProxy out;
        CFNumberRef pacEnabled = static_cast<CFNumberRef>(CFDictionaryGetValue(settings, kCFNetworkProxiesProxyAutoConfigEnable));
        int pacOn = 0;
        if (pacEnabled)
            CFNumberGetValue(pacEnabled, kCFNumberIntType, &pacOn);
        if (pacOn) {
            CFStringRef pacJs = static_cast<CFStringRef>(CFDictionaryGetValue(settings, kCFNetworkProxiesProxyAutoConfigJavaScript));
            CFStringRef pacUrlStr = static_cast<CFStringRef>(CFDictionaryGetValue(settings, kCFNetworkProxiesProxyAutoConfigURLString));
            if (pacJs) {
                CFErrorRef err = nullptr;
                CFArrayRef list = CFNetworkCopyProxiesForAutoConfigurationScript(pacJs, (__bridge CFURLRef)nsUrl, &err);
                if (err)
                    CFRelease(err);
                if (list) {
                    out = extractProxyFromList(list);
                    CFRelease(list);
                    CFRelease(settings);
                    return out;
                }
            }
            if (pacUrlStr) {
                CFURLRef pacUrl = CFURLCreateWithString(kCFAllocatorDefault, pacUrlStr, nullptr);
                if (pacUrl) {
                    out = evaluatePacUrl(pacUrl, (__bridge CFURLRef)nsUrl);
                    CFRelease(pacUrl);
                    CFRelease(settings);
                    return out;
                }
            }
        }
        CFArrayRef list = CFNetworkCopyProxiesForURL((__bridge CFURLRef)nsUrl, settings);
        if (list) {
            out = extractProxyFromList(list);
            CFRelease(list);
        }
        CFRelease(settings);
        return out;
    }
}

} // namespace ad::proxy
