package signal

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"net/netip"
	"time"
)

// Scope short-lived counters to authenticated identities, not client-provided
// headers or session IDs. IPv6 privacy addresses on one /64 share a bucket.
func relayNetwork(remote string) string {
	addr := remoteAddrHost(remote).Unmap()
	if !addr.IsValid() {
		return ""
	}
	if addr.Is6() {
		addr = netip.PrefixFrom(addr, 64).Masked().Addr()
	}
	digest := sha256.Sum256(addr.AsSlice())
	return hex.EncodeToString(digest[:16])
}

// Both accepted proxy/fallback connections and explicit in-session grants pass
// this gate. It does not spend a start on a renewal or credential rotation.
func (h *Hub) allowRelayStart(ctx context.Context, s *liveSession) bool {
	h.mu.RLock()
	a, b := h.byDevice[s.controller], h.byDevice[s.host]
	ready := h.liveByID[s.id] == s && s.accepted && s.transferRoute == 0 && a != nil && b != nil && a != b &&
		a.userID == s.controllerUserID && b.userID == s.hostUserID && a.relayBudget && b.relayBudget &&
		a.verified && b.verified && a.keyHash != b.keyHash && a.network != ""
	h.mu.RUnlock()
	if !ready || h.limiter == nil || h.devices == nil {
		return false
	}
	for _, peer := range []*clientConn{a, b} {
		rec, err := h.devices.LookupActiveForUser(ctx, peer.userID, peer.deviceID)
		if err != nil || sha256.Sum256(rec.PublicKey) != peer.keyHash {
			return false
		}
	}
	limits := []struct {
		kind, key string
		max       int
		window    time.Duration
	}{
		{"user", a.userID, 8, time.Minute},
		{"key", hex.EncodeToString(a.keyHash[:16]), 12, time.Minute},
		{"network", a.network, 40, time.Minute},
		{"site", "starts", 100, time.Minute},
	}
	for _, limit := range limits {
		decision, err := h.limiter.Allow(ctx, "relay-start:"+limit.kind+":"+limit.key, limit.max, limit.window)
		if err != nil || !decision.Allowed {
			if err == nil {
				// At most one message per minute per scope, without identifiers.
				if notice, e := h.limiter.Allow(ctx, "relay-warn:"+limit.kind, 1, time.Minute); e == nil && notice.Allowed {
					h.log.Warn("relay admission throttled", "scope", limit.kind)
				}
			}
			return false
		}
	}
	return true
}
