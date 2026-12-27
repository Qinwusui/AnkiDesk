// Test the actual Presence + frontend state machine. The only key provider
// linked into this executable is the pipe below, never Security.framework.
#if !defined(AD_TEST_ORIGIN) || !defined(__APPLE__) || defined(NDEBUG)
#error macOS loopback fixture only
#endif
#define main unusedLabMain
#include "../agent/main.cpp"
#undef main
#include <cassert>
#include <unistd.h>

namespace ad {
int tray(State &, std::function<void()>) { std::abort(); }
static int calls = 0;
KeyResult macKey(const std::string &, bool create, std::array<unsigned char, 32> &key, bool authorized) {
    assert(!authorized && create == !fs::exists("device.sealed"));
    if (++calls == 1)
        return KeyResult::access;
    assert(calls == 2 && read(STDIN_FILENO, key.data(), key.size()) == ssize_t(key.size()));
    return KeyResult::ready;
}
} // namespace ad

int main() {
    using namespace ad;
    assert(sodium_init() >= 0 && curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK);
    auto root = fs::current_path().parent_path();
    assert(root.filename() == "key-flow" && fs::is_regular_file(root / "fixture-only"));
    auto cfg = readConfig(fs::absolute("test.json"));
    assert(cfg.endpoint.origin.starts_with("https://127.0.0.1:") && cfg.interactive && cfg.storage == "test-fd");
    State state;
    state.frontend = state.interactive = true;
    state.windowRequests.request();
    // Use the system-vault branch with the fake provider above. All device
    // creation, rotation and signal authentication still go to the private lab.
    Vault vault(cfg.endpoint.origin, "native-interactive-v1", "system");
    vault.recoverKey = [&](KeyResult problem) {
        assert(problem == KeyResult::access);
        return awaitKey(state, problem, [&] { return Clock::now() >= cfg.end || fs::exists("stop"); });
    };
    Frontend ui(state, cfg.endpoint, root);
    std::jthread menu([&](std::stop_token done) {
        while (!done.stop_requested()) {
            if (canRecover(state) && fs::is_regular_file("fixture-retry")) {
                assert(recoverFromMenu(state, [](KeyResult) { return KeyChoice::retry; }));
                break;
            }
            std::this_thread::sleep_for(30ms);
        }
    });
    try {
        Presence(state, cfg, ui, &vault).run();
        assert(calls == 2 && state.pongs && fs::exists("stop"));
    } catch (const Denied &) {
        assert(calls == 1 && !state.pongs && fs::exists("stop") && !fs::exists("fixture-retry"));
        return 3;
    }
}
