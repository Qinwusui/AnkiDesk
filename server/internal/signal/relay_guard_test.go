package signal

import (
	"context"
	"crypto/sha256"
	"errors"
	"github.com/Qinwusui/AnkiDesk/server/internal/ratelimit"
	"testing"
	"time"
)

type unavailableLimiter struct{}

func (unavailableLimiter) Allow(context.Context, string, int, time.Duration) (ratelimit.Decision, error) {
	return ratelimit.Decision{}, errors.New("unavailable")
}

func TestRelayStartChecksBothPeersBeforeMinting(t *testing.T) {
	d := newStubDevices()
	src, dst := d.add("u", "src"), d.add("v", "dst")
	h := NewHub(Config{Devices: d, Limiter: ratelimit.NewMemoryLimiter()})
	s := &liveSession{id: "x", controller: src, host: dst, controllerUserID: "u", hostUserID: "v", accepted: true}
	h.liveByID[s.id] = s
	for _, id := range []string{src, dst} {
		rec := d.records[id]
		h.byDevice[id] = &clientConn{deviceID: id, userID: rec.UserID, verified: true, relayBudget: true, network: relayNetwork("192.0.2.1:333"), keyHash: sha256.Sum256(rec.PublicKey)}
	}
	permit := func() bool { return h.allowRelayStart(t.Context(), s) }
	b := h.byDevice[dst]
	b.verified = false
	if permit() {
		t.Fatal("unverified host")
	}
	b.verified = true
	b.keyHash = h.byDevice[src].keyHash
	if permit() {
		t.Fatal("same key")
	}
	b.keyHash = sha256.Sum256(d.records[dst].PublicKey)
	s.transferRoute = 1
	if permit() {
		t.Fatal("file relay")
	}
	s.transferRoute = 0
	for i := range 8 {
		if !permit() {
			t.Fatalf("legitimate start %d denied", i)
		}
	}
	if permit() {
		t.Fatal("ninth start not limited")
	}
	h.limiter = unavailableLimiter{}
	if permit() {
		t.Fatal("limiter outage allowed issuance")
	}
	h.limiter = ratelimit.NewMemoryLimiter()
	delete(d.records, dst)
	if permit() {
		t.Fatal("revoked peer")
	}
}
func TestRelayNetworkIdentity(t *testing.T) {
	if relayNetwork("[2001:db8:1:2::1]:34") != relayNetwork("[2001:db8:1:2::99]:55") || relayNetwork("[2001:db8:1:2::1]:34") == relayNetwork("[2001:db8:1:3::1]:34") || relayNetwork("192.0.2.1:54") != relayNetwork("[::ffff:192.0.2.1]:22") || relayNetwork("bad") != "" {
		t.Fatal("unstable source network identity")
	}
}
