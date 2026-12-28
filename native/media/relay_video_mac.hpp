#pragma once
#include "../session/relay_budget.hpp"

// Reapply after SDP replacement, including ICE and codec renegotiations.
// Each negotiated slot keeps a reserved share even while its source is off.
inline void capRelayVideo(RTCPeerConnection *pc, bool budgetRelay) {
    if (!budgetRelay)
        return;
    const auto ceiling = ad::control::relayVideoKbps(true, unsigned(pc.transceivers.count)) * 1000;
    for (RTCRtpTransceiver *tx in pc.transceivers) {
        if (!tx.sender.track)
            continue;
        auto params = tx.sender.parameters;
        ad::auth::require(params.encodings.count == 1);
        for (RTCRtpEncodingParameters *layer in params.encodings) {
            if (!layer.maxBitrateBps || layer.maxBitrateBps.unsignedIntValue > ceiling)
                layer.maxBitrateBps = @(ceiling);
            if (layer.minBitrateBps && layer.minBitrateBps.unsignedIntValue > layer.maxBitrateBps.unsignedIntValue)
                layer.minBitrateBps = layer.maxBitrateBps;
        }
        tx.sender.parameters = params;
    }
}
