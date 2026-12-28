package signal

import (
	"context"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/json"
	"errors"
	"time"

	pb "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
	"github.com/google/uuid"
	"github.com/redis/go-redis/v9"
)

// The signaling server can preserve ownership, never grant control. Only a
// still-running, previously approved worker can continue its own data stream.
const signalGrace = 5 * time.Minute
const continuityPrefix = "ankidesk:live:v1:"

// A proof with its canonical UUID is 74 bytes. Leave room for the signed hello.
const claimLimit = (maxFrameBytes - 4096) / 74

type leaseRecord struct {
	TURNUsername               string `json:",omitempty"` // Revocation handle only; never the credential.
	SignedOffer                bool
	ID, User, Controller, Host string
	ControllerUser, HostUser   string
	Route                      uint32
	ControllerHash, HostHash   [32]byte
	ControllerKey, HostKey     [32]byte
	Expires                    time.Time
}

func (r leaseRecord) controllerOwner() string {
	if r.ControllerUser != "" {
		return r.ControllerUser
	}
	return r.User
}

func (r leaseRecord) hostOwner() string {
	if r.HostUser != "" {
		return r.HostUser
	}
	return r.User
}

type continuityLease struct {
	record     leaseRecord
	missing    map[string]time.Time // server limits each missing party independently
	generation uint64
}

func (s *liveSession) includes(id string) bool { return s.controller == id || s.host == id }
func (s *liveSession) resumable(now time.Time) bool {
	if !s.accepted || s.releasePending || s.lease == nil || !now.Before(s.lease.record.Expires) {
		return false
	}
	for _, until := range s.lease.missing {
		if !now.Before(until) {
			return false
		}
	}
	return true
}

// Persist only digests, with a separate live TTL renewed by authenticated
// heartbeats. The Redis TTL can shrink on disconnect, never extend past a
// missing party's original deadline. Redis loss never grants a new lease.
func (h *Hub) persistLease(ctx context.Context, r leaseRecord) bool {
	if h.cache == nil {
		return true
	}
	encoded, err := json.Marshal(r)
	if err != nil {
		return false
	}
	ttl := min(signalGrace, time.Until(r.Expires))
	if ttl <= 0 {
		return false
	}
	return h.cache.SetNX(ctx, continuityPrefix+r.ID, encoded, ttl).Val()
}

// A lease can finish persisting after deletion already removed the live
// session. Remove only that exact record, preserving a later reuse of its ID.
func (h *Hub) discardLease(ctx context.Context, r leaseRecord) {
	if h.cache == nil {
		return
	}
	encoded, err := json.Marshal(r)
	if err != nil {
		return
	}
	cleanup, cancel := context.WithTimeout(context.WithoutCancel(ctx), 3*time.Second)
	defer cancel()
	_ = h.cache.Eval(cleanup, `if redis.call('get',KEYS[1]) == ARGV[1] then return redis.call('del',KEYS[1]) end return 0`, []string{continuityPrefix + r.ID}, string(encoded)).Err()
}

func (h *Hub) touchLeases(ctx context.Context, c *clientConn) {
	if h.cache == nil || !c.continuity {
		return
	}
	h.mu.RLock()
	if h.byDevice[c.deviceID] != c {
		h.mu.RUnlock()
		return
	}
	now := time.Now()
	limits := map[string]time.Time{}
	for _, s := range h.liveByID {
		if !s.includes(c.deviceID) || !s.resumable(now) {
			continue
		}
		until := minTime(s.lease.record.Expires, now.Add(signalGrace))
		for _, deadline := range s.lease.missing {
			until = minTime(until, deadline)
		}
		limits[continuityPrefix+s.id] = until
	}
	h.mu.RUnlock()
	if len(limits) == 0 {
		return
	}
	_, _ = h.cache.Pipelined(ctx, func(pipe redis.Pipeliner) error {
		for k, until := range limits {
			pipe.PExpireAt(ctx, k, until)
		}
		return nil
	})
}
func minTime(a, b time.Time) time.Time {
	if a.Before(b) {
		return a
	}
	return b
}

