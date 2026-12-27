#import <AppKit/AppKit.h>
#include <cassert>
#include <cstdio>
#include "../media/share_mac.hpp"
#include "../media/control_mac.hpp"

int main() {
    @autoreleasepool {
        const unsigned count = [LocalShare activeDisplayCount];
        assert(count >= 1 && count <= 3);
        assert(ad::input::selectedDisplay(true, true, 1, 42, 1, 2) == 42);
        assert(ad::input::selectedDisplay(true, true, 2, 42, 1, 2) == 0);
        assert(ad::input::selectedDisplay(false, true, 1, 42, 1, 1) == 0);
        assert(ad::input::focusedOnScreen(CGRectMake(0, 0, 1920, 1080), CGRectMake(100, 100, 400, 300)));
        assert(!ad::input::focusedOnScreen(CGRectMake(0, 0, 1920, 1080), CGRectMake(2000, 100, 400, 300)));
        {
            auto share = [LocalShare new];
            LocalShareScope scope(share);
            assert([share validSelection]);
            [share freeze:YES];
            assert(share.suspended);
            [share freeze:NO];
            assert(!share.suspended);
            displayChanged.store(true);
            assert(![share validSelection]);
            displayChanged.store(false);
            assert([share validSelection]);
        }
        try {
            auto share = [LocalShare new];
            LocalShareScope scope(share);
            throw 1;
        } catch (int) {
        }
        std::puts("PASS direct capture LocalShare state, activeDisplayCount, reconfiguration invalidation, and RAII cleanup");
    }
    return 0;
}
