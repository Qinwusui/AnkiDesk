#define AD_TEST_ORIGIN 1
#define AD_PATTERN_ONLY 1
#include "input_probe.hpp"
#include <cassert>
#include <iostream>

namespace i = ad::input;
int main() {
    using fixture::InputProbe;
    std::vector<i::Frame> frames;
    InputProbe::send([&](const auto &frame) { frames.push_back(frame); });
    assert(frames.size() == 12 + 9);
    std::string joined;
    for (unsigned j = 12; j < frames.size(); ++j) {
        auto &frame = frames[j];
        assert(!frame.pointer);
        auto value = std::get<i::Text>(i::decode(false, frame.bytes));
        assert(!value.content.empty() && value.content.size() <= 4096);
        joined += value.content;
    }
    assert(joined.size() == 32768 && joined.substr(4095, 7) == "🙂拼");
    auto push = [](InputProbe &probe, const i::Frame &frame) { probe.accept(frame.pointer, frame.bytes); };
    InputProbe allowed;
    for (auto &frame : frames)
        push(allowed, frame);
    assert(!allowed.ready() && !allowed.commitParts());
    allowed.authorized = true;
    for (auto &frame : frames) {
        assert(!allowed.ready());
        push(allowed, frame);
    }
    assert(!allowed.invalid && allowed.ready() && !allowed.ready() && allowed.commitParts() == 9);
    InputProbe altered, duplicate, missing;
    for (auto *probe : {&altered, &duplicate, &missing}) {
        probe->authorized = true;
        for (unsigned n = 0; n <= 12; ++n)
            push(*probe, frames[n]);
        assert(!probe->ready() && probe->commitParts() == 1);
    }
    push(altered, i::encode(i::Text{"wrong"}));
    assert(altered.invalid && !altered.ready());
    push(duplicate, frames[12]);
    assert(duplicate.invalid && !duplicate.ready());
    for (size_t n = 13; n + 1 < frames.size(); ++n)
        push(missing, frames[n]);
    assert(!missing.ready() && missing.commitParts() == 8);
    std::cout << "PASS 32768-byte typing fixture: 9 frames, authorization, alteration, duplicate and truncation\n";
}