// RestoreContinuity runs before opening the API listener, reserving both roles even if a
// competing controller signs in before the old Host. No WebRTC secret is
// reissued. Both peers still have to return with their own per-side proofs.
func (h *Hub) RestoreContinuity(ctx context.Context) error {
	if h.cache == nil {
		return nil
	}
	var cursor uint64
	for {
		keys, next, err := h.cache.Scan(ctx, cursor, continuityPrefix+"*", 128).Result()
		if err != nil {
			return err
		}
		for _, key := range keys {
			raw, err := h.cache.Get(ctx, key).Bytes()
			if errors.Is(err, redis.Nil) {
				continue
			}
			if err != nil {
				return err
			}
			var r leaseRecord
			if json.Unmarshal(raw, &r) != nil || key != continuityPrefix+r.ID || uuid.Validate(r.ID) != nil || r.Controller == r.Host || r.Route > 3 || !r.Expires.After(time.Now()) || r.ControllerHash == ([32]byte{}) || r.HostHash == ([32]byte{}) {
				continue
			}
			if !h.validLease(ctx, r) {
				continue
			}
			if h.guarded() && (r.Route > 1 || r.TURNUsername != "") {
				// A legacy credential cannot be adopted as a budgeted relay lease.
				h.revokeTURN(r.TURNUsername)
				continue
			}
			ttl, err := h.cache.PTTL(ctx, key).Result()
			if err != nil {
				return err
			}
			if ttl <= 0 {
				continue
			}
			until := minTime(time.Now().Add(min(ttl, signalGrace)), r.Expires)
			ctrlUser, hostUser := r.controllerOwner(), r.hostOwner()
			s := &liveSession{turnUsername: r.TURNUsername, signedOffer: r.SignedOffer, id: r.ID, userID: ctrlUser, controllerUserID: ctrlUser, hostUserID: hostUser, crossAccount: ctrlUser != hostUser, host: r.Host, controller: r.Controller, transferRoute: r.Route, accountAuthCapable: true, accepted: true,
				lease: &continuityLease{record: r, missing: map[string]time.Time{r.Host: until, r.Controller: until}}}
			h.mu.Lock()
			if h.liveByID[r.ID] == nil && h.canReserveLocked(&clientConn{deviceID: r.Controller, parallelFiles: true}, &clientConn{deviceID: r.Host, parallelFiles: true}, r.Route) {
				h.liveByID[s.id] = s
				h.scheduleLeaseLocked(s)
			}
			h.mu.Unlock()
		}
		cursor = next
		if cursor == 0 {
			break
		}
	}
	return nil
}
func (h *Hub) validLease(ctx context.Context, r leaseRecord) bool {
	if h.sessions != nil {
		store, ok := h.sessions.(interface {
			ownsSession(context.Context, leaseRecord) bool
		})
		if !ok || !store.ownsSession(ctx, r) {
			return false
		}
	}
	for _, check := range []struct {
		user, id string
		digest   [32]byte
	}{
		{r.controllerOwner(), r.Controller, r.ControllerKey},
		{r.hostOwner(), r.Host, r.HostKey},
	} {
		dev, err := h.devices.LookupActiveForUser(ctx, check.user, check.id)
		if err != nil || dev.ID != check.id || dev.UserID != check.user || len(dev.PublicKey) != 32 || sha256.Sum256(dev.PublicKey) != check.digest {
			return false
		}
	}
	return true
}
func (p *PGStore) ownsSession(ctx context.Context, r leaseRecord) bool {
	id, err := scanUUID(r.ID)
	if err != nil {
		return false
	}
	row, err := p.q.GetConnectSession(ctx, id)
	return err == nil && !row.EndedAt.Valid && row.UserID.String() == r.controllerOwner() && row.ControllerDeviceID.String() == r.Controller && row.HostDeviceID.String() == r.Host
}
func (h *Hub) scheduleLeaseLocked(s *liveSession) {
	if s.timer != nil {
		s.timer.Stop()
	}
	lease := s.lease
	lease.generation++
	generation := lease.generation
	until := lease.record.Expires
	for _, deadline := range lease.missing {
		until = minTime(until, deadline)
	}
	s.timer = time.AfterFunc(time.Until(until), func() {
		h.mu.Lock()
		if h.liveByID[s.id] != s || lease.generation != generation {
			h.mu.Unlock()
			return
		}
		h.endLocked(context.Background(), s, pb.EndReason_END_REASON_TIMEOUT, "")
	})
}

