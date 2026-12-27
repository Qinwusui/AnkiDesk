// Private macOS file keychain only. No real interactive request is executed.
// The production queries are compiled into this test with both destinations
// explicitly restricted to an ephemeral keychain outside ~/Library.
#if !defined(AD_KEY_FIXTURE) || defined(NDEBUG)
#error Dedicated assertion-enabled fixture required
#endif
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#import <LocalAuthentication/LocalAuthentication.h>
#include "../agent/key_recovery.hpp"
#include "../agent/transport.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <future>
#include <sodium.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace std::chrono_literals;
static SecKeychainRef isolated;
static int reads, writes, decisions;
static bool allowed() {
    Boolean enabled = false;
    assert(SecKeychainGetUserInteractionAllowed(&enabled) == errSecSuccess);
    return enabled;
}
static NSMutableDictionary *restricted(CFDictionaryRef dict) {
    assert(isolated);
    NSMutableDictionary *attrs = [(__bridge NSDictionary *)dict mutableCopy];
    assert([attrs[(__bridge id)kSecClass] isEqual:(__bridge id)kSecClassGenericPassword]);
    assert([attrs[(__bridge id)kSecAttrService] isEqual:@"io.github.ankidesk.native.agent.seal.v1"]);
    assert([attrs[(__bridge id)kSecAttrAccount] length] == 64);
    return attrs;
}
static OSStatus lookup(CFDictionaryRef attributes, CFTypeRef *out) {
    auto *query = restricted(attributes);
    LAContext *ctx = query[(__bridge id)kSecUseAuthenticationContext];
    assert(ctx);
    if (!ctx.interactionNotAllowed) {
        assert(allowed());
        ++decisions;
        return errSecUserCanceled; // never open an OS dialog from a test
    }
    assert(!allowed());
    ++reads;
    query[(__bridge id)kSecMatchSearchList] = @[(__bridge id)isolated];
    return SecItemCopyMatching((__bridge CFDictionaryRef)query, out);
}
static OSStatus insert(CFDictionaryRef attributes, CFTypeRef *out) {
    auto *add = restricted(attributes);
    LAContext *ctx = add[(__bridge id)kSecUseAuthenticationContext];
    assert(!allowed() && ctx.interactionNotAllowed);
    ++writes;
    add[(__bridge id)kSecUseKeychain] = (__bridge id)isolated;
    return SecItemAdd((__bridge CFDictionaryRef)add, out);
}
#define SecItemCopyMatching lookup
#define SecItemAdd insert
#include "../agent/key_mac.mm"
#undef SecItemCopyMatching
#undef SecItemAdd

