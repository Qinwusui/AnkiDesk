#pragma once
#include "cpace.hpp"
#include "video_codecs.hpp"
#include "../agent/signal.hpp"
#include <cmath>
#include <utility>

namespace ad::control {
// Limits are requests inside the authenticated CPace transcript. They cannot
// select a capture source or grant inputs. Missing preferences remain 1080p30.
struct VideoProfile {
    enum Mode : unsigned { fixed, smart, detail, smooth };
    unsigned height = 1080, fps = 30, mode = fixed, displays = 1, codecs = 0;
    // Desktop-only CPace option. Zero means one aggregate rate (e.g. Android
    // switching screens); 1..4 select per-slot fixed/smart/detail/smooth.
    unsigned displayPolicy = 0;
    bool restartIce = false; // Session-only, never stored as a quality setting.
    bool autoDisplays = false; // Request dynamic multi-display discovery (tag 9).
    bool independent() const { return displayPolicy != 0; }
    unsigned screenMode() const { return displayPolicy ? displayPolicy - 1 : fixed; }
    std::string displayAnswer() const {
        auth::require(valid() && independent());
        return wire::data(1, "AnkiDesk/display-rate/1") + wire::number(2, displays) +
               wire::number(3, displayPolicy);
    }
    static std::string autoDisplayAnswer(unsigned count, unsigned policy) {
        auth::require((count == 2 || count == 3) && policy <= smooth + 1);
        return wire::data(1, "AnkiDesk/display-rate/1") + wire::number(2, count) +
               (policy ? wire::number(3, policy) : std::string{});
    }
    static std::pair<unsigned, unsigned> parseDisplayAnswer(wire::View answer) {
        auth::require(!answer.empty() && answer.size() <= 64 &&
                      wire::single(answer, 2, 1).bytes == "AnkiDesk/display-rate/1");
        auto count = wire::single(answer, 0, 2).value;
        unsigned policy = 0;
        wire::Reader fields(answer);
        while (auto f = fields.next()) {
            if (f->tag == 3) {
                auth::require(!policy && f->type == 0 && f->value >= 1 && f->value <= smooth + 1);
                policy = unsigned(f->value);
            } else {
                auth::require(f->tag == 1 || f->tag == 2);
            }
        }
        auth::require(count == 2 || count == 3);
        auto out = std::make_pair(unsigned(count), policy);
        auth::require(autoDisplayAnswer(out.first, out.second) == answer);
        return out;
    }
    static VideoProfile preset(unsigned mode) {
        return mode == smooth ? VideoProfile{1080, 30, smooth} : VideoProfile{2160, 60, mode};
    }
    bool valid() const {
        if (autoDisplays && displays != 1)
            return false;
        if ((displayPolicy && (displays == 1 || displayPolicy > smooth + 1)) || (codecs && displays != 1))
            return false;
        if (displays != 1 &&
            !((displays == 2 || displays == 3) && mode == fixed && height == 1080 && fps == 30))
            return false;
        if (mode > smooth)
            return false;
        if (mode != fixed) {
            auto p = preset(mode);
            return p.height == height && p.fps == fps;
        }
        return (height == 720 || height == 1080 || height == 1440 || height == 2160) &&
               (fps == 15 || fps == 24 || fps == 30 || fps == 60);
    }
    unsigned width() const { return height * 16 / 9; }
    std::pair<unsigned, unsigned> fit(double w, double h) const {
        auth::require(valid() && std::isfinite(w) && std::isfinite(h) && w >= 2 && h >= 2);
        auto scale = std::min({1., width() / w, height / h});
        return {std::max(2u, unsigned(w * scale) & ~1u), std::max(2u, unsigned(h * scale) & ~1u)};
    }
    std::string encode() const {
        auth::require(valid());
        if (codecs)
            video::Request::unpack(codecs);
        if (mode == fixed && height == 1080 && fps == 30 && displays == 1 && !codecs && !restartIce &&
            !autoDisplays)
            return {};
        return wire::data(1, "AnkiDesk/video-limits/1") + wire::number(2, height) + wire::number(3, fps) +
               (mode == fixed ? std::string{} : wire::number(4, mode)) +
               (displays == 1 ? std::string{} : wire::number(5, displays)) +
               (codecs ? wire::number(6, codecs) : std::string{}) +
               (displayPolicy ? wire::number(7, displayPolicy) : std::string{}) +
               (restartIce ? wire::number(8, 1) : std::string{}) +
               (autoDisplays ? wire::number(9, 1) : std::string{});
    }
    static VideoProfile parse(wire::View v) {
        if (v.empty())
            return {};
        auth::require(v.size() <= 64 && wire::single(v, 2, 1).bytes == "AnkiDesk/video-limits/1");
        auto h = wire::single(v, 0, 2).value, rate = wire::single(v, 0, 3).value;
        unsigned mode = fixed, displays = 1, codecs = 0, policy = 0;
        bool restart = false, autoDisp = false;
        wire::Reader fields(v);
        while (auto f = fields.next())
            if (f->tag == 4) {
                auth::require(mode == fixed && f->type == 0 && f->value >= smart && f->value <= smooth);
                mode = unsigned(f->value);
            } else if (f->tag == 5) {
                auth::require(displays == 1 && f->type == 0 && (f->value == 2 || f->value == 3));
                displays = unsigned(f->value);
            } else if (f->tag == 6) {
                auth::require(!codecs && f->type == 0);
                codecs = video::Request::unpack(f->value).pack();
            } else if (f->tag == 7) {
                auth::require(!policy && f->type == 0 && f->value > 0 && f->value <= smooth + 1);
                policy = unsigned(f->value);
            } else if (f->tag == 8) {
                auth::require(!restart && f->type == 0 && f->value == 1);
                restart = true;
            } else if (f->tag == 9) {
                auth::require(!autoDisp && f->type == 0 && f->value == 1);
                autoDisp = true;
            }
        auth::require(h <= 2160 && rate <= 60);
        VideoProfile profile{unsigned(h), unsigned(rate), mode, displays, codecs, policy, restart, autoDisp};
        auth::require(profile.valid() && profile.encode() == v);
        return profile;
    }
};
} // namespace ad::control
