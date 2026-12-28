package signal

import (
	"context"
	"crypto/ed25519"
	"errors"
	"net/http/httptest"
	"os"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/coder/websocket"
	"github.com/google/uuid"
	"github.com/jackc/pgx/v5/pgxpool"
	"google.golang.org/protobuf/proto"

	"github.com/Qinwusui/AnkiDesk/server/internal/account"
	pb "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
	"github.com/Qinwusui/AnkiDesk/server/internal/ratelimit"
	"github.com/Qinwusui/AnkiDesk/server/internal/relaybudget"
	"github.com/Qinwusui/AnkiDesk/server/internal/store"
	"github.com/Qinwusui/AnkiDesk/server/internal/turnusage"
)

type pilotIssuer struct {
	issued       atomic.Int32
	revoked      atomic.Int32
	mu           sync.Mutex
	hold, resume chan struct{}
}

func (p *pilotIssuer) Issue(_ context.Context, _ string, ttl time.Duration, direct bool) (*pb.IceServer, error) {
	if direct {
		return &pb.IceServer{Urls: []string{"stun:relay.example.org:3478", "turn:blocked.invalid"}, Username: "must-not-pass", Credential: "must-not-pass"}, nil
	}
	if ttl != 10*time.Minute {
		return nil, errors.New("wrong TTL")
	}
	p.issued.Add(1)
	p.mu.Lock()
	hold, resume := p.hold, p.resume
	p.hold, p.resume = nil, nil
	p.mu.Unlock()
	if hold != nil {
		close(hold)
		<-resume
	}
	return &pb.IceServer{Urls: []string{"turn:turn.cloudflare.com:3478?transport=udp"}, Username: uuid.NewString(), Credential: "temporary"}, nil
}
func (p *pilotIssuer) Revoke(context.Context, string) error { p.revoked.Add(1); return nil }

func TestDirectOnlyAndLegacyNeverReceiveTURN(t *testing.T) {
	for _, mode := range []string{"legacy", "direct", "file"} {
		t.Run(mode, func(t *testing.T) {
			issuer := &pilotIssuer{}
			hub := NewHub(Config{TURN: issuer, DirectOnly: mode == "direct", RelayBudget: &relaybudget.Store{}})
			a := &clientConn{deviceID: "a", userID: "u", relayBudget: true, out: make(chan []byte, 5)}
			b := &clientConn{deviceID: "b", userID: "u", relayBudget: mode != "legacy", out: make(chan []byte, 5)}
			hub.byDevice["a"], hub.byDevice["b"] = a, b
			sid := uuid.NewString()
			s := &liveSession{id: sid, controller: "a", host: "b", controllerUserID: "u", hostUserID: "u"}
			if mode == "file" {
				s.transferRoute = 1
			}
			hub.liveByID[sid] = s
			hub.handleConnectResponse(t.Context(), b, &pb.ConnectResponse{SessionId: sid, Accepted: true, AllowAccountAuth: true})
			for _, peer := range []*clientConn{a, b} {
				r := readQueued(t, peer).GetSessionReady()
				if r.GetCanRequestRelay() || len(r.GetIceServers()) != 1 || !proto.Equal(r.IceServers[0], &pb.IceServer{Urls: []string{"stun:relay.example.org:3478"}}) {
					t.Fatal("initial grant was not STUN only")
				}
			}
			hub.handleRelay(t.Context(), a, &pb.RelayRequest{SessionId: sid, Sequence: 1, Action: pb.RelayAction_RELAY_ACTION_ACQUIRE})
			if readQueued(t, a).GetRelayUpdate().GetState() != pb.RelayState_RELAY_STATE_DENIED || issuer.issued.Load() != 0 || !hub.IsSessionAccepted(sid) {
				t.Fatal("direct session was not preserved")
			}
			for _, route := range []uint32{2, 3} {
				hub.dispatchMessage(t.Context(), a, &pb.ClientMessage{Payload: &pb.ClientMessage_TransferRequest{TransferRequest: &pb.TransferRequest{SessionId: uuid.NewString(), Route: route}}})
				if readQueued(t, a).GetSessionEnded().GetReason() != pb.EndReason_END_REASON_REJECTED {
					t.Fatal("file relay accepted")
				}
			}
		})
	}
}