namespace {
using namespace ad;
constexpr auto site = "https://127.0.0.1:19333";
constexpr auto user = "keyguard@example.invalid";
constexpr auto device = "01234567-1234-4000-8000-123456780011";
unsigned char password[32];
void unlock() { assert(SecKeychainUnlock(isolated, sizeof(password), password, true) == errSecSuccess); }
void openFixture(bool create) {
    auto root = fs::current_path();
    assert(root.parent_path() == fs::canonical(getenv("ANKIDESK_WORK_DIR")) / "tmp" &&
           root.filename().string().starts_with("keyguard-test-") && fs::is_regular_file("fixture-only"));
    assert(read(STDIN_FILENO, password, sizeof(password)) == sizeof(password));
    const auto path = root / "private.keychain";
    const bool prior = allowed();
    assert(SecKeychainSetUserInteractionAllowed(false) == errSecSuccess);
    if (create) {
        assert(!fs::exists(path) && !fs::is_symlink(path));
        assert(SecKeychainCreate(path.c_str(), sizeof(password), password, false, nullptr, &isolated) == errSecSuccess);
    } else {
        assert(fs::is_regular_file(path) && !fs::is_symlink(path));
        assert(SecKeychainOpen(path.c_str(), &isolated) == errSecSuccess);
        unlock();
    }
    char buf[4096];
    UInt32 n = sizeof(buf);
    assert(SecKeychainGetPath(isolated, &n, buf) == errSecSuccess && fs::path(buf).parent_path() == root);
    assert(SecKeychainSetUserInteractionAllowed(prior) == errSecSuccess);
}
void rejected(auto work) {
    try {
        work();
    } catch (const Denied &) {
        return;
    }
    assert(false && "unexpected identity access");
}
void load(Vault &vault) {
    Identity id;
    assert(vault.load(id, true) && id.device == device && id.refresh == "disposable-test-only");
}
void gateChecks() {
    State s;
    s.interactive = true;
    s.phase = Phase::keychain;
    auto old = s.keyGate.publish(KeyResult::access);
    auto current = s.keyGate.publish(KeyResult::access);
    assert(!s.keyGate.answer(old, KeyChoice::authorize));
    assert(!recoverFromMenu(s, [&](KeyResult) { ++s.sharingEpoch; return KeyChoice::authorize; }));
    s.sharing = true;
    assert(!recoverFromMenu(s, [](KeyResult) { assert(false); return KeyChoice::authorize; }));
    s.sharing = false;
    assert(!recoverFromMenu(s, [](KeyResult) { return KeyChoice::stop; }));
    assert(s.keyGate.pending() == current);
    assert(recoverFromMenu(s, [](KeyResult) { return KeyChoice::retry; }));
    assert(!s.keyGate.answer(current, KeyChoice::authorize));
    assert(s.keyGate.take(current) == KeyChoice::retry);
    assert(s.keyGate.take(current) == KeyChoice::stop);
    for (auto error : {KeyResult::unavailable, KeyResult::missing}) {
        auto token = s.keyGate.publish(error);
        assert(!s.keyGate.answer(token, KeyChoice::authorize));
        assert(s.keyGate.take(token) == KeyChoice::stop);
    }
    s.phase = Phase::online;
    assert(awaitKey(s, KeyResult::access, [] { return false; }) == KeyChoice::stop);
}
void exercise(const std::string &mode) {
    const bool prior = allowed();
    Vault vault(site, user, "system");
    if (mode == "fresh") {
        Identity id;
        assert(!vault.load(id, true) && !reads && !writes);
        vault.prepareEnrollment();
        assert(reads == 1 && writes == 1 && !fs::exists("device.sealed"));
        id.device = device;
        id.user = "01234567-1234-4000-8000-123456780010";
        id.refresh = "disposable-test-only";
        randombytes_buf(id.seed.data(), id.seed.size());
        vault.save(id, true);
        assert(reads == 1 && writes == 1);
    } else if (mode == "locked") {
        assert(SecKeychainLock(isolated) == errSecSuccess);
        State s;
        s.interactive = true;
        vault.recoverKey = [&](KeyResult problem) {
            assert(problem == KeyResult::access && allowed() == prior);
            return awaitKey(s, problem, [] { return false; });
        };
        auto worker = std::async(std::launch::async, [&] { load(vault); });
        auto wait = [&] {
            for (int i=0; i<200 && (!canRecover(s) || !s.keyGate.pending()); ++i)
                std::this_thread::sleep_for(10ms);
            assert(canRecover(s) && s.keyGate.pending());
        };
        wait();
        const auto ticket = s.keyGate.pending();
        rejected([] { Vault second(site,user,"system"); });
        assert(!recoverFromMenu(s, [](KeyResult) { return KeyChoice::stop; }));
        assert(worker.wait_for(300ms) == std::future_status::timeout && s.keyGate.pending() == ticket);
        assert(recoverFromMenu(s, [](KeyResult) { return KeyChoice::authorize; }));
        wait();
        assert(s.keyGate.pending() != ticket && !s.keyGate.answer(ticket, KeyChoice::authorize));
        unlock();
        assert(recoverFromMenu(s, [](KeyResult) { return KeyChoice::retry; }));
        worker.get();
        assert(decisions == 1 && reads == 2 && !writes && !s.keyGate.pending() && s.phase == Phase::starting);
    } else if (mode == "missing" || mode == "changed-signature") {
        int calls = 0;
        vault.recoverKey = [&](KeyResult result) {
            ++calls;
            assert(result == (mode == "missing" ? KeyResult::missing : KeyResult::access));
            return KeyChoice::stop;
        };
        rejected([&]{ load(vault); });
        assert(calls == 1 && reads == 1 && !writes && !decisions);
    } else if (mode == "changed-record") {
        assert(SecKeychainLock(isolated) == errSecSuccess);
        vault.recoverKey = [&](KeyResult result) {
            assert(result == KeyResult::access);
            vault.clear();
            unlock();
            return KeyChoice::retry;
        };
        rejected([&]{ load(vault); });
        assert(vault.signedOut() && reads == 2 && !writes && !decisions);
    } else if (mode == "noninteractive") {
        assert(SecKeychainSetUserInteractionAllowed(false) == errSecSuccess);
        load(vault);
        assert(!allowed() && reads == 1 && !writes && !decisions);
        assert(SecKeychainSetUserInteractionAllowed(prior) == errSecSuccess);
    } else {
        assert(mode == "read");
        load(vault);
        assert(reads == 1 && !writes && !decisions);
    }
    assert(allowed() == prior);
}
} // namespace
int main(int argc, char **argv) {
    @autoreleasepool {
        assert(argc == 2 && sodium_init() >= 0);
        std::string mode = argv[1];
        gateChecks();
        openFixture(mode == "fresh" || mode == "missing");
        exercise(mode);
        sodium_memzero(password, sizeof(password));
        CFRelease(isolated);
        printf("PASS keychain %d %s: reads=%d writes=%d simulated-dialogs=%d\n",AD_KEY_FIXTURE,
               mode.c_str(),reads,writes,decisions);
    }
}
