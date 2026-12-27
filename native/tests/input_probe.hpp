#pragma once
#include "../session/input_session.hpp"
#include <atomic>
#include <mutex>
#include <cstdlib>
#include <filesystem>
namespace fixture {
namespace i = ad::input;
inline std::vector<i::Event> vectors() {
    return {i::Move{1, {0, .5}},
            i::Button{1, true, {.5, .75}},
            i::Move{3, {.25, .5}},
            i::Button{1, false, {.25, .5}},
            i::Button{2, true, {0, 1}},
            i::Button{2, false, {0, 1}},
            i::Wheel{-1.5, 3, {.25, .5}},
            i::Key{0xe3, true},
            i::Key{6, true},
            i::Key{6, false},
            i::Key{0xe3, false},
            i::Text{"中文🙂"},
            i::Touch{3, {.5, .25}, {0, 1}, 290},
            i::System{1}};
}
// This fixture has no OS sink. Each message must be the expected hardcoded
// sample. The reliable and unordered channels are checked independently.
class InputProbe {
    std::mutex guard;
    unsigned index = 0;
    bool announced = false;
    const std::vector<i::Event> expected = vectors();
    i::Pressed state{{true, true, false, true, false}};
    unsigned moves = 0;
    size_t committed = 0;
    unsigned parts = 0;

    // Only the dedicated, synthetic single-screen desktop pair enables this
    // fixture. No key event or clipboard contents are read from the machine.
    static const std::string &commit() {
        static const auto value = []() -> std::string {
#if defined(AD_TEST_ORIGIN) && defined(AD_PATTERN_ONLY)
#ifdef __APPLE__
            const std::filesystem::path root = "profile";
#else
            const auto *temp = std::getenv("TEMP");
            if (!temp)
                return {};
            const auto root = std::filesystem::path(temp).parent_path();
#endif
            if (std::filesystem::is_regular_file(root / "fixture-typing-commit")) {
                std::string text(4095, 'x');
                while (text.size() + 7 <= 32768)
                    text += "🙂拼";
                text.resize(32768, 'z');
                return text;
            }
#endif
            return {};
        }();
        return value;
    }

  public:
    std::atomic_bool authorized{false}, invalid{false};
    void accept(bool pointer, std::string_view packet) noexcept {
        if (!authorized || invalid)
            return;
        try {
            std::lock_guard lock(guard);
            auto value = i::decode(pointer, packet);
            if (pointer) {
                auto seq = std::get<i::Move>(value).seq;
                i::valid((seq == 1 || seq == 3) && packet == i::encode(expected[seq - 1]).bytes);
                moves |= seq == 1 ? 1 : 2;
                state.accept(value);
            } else {
                while (index < 12 && std::holds_alternative<i::Move>(expected[index]))
                    ++index;
                if (index == 12) {
                    const auto &text = std::get<i::Text>(value).content;
                    i::valid(!text.empty() && text.size() <= 4096 && committed + text.size() <= commit().size() &&
                             commit().compare(committed, text.size(), text) == 0 && state.accept(value));
                    committed += text.size();
                    ++parts;
                    return;
                }
                i::valid(index < 12 && packet == i::encode(expected[index]).bytes && state.accept(value));
                ++index;
            }
        } catch (...) {
            invalid = true;
        }
    }
    unsigned commitParts() {
        std::lock_guard lock(guard);
        return parts;
    }
    bool ready() {
        std::lock_guard lock(guard);
        if (!announced && index == 12 && moves == 3 && committed == commit().size()) {
            i::valid(state.revoke().empty());
            announced = true;
            authorized = false;
            return true;
        }
        return false;
    }
    static void send(auto write, i::KeyTarget peer = i::KeyTarget::desktop) {
        auto e = vectors();
        for (unsigned n = 0; n < 12; n++)
            write(i::encode(e[n]));
        if (!commit().empty()) {
            i::valid(!i::mobileTarget(peer));
            i::ViewerInput input;
            input.bind([&](const i::Frame &frame) {
                write(frame);
                return true;
            }, peer);
            input.focus(true);
            input.text(commit());
            i::valid(input.good());
            input.disconnect();
        }
        if (peer == i::KeyTarget::androidNavigation) {
            // Exercise the actual menu dispatch into a fixed in-memory
            // Android test sink. Never enabled in a shipping binary.
            i::ViewerInput input;
            input.bind([&](const i::Frame &frame) {
                write(frame);
                return true;
            }, peer);
            input.focus(true);
            for (unsigned n = 0; n < i::shortcuts.size(); ++n)
                i::valid(input.choose(n));
            input.disconnect();
        }
    }
};
} // namespace fixture
