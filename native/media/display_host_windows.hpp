#pragma once
// One set of authorized local DXGI outputs, one WebRTC peer, one input
// authority. Only subscribed slots own a duplication and an encoder.
void Host::displaySession(const Json &init, const ctl::Grant &proof, const std::string &mine,
                          const std::string &theirs) {
    const unsigned count = init.at("displays").get<unsigned>();
    const bool control = init.at("allowControl").get<bool>();
    require(proof.verified() && proof.pulseSupported());
    ctl::DisplaySession state(true, count);
    const auto policy = init.at("displayPolicy").get<unsigned>();
    ctl::DisplayRates rates(policy, ctl::relayVideoKbps(init.value("budgetRelay", false), count));
    DisplayStats stats;
    ctl::DisplayTracks tracks(count);
    ctl::DisplayLayout layout;
    struct Slot {
        std::unique_ptr<Share> source;
        std::unique_ptr<video::HostEncoder> encoder;
#ifndef AD_PATTERN_ONLY
        std::unique_ptr<ad::input::WinSink> sink;
#endif
        unsigned tick = 0, submitted = 0, maxW = 0, maxH = 0;
        ad::videoStats::Meter meter;
        ad::videoStats::Counters metrics;
        bool ready = false, prepared = false;
    };
    displayGate(0, 0);
#ifndef AD_PATTERN_ONLY
    // Sources reference their confirmed output, so the list must outlive all slots.
    std::vector<ad::display::WindowsDisplay> approved;
#endif
    std::array<Slot, ad::media::maxDisplays> slots;
#ifdef AD_PATTERN_ONLY
    for (unsigned i = 0; i < count; i++)
        layout.push_back({i * 1920, 0, 1920, 1080});
    probe.authorized = control && init.value("inputProbe", false);
    unsigned lastProbe = 0;
#else
    auto all = ad::display::WindowsDisplay::available();
    if (all.size() < count)
        return;
    approved.assign(std::make_move_iterator(all.begin()), std::make_move_iterator(all.begin() + count));
    int left = approved[0].screen.x, top = approved[0].screen.y;
    for (auto &d : approved) {
        left = std::min(left, int(d.screen.x));
        top = std::min(top, int(d.screen.y));
    }
    for (unsigned i = 0; i < count; i++) {
        const auto &d = approved[i];
        require(d.current());
        layout.push_back({unsigned(d.screen.x - left), unsigned(d.screen.y - top), unsigned(d.screen.w),
                          unsigned(d.screen.h)});
        if (control)
            slots[i].sink = std::make_unique<ad::input::WinSink>(d.screen, d.desktop, d.monitor, d.count);
    }
#endif
    ctl::validateLayout(layout, count);
    auto live = [&] {
        if (!alive() || stoppedByPeer())
            return false;
        for (unsigned i = 0; i < count; ++i) {
            if (slots[i].source) {
                if (!slots[i].source->pump())
                    return false;
            }
#ifndef AD_PATTERN_ONLY
            else if (!approved[i].current())
                return false;
#endif
        }
        return true;
    };
    require(live());
    releaseViewers(init);
    require(live());
    clipboardReady();
    auto [width, height] = ctl::VideoProfile{}.fit(layout[0].w, layout[0].h);
    sendFrame(proof.viewGrant(width, height, control, layout));
    auto pc = connection();
    displays.create(pc, tracks);
    auto offer = ad::media::localSDP(pc, true);
    tracks.offer(offer, mine);
    sendFrame(ctl::description(true, offer));
    auto answer = ad::media::displaySDP(readFrame(), false);
    tracks.answer(answer, theirs);
    ad::media::checkDisplayAnswer(answer, count);
    require(rtcSetRemoteDescription(pc, answer.c_str(), "answer") >= 0 && live());
    rememberMedia(init, offer, answer);
    pulse.start(true, true, Clock::now());
    unsigned target = 0;
    ad::input::HostInput events(incoming);
    bool started = false, active = false, paused = false, switching = false;
    auto stopEvents = [&] {
        displayGate(state.revision(), 0);
        events.stop();
    };
    auto permit = [&] {
        if (!control || inputPaused() || holding || paused || state.waiting() || !active)
            return;
        if (!started) {
            events.start([&](const ad::input::Event &event, bool cleanup) {
#ifdef AD_PATTERN_ONLY
                if (cleanup)
                    return true;
                if (state.revision()) {
                    auto text = std::get_if<ad::input::Text>(&event);
                    require(text && text->content == "screen-check" && lastProbe != state.revision() &&
                            target == unsigned(std::countr_zero(state.mask())));
                    lastProbe = state.revision();
                    emit({{"op", "test-screen-input"}, {"serial", lastProbe}, {"target", target}});
                    return true;
                }
                auto f = ad::input::encode(event);
                probe.accept(f.pointer, f.bytes);
                return !probe.invalid;
#else
                return (*slots[target].sink)(event, cleanup);
#endif
            });
            started = true;
        } else
            events.resume();
        displayGate(state.revision(), state.mask());
    };
    auto apply = [&](unsigned mask) {
        require(live() && tracks.ready());
        rates.reset(mask);
        stats.reset();
        for (auto &s : slots) {
            s.meter.reset();
            s.prepared = false;
        }
        for (unsigned i = 0; i < count; i++)
            if (!(mask & (1u << i))) {
                slots[i].source.reset();
                slots[i].encoder.reset();
                slots[i].ready = false;
            }
        for (unsigned i = 0; i < count; i++)
            if (mask & (1u << i)) {
                require(live());
                auto &slot = slots[i];
                if (!slot.source) {
#ifdef AD_PATTERN_ONLY
                    slot.source = std::make_unique<Share>();
                    slot.source->display = int(i);
#else
                    slot.source = std::make_unique<Share>(notice, ctl::VideoProfile{}, approved[i], true);
#endif
                }
                if (!slot.encoder) {
                    slot.maxW = slot.source->width;
                    slot.maxH = slot.source->height;
                    slot.metrics = {};
                    slot.metrics.codec = "H264";
                    slot.encoder = std::make_unique<video::HostEncoder>(
                        slot.source->width, slot.source->height, 30, rates.target(i).kbps, true);
                }
                displays.senders[i].refresh = true;
            }
    };
    auto interrupt = [&] {
        stopEvents();
        rates.pause();
        stats.reset();
        for (unsigned i = 0; i < count; i++) {
            auto &s = slots[i];
            s.meter.reset();
            s.prepared = false;
            if (s.encoder)
                s.encoder->interrupt();
            displays.senders[i].refresh = true;
        }
    };
    apply(1);
    FrameTimer timer;
    auto origin = Clock::now(), until = origin + 15s, lastSwitch = Clock::time_point{};
#ifdef AD_PATTERN_ONLY
    auto sample = origin;
#endif
    stage = "multi-display";
    while (live()) {
        for (unsigned n = 0; n < 16 && pending(); n++) {
            auto frame = readFrame();
            auto msg = ad::wire::single(frame, 2);
            if (msg.tag == 8) {
                require(ctl::explicitDisconnect(frame));
                return;
            }
            if (msg.tag == 11)
                pulseRead(msg.bytes, [] {});
            else if (msg.tag == 10)
                rates.receive(msg.bytes, state, Clock::now(), pulse.rttMs(),
                              holding || paused || pauseForHandoff);
            else if (msg.tag == 12)
                state.read(msg.bytes);
            else
                throw auth::Invalid{};
        }
        if (!pulseTick([&](bool hold) {
                interrupt();
                if (!hold)
                    permit();
            }))
            break;
        serviceClipboard(active);
        if (paused != pauseForHandoff) {
            paused = pauseForHandoff;
            interrupt();
            exchange.suspend(holding || paused);
            if (!paused) {
                pulse.rotateInput();
                permit();
            }
            emit({{"op", paused ? "handoff-paused" : "handoff-resumed"}});
        }
#ifndef AD_PATTERN_ONLY
        if (serviceNotice(active, paused, [&](bool pause) {
                if (pause)
                    stopEvents();
                else
                    permit();
            }))
            for (auto &s : slots)
                if (s.source)
                    s.source->refreshNotice();
#endif
        if (holding || paused) {
            until = Clock::now() + 12s;
            Sleep(4);
            continue;
        }
        if ((!active || switching) && Clock::now() >= until)
            throw auth::Invalid{};
        if (active && state.waiting() && !switching) {
            stopEvents();
            if (Clock::now() - lastSwitch < 150ms) {
                Sleep(3);
                continue;
            }
            apply(state.requested());
            lastSwitch = Clock::now();
            until = lastSwitch + 10s;
            switching = true;
        }
        if (active && control && !state.waiting())
            require(drainDisplays(events, target, live));
        const auto mask = switching ? state.requested() : state.mask();
        auto next = Clock::now() + 4ms;
        bool ready = true;
        for (unsigned i = 0; i < count; i++)
            if (mask & (1u << i)) {
                auto &slot = slots[i];
                auto &tx = displays.senders[i];
                if (!rtcIsOpen(tx.id)) {
                    ready = false;
                    continue;
                }
                auto transmit = [&](t::View data) {
                    require(live() && !holding && !paused);
                    auto elapsed =
                        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - origin).count();
                    tx.submit(data.data(), data.size(), uint64_t(elapsed));
                    ++slot.submitted;
                    ++slot.metrics.frames;
                    slot.metrics.bytes += data.size();
                    slot.ready = true;
                };
                slot.encoder->pump(transmit);
                if (slot.encoder->pending()) {
                    slot.encoder->poll(transmit);
                    // A failed helper poll has retired both input pages. Do
                    // not submit the replacement software encoder's blank page.
                    if (!slot.encoder->mapped()) {
                        slot.prepared = false;
                        tx.refresh = true;
                    }
                }
                if (active && !switching) {
                    auto &metrics = slot.metrics;
                    metrics.width = slot.source->width;
                    metrics.height = slot.source->height;
                    metrics.codecMicros = slot.encoder->codecMicros();
                    metrics.rtt = pulse.rttMs();
                    if (auto local = publishVideo(slot.meter, metrics, false)) {
                        metrics.implementation = slot.encoder->implementation();
                        stats.record(i, metrics, *local);
#ifndef AD_PATTERN_ONLY
                        slot.source->stats(local->fps10, local->kbps);
#endif
                        rates.load(i, *local);
                    }
                }
                auto goal = rates.target(i);
                auto [w, h] = rates.extent(i, slot.maxW, slot.maxH);
                bool resize = w != slot.source->width || h != slot.source->height;
                if (resize) {
                    slot.prepared = false;
                    if (!slot.encoder->pending()) {
                        auto encoder = std::make_unique<video::HostEncoder>(w, h, 30, goal.kbps, true);
                        slot.source->resize(w, h);
                        slot.encoder = std::move(encoder);
                        slot.meter.reset();
                        rates.load(i, {});
                        tx.refresh = true;
                        resize = false;
                    }
                }
                // Only a flag is retained, never a borrowed span. The spare
                // NV12 page stays selected until submit advances the serial.
                // At most one prepared frame per track; never wait for another
                // track's encoder before pumping the next capture or control.
                if (!resize && !slot.prepared && rates.due(i, Clock::now())) {
                    auto pixels = slot.encoder->writable();
                    slot.prepared = slot.source->next(slot.tick++, tx.refresh, pixels);
                }
                if (slot.prepared && !slot.encoder->pending()) {
                    require(live());
                    slot.prepared = false;
                    auto pixels = slot.encoder->writable();
                    slot.encoder->submit(pixels, tx.refresh.exchange(false), goal.fps, goal.kbps, transmit);
                }
                if (!slot.prepared && !resize)
                    next = std::min(next, rates.next(i));
                ready = ready && slot.ready;
            }
        if (ready && !active) {
            active = true;
            beganSharing();
            permit();
            emit({{"op", "active"}, {"control", control}, {"canPause", true}});
        } else if (ready && switching) {
            auto ack = state.acknowledge();
            switching = false;
            permit();
            sendFrame(ack);
        }
#ifdef AD_PATTERN_ONLY
        require(!probe.invalid);
        if (probe.ready())
            emit({{"op", "input-probe"}});
        if (active && !state.waiting() && Clock::now() >= sample) {
            Json values = Json::array();
            for (unsigned i = 0; i < count; i++)
                values.push_back(slots[i].submitted);
            Json actual = Json::array();
            for (unsigned i = 0; i < count; ++i)
                actual.push_back(mask & (1u << i) ? rates.target(i).fps : 0);
            emit({{"op", "test-displays"},
                  {"serial", state.revision()},
                  {"mask", mask},
                  {"counts", values},
                  {"rates", actual}});
            sample = Clock::now() + 500ms;
        }
#endif
        if (active && !state.waiting())
            stats.publish(state, count, 0, pulse.rttMs());
        std::array<HANDLE, 3> replies{};
        for (unsigned i = 0; i < count; i++)
            if (slots[i].encoder)
                replies[i] = slots[i].encoder->completion();
        timer.wait(next, replies);
    }
    stopEvents();
}