// Device proof has already been checked. Read the immutable ownership records
// outside the hub lock; check that the exact session is still live at commit.
func (h *Hub) validateClaims(ctx context.Context, c *clientConn, claims []*pb.ContinuityClaim) map[string]*liveSession {
	valid := make(map[string]*liveSession)
	if !c.continuity || len(claims) > claimLimit {
		return valid
	}
	seen := map[string]bool{}
	for _, claim := range claims {
		id := claim.GetSessionId()
		if seen[id] {
			delete(valid, id)
			continue
		}
		seen[id] = true
		if len(claim.GetProof()) != 32 || uuid.Validate(id) != nil {
			continue
		}
		h.mu.RLock()
		s := h.liveByID[id]
		if s == nil || !s.includes(c.deviceID) || !s.resumable(time.Now()) {
			h.mu.RUnlock()
			continue
		}
		r := s.lease.record
		expectedOwner := r.controllerOwner()
		expected, key := r.ControllerHash, r.ControllerKey
		if c.deviceID == r.Host {
			expectedOwner = r.hostOwner()
			expected, key = r.HostHash, r.HostKey
		}
		if c.userID != expectedOwner {
			h.mu.RUnlock()
			continue
		}
		h.mu.RUnlock()
		actual := sha256.Sum256(claim.Proof)
		if c.keyHash == key && subtle.ConstantTimeCompare(actual[:], expected[:]) == 1 && h.validLease(ctx, r) {
			valid[id] = s
		}
	}
	return valid
}
func (h *Hub) installConnection(c *clientConn, valid map[string]*liveSession) *clientConn {
	h.mu.Lock()
	prev := h.byDevice[c.deviceID]
	ack := &pb.HelloAck{PingIntervalSeconds: pingIntervalSeconds}
	var abandon []*liveSession
	var downgrade []*relayGrant
	for _, s := range h.liveByID {
		if !s.includes(c.deviceID) {
			continue
		}
		if s.lease != nil && valid[s.id] == s && s.resumable(time.Now()) {
			if !c.relayBudget && s.grant != nil {
				downgrade = append(downgrade, s.grant)
				h.detachRelayLocked(s)
			}
			delete(s.lease.missing, c.deviceID)
			h.scheduleLeaseLocked(s)
			ack.RetainedSessionIds = append(ack.RetainedSessionIds, s.id)
		} else if prev != nil || s.lease != nil {
			abandon = append(abandon, s)
		}
	}
	// HelloAck must be the first queued message, before any presence or invite.
	c.send(&pb.ServerMessage{Payload: &pb.ServerMessage_HelloAck{HelloAck: ack}})
	h.byDevice[c.deviceID] = c
	if h.byUser[c.userID] == nil {
		h.byUser[c.userID] = map[string]*clientConn{}
	}
	h.byUser[c.userID][c.deviceID] = c
	h.mu.Unlock()
	for _, g := range downgrade {
		h.releaseGrant(g)
	}
	for _, s := range abandon {
		h.endIfCurrent(s, pb.EndReason_END_REASON_NOT_AUTHORIZED, c.deviceID)
	}
	return prev
}
func (h *Hub) endIfCurrent(s *liveSession, reason pb.EndReason, sender string) {
	h.mu.Lock()
	if h.liveByID[s.id] != s {
		h.mu.Unlock()
		return
	}
	h.endLocked(context.Background(), s, reason, sender)
}
