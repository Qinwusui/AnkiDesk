package signal

import (
	"context"
	"errors"
	"strings"
	"sync"
	"time"

	pb "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
	"github.com/Qinwusui/AnkiDesk/server/internal/relaybudget"
)

// RelayBudget is shared by signaling and the local-only pilot administrator.
// No database operations or Cloudflare requests may run under Hub.mu.
type RelayBudget interface {
	Reserve(context.Context, string, string) (string, error)
	Activate(context.Context, string, string) (time.Time, error)
	Renew(context.Context, string) (time.Time, error)
	Check(context.Context, string) (time.Time, error)
	Release(context.Context, string) error
	Queue(context.Context, string) error
	Pending(context.Context) ([]string, error)
	Revoked(context.Context, string) error
}

// Installed grants are immutable. Pointer identity fences late async checks,
// even when the same controller has just renewed or replaced a grant.
type relayGrant struct {
	token, username    string
	deadline, rotateAt time.Time
}

func (g *relayGrant) update(sid string, sequence uint64) *pb.RelayUpdate {
	remaining := time.Until(g.deadline).Milliseconds()
	if remaining < 1 || remaining > 60000 {
		return nil
	}
	return &pb.RelayUpdate{SessionId: sid, GrantId: g.token, Sequence: sequence,
		State: pb.RelayState_RELAY_STATE_GRANTED, ExpiresUnixMs: g.deadline.UnixMilli(),
		ValidForMs: uint32(remaining), MaxTotalVideoBps: 5_000_000}
}

func (h *Hub) guarded() bool { return h.directOnly || h.budget != nil }

func stunOnly(ice *pb.IceServer) *pb.IceServer {
	out := &pb.IceServer{}
	for _, url := range ice.Urls {
		if strings.HasPrefix(url, "stun:") {
			out.Urls = append(out.Urls, url)
		}
	}
	return out
}

func updateRelay(u *pb.RelayUpdate) *pb.ServerMessage {
	return &pb.ServerMessage{Payload: &pb.ServerMessage_RelayUpdate{RelayUpdate: u}}
}

func denyRelay(c *clientConn, r *pb.RelayRequest) {
	if c.relayBudget && len(r.GetSessionId()) <= 64 {
		c.send(updateRelay(&pb.RelayUpdate{SessionId: r.GetSessionId(), Sequence: r.GetSequence(), State: pb.RelayState_RELAY_STATE_DENIED}))
	}
}

func (h *Hub) peersReadyLocked(s *liveSession, c, b *clientConn) bool {
	return s != nil && h.liveByID[s.id] == s && s.accepted && s.relayReady && s.transferRoute == 0 &&
		c != nil && b != nil && c.relayBudget && b.relayBudget && h.byDevice[s.controller] == c && h.byDevice[s.host] == b &&
		c.userID == s.controllerUserID && b.userID == s.hostUserID && (s.lease == nil || len(s.lease.missing) == 0 && s.resumable(time.Now()))
}