// Real WebSocket message framing and database; no production service or credentials.
func TestIntegrationPilotSignal(t *testing.T) {
	url := os.Getenv("ANKIDESK_TEST_DATABASE_URL")
	if url == "" {
		t.Skip("requires scratch PostgreSQL")
	}
	ctx := t.Context()
	if _, err := store.Migrate(ctx, url); err != nil {
		t.Fatal(err)
	}
	pool, err := pgxpool.New(ctx, url)
	if err != nil {
		t.Fatal(err)
	}
	defer pool.Close()
	owner, remote, cf := uuid.NewString(), uuid.NewString(), strings.ReplaceAll(uuid.NewString(), "-", "")
	exec := func(q string, args ...any) {
		t.Helper()
		if _, err := pool.Exec(ctx, q, args...); err != nil {
			t.Fatal(err)
		}
	}
	for _, u := range []string{owner, remote} {
		exec(`INSERT INTO users(id,email,email_verified_at) VALUES($1::uuid,$2,now())`, u, u+"@example.invalid")
	}
	now := time.Now().UTC().Truncate(time.Minute)
	anchor := now.Add(-time.Hour)
	start, end := turnusage.Period(anchor, now)
	snapshot := func(high int64) {
		s := turnusage.Snapshot{Start: start, End: end, Polled: now, Through: now, Reconciled: now, Samples: 2, HighWater: high, Observed: high, Windows: []turnusage.Window{{Start: start, End: now, Bytes: high}}}
		exec(`INSERT INTO turn_usage_snapshots(account_id,period_start,snapshot) VALUES($1,$2,$3) ON CONFLICT (account_id,period_start) DO UPDATE SET snapshot=excluded.snapshot`, cf, start, s)
	}
	snapshot(999_999_999_999)
	budget := relaybudget.New(pool, cf, anchor)
	issuer := &pilotIssuer{}
	d := newStubDevices()
	aID, bID := d.add(owner, "source"), d.add(remote, "target")
	h := NewHub(Config{Accounts: &stubAuth{tokens: map[string]account.User{"a": {ID: owner, EmailVerified: true}, "b": {ID: remote, EmailVerified: true}}}, Devices: d, TURN: issuer, RelayBudget: budget, Limiter: ratelimit.NewMemoryLimiter()})
	srv := httptest.NewServer(h)
	defer srv.Close()
	dial := func(id, token string) *websocket.Conn {
		ws, resp, e := websocket.Dial(ctx, "ws"+srv.URL[4:], nil)
		if resp != nil && resp.Body != nil {
			_ = resp.Body.Close()
		}
		if e != nil {
			t.Fatal(e)
		}
		sig := ed25519.Sign(d.privs[id], readServerMsg(t, ws).GetChallenge().GetNonce())
		sendClientMsg(t, ws, &pb.ClientMessage{Payload: &pb.ClientMessage_Hello{Hello: &pb.Hello{DeviceId: id, AccessToken: token, NonceSignature: sig, SupportsRelayBudget: true}}})
		if readServerMsg(t, ws).GetHelloAck() == nil {
			t.Fatal("hello")
		}
		return ws
	}
	a, b := dial(aID, "a"), dial(bID, "b")
	defer func() { _ = a.CloseNow(); _ = b.CloseNow() }()
	sid := uuid.NewString()
	sendClientMsg(t, a, &pb.ClientMessage{Payload: &pb.ClientMessage_ConnectRequest{ConnectRequest: &pb.ConnectRequest{SessionId: sid, TargetConnectCode: d.records[bID].ConnectCode}}})
	if readServerMsg(t, b).GetIncomingConnect() == nil {
		t.Fatal("invitation")
	}
	sendClientMsg(t, b, &pb.ClientMessage{Payload: &pb.ClientMessage_ConnectResponse{ConnectResponse: &pb.ConnectResponse{SessionId: sid, Accepted: true}}})
	for _, peer := range []*websocket.Conn{a, b} {
		r := readServerMsg(t, peer).GetSessionReady()
		if r.GetCanRequestRelay() != (peer == a) || len(r.GetIceServers()) != 1 || r.IceServers[0].Credential != "" {
			t.Fatal("initial ICE")
		}
	}
	request := func(peer *websocket.Conn, seq uint64, action pb.RelayAction, grant string) {
		sendClientMsg(t, peer, &pb.ClientMessage{Payload: &pb.ClientMessage_RelayRequest{RelayRequest: &pb.RelayRequest{SessionId: sid, Sequence: seq, Action: action, GrantId: grant}}})
	}
	expect := func(peer *websocket.Conn, state pb.RelayState) *pb.RelayUpdate {
		t.Helper()
		u := readServerMsg(t, peer).GetRelayUpdate()
		if u.GetState() != state || u.GetSessionId() != sid {
			t.Fatal("unexpected relay state", u.GetState(), state)
		}
		return u
	}
	admin := func(action, id string) {
		t.Helper()
		if err := budget.Admin(ctx, "operator", action, id, "test"); err != nil {
			t.Fatal(err)
		}
	}
	const acquire = pb.RelayAction_RELAY_ACTION_ACQUIRE
	const granted = pb.RelayState_RELAY_STATE_GRANTED
	const denied = pb.RelayState_RELAY_STATE_DENIED
	const stop = pb.RelayState_RELAY_STATE_STOP
	admin("add", remote)
	admin("remove", owner)
	request(a, 1, acquire, "")
	expect(a, denied)
	request(b, 1, acquire, "")
	expect(b, denied)
	if issuer.issued.Load() != 0 {
		t.Fatal("target list membership leaked to initiator")
	}
	admin("add", owner)
	// Removal after slot admission but before Cloudflare returns cannot leak ICE.
	hold, resume := make(chan struct{}), make(chan struct{})
	issuer.mu.Lock()
	issuer.hold, issuer.resume = hold, resume
	issuer.mu.Unlock()
	request(a, 2, acquire, "")
	select {
	case <-hold:
	case <-time.After(3 * time.Second):
		t.Fatal("provider call missing")
	}
	admin("remove", owner)
	close(resume)
	expect(a, denied)
	h.drainRevocations(ctx)
	if issuer.revoked.Load() != 1 {
		t.Fatal("late credential not revoked")
	}
	admin("add", owner)
	request(a, 3, acquire, "")
	u := expect(a, granted)
	if !proto.Equal(u, expect(b, granted)) || u.ValidForMs == 0 || u.ValidForMs > 60000 || len(u.IceServers) != 1 || u.MaxTotalVideoBps != 5000000 {
		t.Fatal("grant mismatch")
	}
	request(a, 3, acquire, "")
	expect(a, denied)
	request(a, 4, pb.RelayAction_RELAY_ACTION_RENEW, u.GrantId)
	if len(expect(a, granted).IceServers) != 0 || expect(b, granted).GrantId != u.GrantId {
		t.Fatal("renew reissued")
	}
	// A fallback is a fresh session: no old desktop authentication or ICE
	// credentials may be reused. Exercise both controller and host proxy cases.
	finish := func() {
		sendClientMsg(t, a, &pb.ClientMessage{Payload: &pb.ClientMessage_SessionEnd{SessionEnd: &pb.SessionEnd{SessionId: sid}}})
		if readServerMsg(t, b).GetSessionEnded().GetSessionId() != sid {
			t.Fatal("session did not close")
		}
		h.drainRevocations(ctx)
	}
	retry := func(prefer bool) {
		sid = uuid.NewString()
		sendClientMsg(t, a, &pb.ClientMessage{Payload: &pb.ClientMessage_ConnectRequest{ConnectRequest: &pb.ConnectRequest{SessionId: sid, TargetConnectCode: d.records[bID].ConnectCode, PreferRelay: prefer}}})
		if readServerMsg(t, b).GetIncomingConnect().GetSessionId() != sid {
			t.Fatal("fresh invitation missing")
		}
		sendClientMsg(t, b, &pb.ClientMessage{Payload: &pb.ClientMessage_ConnectResponse{ConnectResponse: &pb.ConnectResponse{SessionId: sid, Accepted: true}}})
	}
	finish()
	for _, proxy := range []bool{false, true} {
		h.mu.Lock()
		h.byDevice[bID].relayRequired = proxy
		h.mu.Unlock()
		retry(!proxy)
		ra, rb := readServerMsg(t, a).GetSessionReady(), readServerMsg(t, b).GetSessionReady()
		g := ra.GetRelayGrant()
		if g.GetState() != granted || g.GetSequence() != 1 || g.GetSessionId() != sid || g.GetGrantId() == u.GrantId || !proto.Equal(g, rb.GetRelayGrant()) || len(g.GetIceServers()) != 1 || !proto.Equal(ra.IceServers[0], g.IceServers[0]) || ra.CanRequestRelay {
			t.Fatal("initial embedded grant invalid")
		}
		request(a, 2, pb.RelayAction_RELAY_ACTION_RENEW, g.GrantId)
		expect(a, granted)
		expect(b, granted)
		if !proxy {
			finish()
		}
	}
	snapshot(1_000_000_000_000)
	h.reviewGrants(ctx)
	expect(a, stop)
	expect(b, stop)
	h.drainRevocations(ctx)
	request(a, 5, acquire, "")
	expect(a, denied)
	admin("grant", owner)
	request(a, 6, acquire, "")
	expect(a, granted)
	expect(b, granted)
	snapshot(1_150_000_000_000)
	h.reviewGrants(ctx)
	expect(a, stop)
	expect(b, stop)
	h.drainRevocations(ctx)
	request(a, 7, acquire, "")
	expect(a, denied)
	if issuer.revoked.Load() != 5 || issuer.issued.Load() != 5 {
		t.Fatal("revocation or issuance count")
	}
	sendClientMsg(t, a, &pb.ClientMessage{Payload: &pb.ClientMessage_Sdp{Sdp: &pb.SessionDescription{SessionId: sid, Sdp: "direct retry"}}})
	if readServerMsg(t, b).GetSdp().GetSdp() != "direct retry" {
		t.Fatal("lost direct session on STOP")
	}
	finish()
	retry(true)
	for _, peer := range []*websocket.Conn{a, b} {
		if readServerMsg(t, peer).GetSessionEnded().GetReason() != pb.EndReason_END_REASON_RELAY_DENIED {
			t.Fatal("denied grant did not close pending retry")
		}
	}
}
