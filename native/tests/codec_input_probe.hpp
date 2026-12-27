#pragma once
#include "input_probe.hpp"
#ifndef AD_PATTERN_ONLY
#error This check requires both the pattern source and a synthetic input sink.
#endif
// Fixed events only. Hold one synthetic modifier when changing format. Once
// the new input epoch arrives, replay a packet from the old epoch immediately
// before a new one on the same reliable channel. Neither end has an OS sink.
namespace fixture {
class CodecInputProbe {
    enum State { idle, down, released, done } state = idle;
    std::string stale;
    static auto key(bool pressed) { return i::encode(i::Key{0xe1, pressed}).bytes; }

  public:
    bool consume(const i::Event &e, bool cleanup) {
        auto bytes = i::encode(e).bytes;
        if (state == idle && !cleanup && bytes == key(true)) {
            state = down;
            std::cerr << "codec-input-held" << std::endl;
        } else if (state == down && cleanup && bytes == key(false)) {
            state = released;
            std::cerr << "codec-input-released" << std::endl;
        } else if (state == released && !cleanup && bytes == i::encode(i::Text{"fresh"}).bytes) {
            state = done;
            std::cerr << "codec-input-fresh" << std::endl;
        } else {
            std::cerr << "codec-input-invalid" << std::endl;
            return false;
        }
        return true;
    }
    void tick(ctl::Pulse &pulse, unsigned revision, auto send) {
        if (state == idle && !revision && unlink("fixture-codec-input") == 0) {
            stale = pulse.wrap(i::encode(i::Text{"stale"}).bytes);
            send(pulse.wrap(key(true)));
            state = down;
        } else if (state == down && revision && pulse.wrap(i::encode(i::Text{"stale"}).bytes) != stale) {
            send(stale);
            send(pulse.wrap(i::encode(i::Text{"fresh"}).bytes));
            state = done;
            std::cerr << "codec-input-replayed" << std::endl;
        }
    }
};
} // namespace fixture