func (h *Hub) handleRelay(ctx context.Context, c *clientConn, r *pb.RelayRequest) {
	if h.budget == nil || h.directOnly || h.turn == nil || r.GetSequence() == 0 || !c.relayBudget {
		denyRelay(c, r)
		return
	}
	h.mu.Lock()
	s := h.liveByID[r.SessionId]
	if s == nil || h.byDevice[c.deviceID] != c || !s.includes(c.deviceID) {
		h.mu.Unlock()
		denyRelay(c, r)
		return
	}
	old := s.grant
	// Either party can release its current grant, not a later grant for the same desktop.
	if r.Action == pb.RelayAction_RELAY_ACTION_RELEASE && old != nil && old.token == r.GrantId {
		h.detachRelayLocked(s)
		h.mu.Unlock()
		h.releaseGrant(old)
		return
	}
	host := h.byDevice[s.host]
	acquire := r.Action == pb.RelayAction_RELAY_ACTION_ACQUIRE && old == nil && r.GrantId == ""
	renew := r.Action == pb.RelayAction_RELAY_ACTION_RENEW && old != nil && old.token == r.GrantId && time.Now().Before(old.deadline)
	if s.relayBusy || !h.peersReadyLocked(s, c, host) || r.Sequence <= s.relaySeq || (!acquire && !renew) {
		h.mu.Unlock()
		denyRelay(c, r)
		return
	}
	s.relaySeq = r.Sequence
	s.relayBusy = true
	h.mu.Unlock()
	defer func() { h.mu.Lock(); s.relayBusy = false; h.mu.Unlock() }()
	ctx, cancel := context.WithTimeout(ctx, 9*time.Second)
	defer cancel()
	if h.limiter != nil {
		dec, err := h.limiter.Allow(ctx, "relay_req:"+c.userID, 40, time.Minute)
		if err != nil || !dec.Allowed {
			denyRelay(c, r)
			return
		}
	}
	grant, ice, err := h.authorizeRelay(ctx, s, old)
	if err != nil {
		if old != nil && errors.Is(err, relaybudget.ErrDenied) {
			h.stopRelay(s, old)
		} else {
			denyRelay(c, r)
		}
		return
	}
	h.mu.Lock()
	u := grant.update(s.id, r.Sequence)
	if !h.peersReadyLocked(s, c, host) || s.relaySeq != r.Sequence || s.grant != old || u == nil {
		h.mu.Unlock()
		if old != nil {
			h.stopRelay(s, old)
		} else {
			h.releaseGrant(grant)
		}
		return
	}
	s.grant = grant
	send := func(peer *clientConn) bool {
		if ice != nil {
			u.IceServers = peer.compatibleICE([]*pb.IceServer{ice})
		}
		return peer.send(updateRelay(u))
	}
	delivered := send(host) && send(c)
	if !delivered {
		h.detachRelayLocked(s)
	}
	h.mu.Unlock()
	if !delivered {
		h.releaseGrant(grant)
	}
}

func (h *Hub) authorizeRelay(ctx context.Context, s *liveSession, old *relayGrant) (*relayGrant, *pb.IceServer, error) {
	var grant relayGrant
	if old == nil && !h.allowRelayStart(ctx, s) {
		return nil, nil, relaybudget.ErrDenied
	}
	if old != nil {
		grant = *old
		until, err := h.budget.Renew(ctx, old.token)
		if err != nil {
			return nil, nil, err
		}
		grant.deadline = until
		if time.Now().Before(old.rotateAt) {
			return &grant, nil, nil
		}
	}
	// Reserve also disallows rotation during a telemetry outage. A valid
	// existing relay may keep its current credential within the outage grace.
	token, err := h.budget.Reserve(ctx, s.id, s.controllerUserID)
	if err != nil {
		if old != nil && errors.Is(err, relaybudget.ErrDenied) {
			if until, checkErr := h.budget.Check(ctx, old.token); checkErr == nil {
				grant.deadline = until
				return &grant, nil, nil
			}
		}
		return nil, nil, err
	}
	if old != nil && token != old.token {
		h.releaseGrant(&relayGrant{token: token})
		return nil, nil, relaybudget.ErrDenied
	}
	grant.token = token
	ice, err := h.turn.Issue(ctx, token, relaybudget.CredentialTTL, false)
	if err != nil || ice.GetUsername() == "" || ice.GetCredential() == "" || len(ice.GetUrls()) == 0 {
		if old == nil {
			h.releaseGrant(&grant)
		}
		if ice.GetUsername() != "" {
			h.queueLate(ice.Username)
		}
		return nil, nil, errors.New("TURN credential unavailable")
	}
	until, err := h.budget.Activate(ctx, token, ice.Username)
	if err != nil {
		h.queueLate(ice.Username)
		if old == nil {
			h.releaseGrant(&grant)
		}
		return nil, nil, err
	}
	grant.deadline, grant.username = until, ice.Username
	grant.rotateAt = time.Now().Add(4 * time.Minute)
	return &grant, ice, nil
}

// detachRelayLocked does not close the desktop: the peers can keep or retry P2P.
func (h *Hub) detachRelayLocked(s *liveSession) {
	stop := updateRelay(&pb.RelayUpdate{SessionId: s.id, GrantId: s.grant.token, Sequence: s.relaySeq, State: pb.RelayState_RELAY_STATE_STOP})
	s.grant = nil
	for _, id := range []string{s.controller, s.host} {
		if c := h.byDevice[id]; c != nil && c.relayBudget {
			c.send(stop)
		}
	}
}

