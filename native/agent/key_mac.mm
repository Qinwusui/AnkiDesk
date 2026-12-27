#import <Foundation/Foundation.h>
#import <Security/Security.h>
#import <LocalAuthentication/LocalAuthentication.h>
#include "identity.hpp"
#include <mutex>
#include <sodium.h>
namespace ad {
namespace {
// LAContext controls the modern path. A file-based macOS keychain also
// needs the process interaction flag. Never enable UI disabled by our caller,
// or leave the process flag changed while waiting for a tray decision.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
class KeyInteraction {
    bool changed = false;

  public:
    bool allow(bool authorized) {
        Boolean prior = false;
        if (SecKeychainGetUserInteractionAllowed(&prior) != errSecSuccess)
            return false;
        if (authorized || !prior)
            return prior || !authorized;
        changed = SecKeychainSetUserInteractionAllowed(false) == errSecSuccess;
        return changed;
    }
    ~KeyInteraction() {
        if (changed)
            SecKeychainSetUserInteractionAllowed(true);
    }
};
#pragma clang diagnostic pop
KeyResult denied(OSStatus status) {
    switch (status) {
    case errSecInteractionNotAllowed:
    case errSecAuthFailed:
    case errSecUserCanceled:
        return KeyResult::access;
    case errSecItemNotFound:
        return KeyResult::missing;
    default:
        return KeyResult::unavailable;
    }
}
} // namespace
KeyResult macKey(const std::string &scope, bool create, std::array<unsigned char, 32> &key, bool authorized) {
    @autoreleasepool {
        static std::mutex keyMutex;
        std::lock_guard lock(keyMutex);
        KeyInteraction interaction;
        if ((create && authorized) || !interaction.allow(authorized))
            return KeyResult::unavailable;
        LAContext *context = [LAContext new];
        context.interactionNotAllowed = !authorized;
        NSDictionary *item = @{
            (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrAccount : [NSString stringWithUTF8String:scope.c_str()],
            (__bridge id)kSecAttrService : @"io.github.ankidesk.native.agent.seal.v1"
        };
        NSMutableDictionary *query = [item mutableCopy];
        query[(__bridge id)kSecUseAuthenticationContext] = context;
        query[(__bridge id)kSecReturnData] = @YES;
        CFTypeRef found = nullptr;
        auto status = SecItemCopyMatching((__bridge CFDictionaryRef)query, &found);
        if (status == errSecSuccess) {
            NSData *data = CFBridgingRelease(found);
            if (![data isKindOfClass:NSData.class] || data.length != key.size())
                return KeyResult::unavailable;
            [data getBytes:key.data() length:key.size()];
            return KeyResult::ready;
        }
        if (!create || status != errSecItemNotFound)
            return denied(status);
        randombytes_buf(key.data(), key.size());
        NSMutableDictionary *add = [item mutableCopy];
        add[(__bridge id)kSecUseAuthenticationContext] = context;
        add[(__bridge id)kSecValueData] = [NSData dataWithBytes:key.data() length:key.size()];
        add[(__bridge id)kSecAttrAccessible] = (__bridge id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly;
        if (SecItemAdd((__bridge CFDictionaryRef)add, nullptr) != errSecSuccess) {
            sodium_memzero(key.data(), key.size());
            return KeyResult::unavailable;
        }
        return KeyResult::ready;
    }
}
} // namespace ad
