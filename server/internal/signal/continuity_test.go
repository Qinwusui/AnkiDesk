package signal

import (
	"context"
	"crypto/sha256"
	pb "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
	"github.com/google/uuid"
	"google.golang.org/protobuf/proto"
	"testing"
	"time"
)

func readQueued(t *testing.T, c *clientConn) *pb.ServerMessage {
	t.Helper()
	var m pb.ServerMessage
	select {
	case raw := <-c.out:
		if len(raw) == 0 || proto.Unmarshal(raw, &m) != nil {
			t.Fatal("invalid queued frame")
		}
	default:
		t.Fatal("no queued frame")
	}
	return &m
}
func TestContinuityOwnershipAndRevocation(t *testing.T) {
	for _, mode := range []string{"valid", "no-proof", "wrong-role", "wrong-key", "expired", "duplicated", "replaced", "revoked-offline", "other-device", "stale-conn", "independent-expiry"} {
		t.Run(mode, func(t *testing.T) {
			ctx := context.Background()
			u := uuid.NewString()
			d := newStubDevices()
			h := NewHub(Config{Devices: d})
			clone := func(id string) *clientConn {
				r, _ := d.LookupActiveForUser(ctx, u, id)
				return &clientConn{deviceID: id, userID: u, continuity: true, keyHash: sha256.Sum256(r.PublicKey), out: make(chan []byte, 32)}
			}
			add := func() *clientConn { c := clone(d.add(u, "test")); h.byDevice[c.deviceID] = c; return c }
			a, b, other := add(), add(), add()
			sid := uuid.NewString()
			h.handleConnectRequest(ctx, a, &pb.ConnectRequest{SessionId: sid, TargetDeviceId: b.deviceID, SupportsAccountAuth: true})
			readQueued(t, b)
			t.Cleanup(func() { h.endSession(ctx, sid, pb.EndReason_END_REASON_PEER_CLOSED, "") })
			h.handleConnectResponse(ctx, b, &pb.ConnectResponse{SessionId: sid, Accepted: true, AllowAccountAuth: true})
			ap := readQueued(t, a).GetSessionReady().GetContinuityProof()
			bp := readQueued(t, b).GetSessionReady().GetContinuityProof()
			if len(ap) != 32 || len(bp) != 32 || string(ap) == string(bp) {
				t.Fatal("proofs not scoped")
			}
			h.unregisterConn(b)
			if !h.IsSessionAccepted(sid) {
				t.Fatal("lease lost during grace")
			}
			next := clone(b.deviceID)
			claim := &pb.ContinuityClaim{SessionId: sid, Proof: bp}
			claims := []*pb.ContinuityClaim{claim}
			switch mode {
			case "no-proof":
				claims = nil
			case "wrong-role":
				claim.Proof = ap
			case "other-device":
				if len(h.validateClaims(ctx, other, claims)) != 0 {
					t.Fatal("third device claimed session")
				}
				return
			case "wrong-key":
				next.keyHash[0] ^= 1
			case "expired":
				h.mu.Lock()
				h.liveByID[sid].lease.missing[b.deviceID] = time.Now().Add(-time.Second)
				h.mu.Unlock()
			case "duplicated":
				claims = append(claims, claim)
			case "revoked-offline":
				h.NotifyDeviceChanged(u, b.deviceID)
				if h.IsSessionAccepted(sid) {
					t.Fatal("offline revocation ignored")
				}
				return
			case "independent-expiry":
				h.unregisterConn(a)
				h.mu.RLock()
				until := h.liveByID[sid].lease.missing[a.deviceID]
				h.mu.RUnlock()
				h.installConnection(next, h.validateClaims(ctx, next, claims))
				h.mu.RLock()
				defer h.mu.RUnlock()
				if h.liveByID[sid].lease.missing[a.deviceID] != until || len(h.liveByID[sid].lease.missing) != 1 {
					t.Fatal("one reconnect extended another lease")
				}
				return
			case "replaced":
				d.mu.Lock()
				rec := d.records[a.deviceID]
				rec.PublicKey[0] ^= 1
				d.records[a.deviceID] = rec
				d.mu.Unlock()
			}
			valid := h.validateClaims(ctx, next, claims)
			h.installConnection(next, valid)
			ack := readQueued(t, next).GetHelloAck()
			if mode == "valid" || mode == "stale-conn" {
				if len(ack.GetRetainedSessionIds()) != 1 || ack.RetainedSessionIds[0] != sid || !h.IsSessionAccepted(sid) {
					t.Fatal("valid reconnect rejected")
				}
				h.dispatchMessage(ctx, b, &pb.ClientMessage{Payload: &pb.ClientMessage_SessionEnd{SessionEnd: &pb.SessionEnd{SessionId: sid}}})
				if !h.IsSessionAccepted(sid) {
					t.Fatal("stale transport closed current session")
				}
				h.mu.RLock()
				available := h.canReserveLocked(other, next, 0)
				h.mu.RUnlock()
				if available {
					t.Fatal("a second controller acquired a reserved role")
				}
			} else if len(ack.GetRetainedSessionIds()) != 0 || h.IsSessionActive(sid) {
				t.Fatal("invalid lease survived")
			}
		})
	}
}

func TestManyViewersResumeIndependently(t *testing.T) {
	ctx := t.Context()
	u := uuid.NewString()
	d := newStubDevices()
	h := NewHub(Config{Devices: d})
	add := func() *clientConn {
		id := d.add(u, "test")
		r, _ := d.LookupActiveForUser(ctx, u, id)
		c := &clientConn{deviceID: id, userID: u, continuity: true, keyHash: sha256.Sum256(r.PublicKey), out: make(chan []byte, 32)}
		h.byDevice[id] = c
		return c
	}
	a := add()
	var claims []*pb.ContinuityClaim
	for i := 0; i < 12; i++ {
		b := add()
		sid := uuid.NewString()
		h.handleConnectRequest(ctx, a, &pb.ConnectRequest{SessionId: sid, TargetDeviceId: b.deviceID, SupportsAccountAuth: true})
		readQueued(t, b)
		t.Cleanup(func() { h.endSession(ctx, sid, pb.EndReason_END_REASON_PEER_CLOSED, "") })
		h.handleConnectResponse(ctx, b, &pb.ConnectResponse{SessionId: sid, Accepted: true, AllowAccountAuth: true})
		proof := readQueued(t, a).GetSessionReady().GetContinuityProof()
		readQueued(t, b)
		if len(proof) != 32 {
			t.Fatal("missing per-session proof")
		}
		claims = append(claims, &pb.ContinuityClaim{SessionId: sid, Proof: proof})
	}
	h.unregisterConn(a)
	next := &clientConn{deviceID: a.deviceID, userID: u, continuity: true, keyHash: a.keyHash, out: make(chan []byte, 32)}
	if len(h.validateClaims(ctx, next, claims)) != len(claims) {
		t.Fatal("lost valid claims")
	}
	claims[6].Proof[0] ^= 1
	valid := h.validateClaims(ctx, next, claims)
	if len(valid) != len(claims)-1 || valid[claims[6].SessionId] != nil {
		t.Fatal("bad proof affected unrelated sessions")
	}
	if len(h.validateClaims(ctx, next, make([]*pb.ContinuityClaim, claimLimit+1))) != 0 {
		t.Fatal("oversize claims accepted")
	}
}