func (h *Hub) stopRelay(s *liveSession, g *relayGrant) {
	h.mu.Lock()
	if h.liveByID[s.id] != s || s.grant != g {
		h.mu.Unlock()
		return
	}
	h.detachRelayLocked(s)
	h.mu.Unlock()
	h.releaseGrant(g)
}

func (h *Hub) releaseGrant(g *relayGrant) {
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
	defer cancel()
	if err := h.budget.Release(ctx, g.token); err != nil {
		h.log.Warn("TURN slot release failed; awaiting expiry")
		h.queueLate(g.username)
	}
}

func (h *Hub) queueLate(username string) {
	if username == "" {
		return
	}
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
	defer cancel()
	if err := h.budget.Queue(ctx, username); err != nil {
		h.log.Warn("TURN revocation queue unavailable; attempting direct revoke")
		go h.retryLate(username)
	}
}

// A provider response may arrive while PostgreSQL is down. First try a
// direct revoke, then hand the handle back to the durable queue on recovery.
func (h *Hub) retryLate(username string) {
	revoker, ok := h.turn.(turnRevoker)
	if !ok {
		return
	}
	ctx, cancel := context.WithTimeout(context.Background(), relaybudget.CredentialTTL)
	defer cancel()
	for delay := time.Second; ctx.Err() == nil; delay = min(30*time.Second, delay*2) {
		if revoker.Revoke(ctx, username) == nil {
			return
		}
		select {
		case <-ctx.Done():
			return
		case <-time.After(delay):
		}
		op, stop := context.WithTimeout(ctx, 2*time.Second)
		err := h.budget.Queue(op, username)
		stop()
		if err == nil {
			return
		}
	}
}

// RunRelayBudget enforces downgrades independently of client renewal traffic.
// Slow supplier revocations must never delay local STOP notifications.
func (h *Hub) RunRelayBudget(ctx context.Context) {
	if h.budget == nil {
		return
	}
	var workers sync.WaitGroup
	workers.Add(1)
	go func() {
		defer workers.Done()
		for ctx.Err() == nil {
			h.drainRevocations(ctx)
			select {
			case <-ctx.Done():
				return
			case <-time.After(2 * time.Second):
			}
		}
	}()
	defer workers.Wait()
	ticker := time.NewTicker(3 * time.Second)
	defer ticker.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
			h.reviewGrants(ctx)
		}
	}
}

func (h *Hub) reviewGrants(ctx context.Context) {
	h.mu.RLock()
	active := map[*liveSession]*relayGrant{}
	for _, s := range h.liveByID {
		if s.grant != nil {
			active[s] = s.grant
		}
	}
	h.mu.RUnlock()
	ctx, cancel := context.WithTimeout(ctx, 2500*time.Millisecond)
	defer cancel()
	for s, g := range active {
		until, err := h.budget.Check(ctx, g.token)
		if errors.Is(err, relaybudget.ErrDenied) || !time.Now().Before(g.deadline) || err == nil && !time.Now().Before(until) {
			h.stopRelay(s, g)
		}
	}
}

func (h *Hub) drainRevocations(ctx context.Context) {
	revoker, ok := h.turn.(turnRevoker)
	if !ok {
		return
	}
	op, cancel := context.WithTimeout(ctx, 3*time.Second)
	pending, err := h.budget.Pending(op)
	cancel()
	if err != nil {
		if ctx.Err() == nil {
			h.log.Warn("TURN revocation queue poll failed")
		}
		return
	}
	slots := make(chan struct{}, 8)
	var wg sync.WaitGroup
	for _, name := range pending {
		if ctx.Err() != nil {
			break
		}
		slots <- struct{}{}
		wg.Add(1)
		go func() {
			defer wg.Done()
			defer func() { <-slots }()
			op, cancel := context.WithTimeout(ctx, 8*time.Second)
			defer cancel()
			if revoker.Revoke(op, name) != nil {
				h.log.Warn("TURN revoke failed; retry scheduled")
				return
			}
			if h.budget.Revoked(op, name) != nil {
				h.log.Warn("TURN revocation acknowledgement failed")
			}
		}()
	}
	wg.Wait()
}
