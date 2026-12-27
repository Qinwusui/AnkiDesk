// No ServiceManagement calls or real login entries. Model races on the tray thread.
#define AD_TEST_ORIGIN 1
#include "../agent/login_mac.hpp"
#include <cassert>
#include <cstdio>
using namespace ad::login;
int main() {
    @autoreleasepool {
        auto make = [](AEEventID id) {
            return [NSAppleEventDescriptor
                appleEventWithEventClass:kCoreEventClass
                                 eventID:id
                        targetDescriptor:[NSAppleEventDescriptor currentProcessDescriptor]
                                returnID:kAutoGenerateReturnID
                           transactionID:kAnyTransactionID];
        };
        auto event = make(kAEOpenApplication);
        assert(!loginEvent(nil) && !loginEvent(event));
        auto why = [NSAppleEventDescriptor descriptorWithEnumCode:keyAELaunchedAsLogInItem];
        [event setParamDescriptor:why forKeyword:keyAEPropData];
        assert(loginEvent(event));
        auto plain = make(kAEOpenApplication);
        [plain setParamDescriptor:[NSAppleEventDescriptor descriptorWithBoolean:YES]
                       forKeyword:keyAELaunchedAsLogInItem];
        assert(loginEvent(plain));
        auto reopen = make(kAEReopenApplication);
        [reopen setParamDescriptor:why forKeyword:keyAEPropData];
        assert(!loginEvent(reopen));
        ad::State state;
        present(state, false);
        assert(!state.windowRequests.take());
        state.interactive = true;
        present(state, loginEvent(event));
        assert(!state.windowRequests.take());
        present(state, loginEvent(reopen));
        assert(state.windowRequests.take());
        state.windowRequests.request();
        present(state, true);
        assert(state.windowRequests.take());
        Status current = Status::off;
        unsigned writes = 0;
        auto read = [&] { return current; };
        auto write = [&](bool on) {
            ++writes;
            current = on ? Status::on : Status::off;
            return true;
        };
        auto yes = [](bool) { return true; };
        for (auto value :
             {Status::unavailable, Status::conflict, Status::notInstalled, Status::needsApproval}) {
            current = value;
            assert(change(state, value, read, yes, write) == Result::blocked);
        }
        current = Status::off;
        assert(change(state, Status::on, read, yes, write) == Result::blocked);
        assert(change(state, current, read, [](bool) { return false; }, write) == Result::cancelled);
        state.sharing = true;
        assert(change(state, current, read, yes, write) == Result::blocked);
        state.sharing = false;
        assert(change(
                   state, current, read,
                   [&](bool) {
                       ++state.sharingEpoch;
                       return true;
                   },
                   write) == Result::blocked);
        assert(change(
                   state, current, read,
                   [&](bool) {
                       current = Status::conflict;
                       return true;
                   },
                   write) == Result::blocked);
        current = Status::off;
        assert(!writes);
        assert(change(state, current, read, yes, write) == Result::changed && current == Status::on &&
               writes == 1);
        assert(change(state, current, read, yes, write) == Result::changed && current == Status::off &&
               writes == 2);
        assert(change(state, current, read, yes, [](bool) { return true; }) == Result::failed);
        assert(change(state, current, read, yes, [&](bool) {
                   current = Status::needsApproval;
                   return false;
               }) == Result::approval);
        // Only the tray thread can show a prompt, and stale UI requests may only refresh state.
        state.phase = ad::Phase::online;
        current = Status::off;
        unsigned prompts = 0;
        auto prompt = [&](Status shown) {
            assert(shown == current);
            ++prompts;
            request(state, label(shown));
            assert(state.loginRequest == Request::processing);
            assert(change(state, shown, read, yes, write) == Result::changed);
        };
        request(state, "refresh");
        service(state, read, prompt);
        assert(state.loginStatus == Status::off && prompts == 0);
        request(state, "off");
        request(state, "off");
        service(state, read, prompt);
        assert(state.loginStatus == Status::on && prompts == 1);
        request(state, "on");
        current = Status::off;
        service(state, read, prompt);
        assert(state.loginStatus == Status::off && prompts == 1);
        request(state, "off");
        state.sharing = true;
        service(state, read, prompt);
        state.sharing = false;
        assert(prompts == 1 && state.loginRequest == Request::idle);
        state.phase = ad::Phase::signIn;
        request(state, "off");
        assert(state.loginRequest == Request::idle);
        state.quit = true;
        assert(!available(state));
        puts("PASS macOS login Apple event, explicit reopen, tray consent, sharing race, external change, OS "
             "approval and failed verification");
    }
}
