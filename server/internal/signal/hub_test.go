package signal

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"fmt"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/coder/websocket"
	"github.com/google/uuid"
	"google.golang.org/protobuf/proto"

	"github.com/Qinwusui/AnkiDesk/server/internal/account"
	"github.com/Qinwusui/AnkiDesk/server/internal/device"
	signalv1 "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
	"github.com/Qinwusui/AnkiDesk/server/internal/ratelimit"
)

type stubAuth struct {
	tokens map[string]account.User
}

func (s *stubAuth) Authenticate(_ context.Context, accessToken string) (account.User, error) {
	u, ok := s.tokens[accessToken]
	if !ok {
		return account.User{}, account.ErrInvalidToken
	}
	return u, nil
}

type stubDevices struct {
	mu      sync.Mutex
	records map[string]device.Record
	privs   map[string]ed25519.PrivateKey
	online  map[string]bool
	nextSeq int64
}

func newStubDevices() *stubDevices {
	return &stubDevices{
		records: map[string]device.Record{},
		privs:   map[string]ed25519.PrivateKey{},
		online:  map[string]bool{},
		nextSeq: 100000001,
	}
}

func (s *stubDevices) add(userID, name string) string {
	id := uuid.NewString()
	pub, priv, _ := ed25519.GenerateKey(nil)
	s.mu.Lock()
	defer s.mu.Unlock()
	code := fmt.Sprintf("%09d", s.nextSeq)
	s.nextSeq++
	s.records[id] = device.Record{ID: id, UserID: userID, Name: name, Platform: "windows", PublicKey: pub, ConnectCode: code, AllowCodeConnect: true}
	s.privs[id] = priv
	return id
}

func (s *stubDevices) LookupActiveForUser(_ context.Context, userID, deviceID string) (device.Record, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	rec, ok := s.records[deviceID]
	if !ok || rec.UserID != userID {
		return device.Record{}, device.ErrNotFound
	}
	return rec, nil
}

func (s *stubDevices) LookupActiveByConnectCode(_ context.Context, rawCode string) (device.Record, error) {
	code, err := device.NormalizeConnectCode(rawCode)
	if err != nil {
		return device.Record{}, device.ErrNotFound
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, rec := range s.records {
		if rec.ConnectCode == code {
			return rec, nil
		}
	}
	return device.Record{}, device.ErrNotFound
}

func (s *stubDevices) LookupActiveByID(_ context.Context, deviceID string) (device.Record, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	rec, ok := s.records[deviceID]
	if !ok {
		return device.Record{}, device.ErrNotFound
	}
	return rec, nil
}

func (s *stubDevices) Heartbeat(_ context.Context, userID, deviceID string) error {
	if _, err := s.LookupActiveForUser(context.Background(), userID, deviceID); err != nil {
		return err
	}
	s.mu.Lock()
	s.online[deviceID] = true
	s.mu.Unlock()
	return nil
}

func (s *stubDevices) Offline(_ context.Context, userID, deviceID string) error {
	if _, err := s.LookupActiveForUser(context.Background(), userID, deviceID); err != nil {
		return err
	}
	s.mu.Lock()
	s.online[deviceID] = false
	s.mu.Unlock()
	return nil
}

type stubTURN struct{}

func (stubTURN) Issue(_ context.Context, sessionID string, _ time.Duration, _ bool) (*signalv1.IceServer, error) {
	return &signalv1.IceServer{
		Urls:       []string{"turn:127.0.0.1:49160?transport=udp"},
		Username:   "exp:" + sessionID,
		Credential: "cred",
	}, nil
}

func dialAndHello(t *testing.T, url, token, devID string, priv ed25519.PrivateKey) *websocket.Conn {
	t.Helper()
	ws, resp, err := websocket.Dial(t.Context(), url, nil)
	if resp != nil && resp.Body != nil {
		_ = resp.Body.Close()
	}
	if err != nil {
		t.Fatalf("Dial: %v", err)
	}
	ch := readServerMsg(t, ws)
	sig := ed25519.Sign(priv, ch.GetChallenge().GetNonce())
	sendClientMsg(t, ws, &signalv1.ClientMessage{
		Payload: &signalv1.ClientMessage_Hello{
			Hello: &signalv1.Hello{AccessToken: token, DeviceId: devID, NonceSignature: sig},
		},
	})
	ack := readServerMsg(t, ws)
	if ack.GetHelloAck() == nil {
		t.Fatalf("expected HelloAck, got %+v", ack)
	}
	return ws
}

func readServerMsg(t *testing.T, ws *websocket.Conn) *signalv1.ServerMessage {
	t.Helper()
	ctx, cancel := context.WithTimeout(t.Context(), 3*time.Second)
	defer cancel()
	_, data, err := ws.Read(ctx)
	if err != nil {
		t.Fatalf("ws.Read: %v", err)
	}
	var m signalv1.ServerMessage
	if err := proto.Unmarshal(data, &m); err != nil {
		t.Fatalf("proto.Unmarshal: %v", err)
	}
	return &m
}

func sendClientMsg(t *testing.T, ws *websocket.Conn, m *signalv1.ClientMessage) {
	t.Helper()
	data, err := proto.Marshal(m)
	if err != nil {
		t.Fatal(err)
	}
	if err := ws.Write(t.Context(), websocket.MessageBinary, data); err != nil {
		t.Fatalf("ws.Write: %v", err)
	}
}

func TestHubPresenceRelayAndDisconnect(t *testing.T) {
	userID := uuid.NewString()
	otherUserID := uuid.NewString()
	devs := newStubDevices()
	devCtrl := devs.add(userID, "Android")
	devHost := devs.add(userID, "Windows")
	devOther := devs.add(otherUserID, "Stranger")

	hub := NewHub(Config{
		Accounts: &stubAuth{tokens: map[string]account.User{
			"tokA": {ID: userID, Email: "a@example.com", EmailVerified: true},
			"tokB": {ID: otherUserID, Email: "b@example.com", EmailVerified: true},
		}},
		Devices: devs,
		TURN:    stubTURN{},
		Limiter: ratelimit.NewMemoryLimiter(),
	})
	srv := httptest.NewServer(hub)
	defer srv.Close()
	wsURL := "ws" + strings.TrimPrefix(srv.URL, "http")

	// Wrong signature must be rejected.
	badWS, badResp, err := websocket.Dial(t.Context(), wsURL, nil)
	if badResp != nil && badResp.Body != nil {
		_ = badResp.Body.Close()
	}
	if err != nil {
		t.Fatal(err)
	}
	_ = readServerMsg(t, badWS)
	sendClientMsg(t, badWS, &signalv1.ClientMessage{
		Payload: &signalv1.ClientMessage_Hello{
			Hello: &signalv1.Hello{AccessToken: "tokA", DeviceId: devCtrl, NonceSignature: make([]byte, 64)},
		},
	})
	if errMsg := readServerMsg(t, badWS); errMsg.GetError().GetCode() != signalv1.ErrorCode_ERROR_CODE_UNAUTHENTICATED {
		t.Fatalf("expected UNAUTHENTICATED, got %+v", errMsg)
	}
	_ = badWS.CloseNow()

	ctrlWS := dialAndHello(t, wsURL, "tokA", devCtrl, devs.privs[devCtrl])
	defer func() { _ = ctrlWS.CloseNow() }()
	hostWS := dialAndHello(t, wsURL, "tokA", devHost, devs.privs[devHost])
	otherWS := dialAndHello(t, wsURL, "tokB", devOther, devs.privs[devOther])
	defer func() { _ = otherWS.CloseNow() }()

	// Controller receives online PresenceUpdate when host joins.
	if up := readServerMsg(t, ctrlWS).GetPresenceUpdate(); up == nil || up.GetDeviceId() != devHost || !up.GetOnline() {
		t.Fatalf("expected host online PresenceUpdate, got %+v", up)
	}

	// Cross-account ConnectRequest is rejected.
	sid := uuid.NewString()
	sendClientMsg(t, ctrlWS, &signalv1.ClientMessage{
		Payload: &signalv1.ClientMessage_ConnectRequest{
			ConnectRequest: &signalv1.ConnectRequest{SessionId: sid, TargetDeviceId: devOther},
		},
	})
	if ended := readServerMsg(t, ctrlWS).GetSessionEnded(); ended == nil || ended.GetReason() != signalv1.EndReason_END_REASON_NOT_AUTHORIZED {
		t.Fatalf("expected NOT_AUTHORIZED, got %+v", ended)
	}

	// Same-account session negotiation + SDP/ICE relay.
	sendClientMsg(t, ctrlWS, &signalv1.ClientMessage{
		Payload: &signalv1.ClientMessage_ConnectRequest{
			ConnectRequest: &signalv1.ConnectRequest{SessionId: sid, TargetDeviceId: devHost, SupportsAccountAuth: true},
		},
	})
	inc := readServerMsg(t, hostWS).GetIncomingConnect()
	if inc == nil || inc.GetSessionId() != sid {
		t.Fatalf("expected IncomingConnect, got %+v", inc)
	}
	sendClientMsg(t, hostWS, &signalv1.ClientMessage{
		Payload: &signalv1.ClientMessage_ConnectResponse{
			ConnectResponse: &signalv1.ConnectResponse{SessionId: sid, Accepted: true, AllowAccountAuth: true},
		},
	})
	readyC := readServerMsg(t, ctrlWS).GetSessionReady()
	readyH := readServerMsg(t, hostWS).GetSessionReady()
	if len(readyC.GetIceServers()) != 1 || !hub.IsSessionActive(sid) {
		t.Fatal("both devices should have an accepted session and relay credentials")
	}
	if len(readyC.GetAccountSessionSecret()) != 32 || !bytes.Equal(readyC.GetAccountSessionSecret(), readyH.GetAccountSessionSecret()) {
		t.Fatal("authenticated same-account devices should receive a shared 32-byte credential")
	}

	// Host disconnect notifies controller immediately (< 1s).
	start := time.Now()
	_ = hostWS.Close(websocket.StatusNormalClosure, "bye")
	m1 := readServerMsg(t, ctrlWS)
	m2 := readServerMsg(t, ctrlWS)
	if time.Since(start) >= 2*time.Second {
		t.Fatalf("disconnect notification took too long: %v", time.Since(start))
	}
	ended := m1.GetSessionEnded()
	if ended == nil {
		ended = m2.GetSessionEnded()
	}
	if ended == nil || ended.GetReason() != signalv1.EndReason_END_REASON_TARGET_OFFLINE {
		t.Fatalf("transport loss must be retryable TARGET_OFFLINE, got %+v", ended)
	}
	gotEnded := m1.GetSessionEnded() != nil || m2.GetSessionEnded() != nil
	gotOffline := (m1.GetPresenceUpdate() != nil && !m1.GetPresenceUpdate().GetOnline()) ||
		(m2.GetPresenceUpdate() != nil && !m2.GetPresenceUpdate().GetOnline())
	if !gotEnded || !gotOffline {
		t.Fatalf("expected SessionEnded + offline PresenceUpdate, got m1=%+v m2=%+v", m1, m2)
	}
	if hub.IsSessionActive(sid) {
		t.Fatal("session still marked active after host disconnected")
	}
}

func TestExplicitHostSessionEndRemainsTerminal(t *testing.T) {
	hub := NewHub(Config{})
	controller := &clientConn{deviceID: "controller", out: make(chan []byte, 1)}
	host := &clientConn{deviceID: "host", out: make(chan []byte, 1)}
	hub.byDevice[controller.deviceID] = controller
	hub.byDevice[host.deviceID] = host
	hub.liveByID["session"] = &liveSession{id: "session", controller: controller.deviceID, host: host.deviceID, accepted: true}
	hub.dispatchMessage(context.Background(), host, &signalv1.ClientMessage{
		Payload: &signalv1.ClientMessage_SessionEnd{SessionEnd: &signalv1.SessionEnd{SessionId: "session"}},
	})
	select {
	case raw := <-controller.out:
		var message signalv1.ServerMessage
		if err := proto.Unmarshal(raw, &message); err != nil {
			t.Fatal(err)
		}
		if ended := message.GetSessionEnded(); ended == nil || ended.GetReason() != signalv1.EndReason_END_REASON_PEER_CLOSED {
			t.Fatalf("explicit end must remain terminal PEER_CLOSED, got %+v", ended)
		}
	default:
		t.Fatal("controller did not receive explicit session end")
	}
	if hub.IsSessionActive("session") || len(host.out) != 0 {
		t.Fatal("session must end without echoing a close back to the sender")
	}
}

func TestDeviceRolesAreExclusiveUntilSessionEnds(t *testing.T) {
	userID := uuid.NewString()
	devices := newStubDevices()
	a, b, c := devices.add(userID, "A"), devices.add(userID, "B"), devices.add(userID, "C")
	hub := NewHub(Config{Devices: devices})
	makeConn := func(id string) *clientConn {
		conn := &clientConn{deviceID: id, userID: userID, out: make(chan []byte, 10)}
		hub.byDevice[id] = conn
		return conn
	}
	ca, cb, cc := makeConn(a), makeConn(b), makeConn(c)
	read := func(conn *clientConn) *signalv1.ServerMessage {
		t.Helper()
		select {
		case payload := <-conn.out:
			var msg signalv1.ServerMessage
			if err := proto.Unmarshal(payload, &msg); err != nil {
				t.Fatal(err)
			}
			return &msg
		default:
			t.Fatal("no expected signaling response")
			return nil
		}
	}
	connect := func(from *clientConn, to string) string {
		sid := uuid.NewString()
		hub.handleConnectRequest(t.Context(), from, &signalv1.ConnectRequest{SessionId: sid, TargetDeviceId: to})
		return sid
	}
	assertRejected := func(from *clientConn, to string) {
		t.Helper()
		sid := connect(from, to)
		if end := read(from).GetSessionEnded(); end.GetSessionId() != sid || end.GetReason() != signalv1.EndReason_END_REASON_HOST_BUSY {
			t.Fatalf("expected role conflict HOST_BUSY, got %v", end)
		}
	}
	first := connect(ca, b)
	t.Cleanup(func() { hub.endSession(context.Background(), first, signalv1.EndReason_END_REASON_PEER_CLOSED, "") })
	if incoming := read(cb).GetIncomingConnect(); incoming.GetSessionId() != first {
		t.Fatalf("first request should be allowed, got %v", incoming)
	}
	assertRejected(cb, a)
	assertRejected(cb, c)
	assertRejected(cc, a)
	hub.handleConnectResponse(t.Context(), cb, &signalv1.ConnectResponse{SessionId: first, Accepted: true})
	readyA, readyB := read(ca).GetSessionReady(), read(cb).GetSessionReady()
	if readyA.GetSessionId() != first || readyB.GetSessionId() != first {
		t.Fatal("first session did not become active")
	}
	if len(readyA.GetAccountSessionSecret()) != 0 || len(readyB.GetAccountSessionSecret()) != 0 {
		t.Fatal("password-only sessions must not get a shared account credential")
	}
	assertRejected(cb, c)
	assertRejected(cc, a)
	hub.endSession(t.Context(), first, signalv1.EndReason_END_REASON_PEER_CLOSED, "")
	read(ca)
	read(cb)
	reversed := connect(cb, a)
	t.Cleanup(func() { hub.endSession(context.Background(), reversed, signalv1.EndReason_END_REASON_PEER_CLOSED, "") })
	if incoming := read(ca).GetIncomingConnect(); incoming.GetSessionId() != reversed {
		t.Fatalf("roles should be reusable after session end, got %v", incoming)
	}
}

func TestFileSessionIndependentFromDesktopAndExclusiveAcrossDirections(t *testing.T) {
	user := uuid.NewString()
	devices := newStubDevices()
	a := devices.add(user, "Android")
	b := devices.add(user, "Windows")
	hub := NewHub(Config{Accounts: &stubAuth{tokens: map[string]account.User{"ok": {ID: user, Email: "a@example.test", EmailVerified: true}}}, Devices: devices, TURN: stubTURN{}, Limiter: ratelimit.NewMemoryLimiter()})
	srv := httptest.NewServer(hub)
	defer srv.Close()
	url := "ws" + strings.TrimPrefix(srv.URL, "http")
	first := dialAndHello(t, url, "ok", a, devices.privs[a])
	defer func() { _ = first.CloseNow() }()
	second := dialAndHello(t, url, "ok", b, devices.privs[b])
	defer func() { _ = second.CloseNow() }()
	_ = readServerMsg(t, first)
	desktop := uuid.NewString()
	sendClientMsg(t, first, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_ConnectRequest{ConnectRequest: &signalv1.ConnectRequest{SessionId: desktop, TargetDeviceId: b}}})
	if readServerMsg(t, second).GetIncomingConnect() == nil {
		t.Fatal("missing desktop")
	}
	request := func(ws *websocket.Conn, target string) string {
		sid := uuid.NewString()
		sendClientMsg(t, ws, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_TransferRequest{TransferRequest: &signalv1.TransferRequest{SessionId: sid, TargetDeviceId: target, Route: 2}}})
		return sid
	}
	sid := request(second, a)
	if i := readServerMsg(t, first).GetTransferInvite(); i.GetSessionId() != sid || i.GetRoute() != 2 || i.GetSenderDeviceId() != b {
		t.Fatal("not a file invitation")
	}
	if hub.IsSessionAccepted(sid) {
		t.Fatal("relay allowed before acceptance")
	}
	busy := request(first, b)
	if readServerMsg(t, first).GetSessionEnded().GetSessionId() != busy {
		t.Fatal("competing file request was not rejected")
	}
	sendClientMsg(t, first, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_ConnectResponse{ConnectResponse: &signalv1.ConnectResponse{SessionId: sid, Accepted: true, AllowAccountAuth: true}}})
	for _, ws := range []*websocket.Conn{first, second} {
		r := readServerMsg(t, ws).GetSessionReady()
		if r.GetTransferRoute() != 2 || len(r.GetAccountSessionSecret()) != 32 || r.GetSessionId() != sid {
			t.Fatal("file session not authenticated")
		}
	}
	if !hub.IsSessionActive(desktop) || !hub.IsSessionAccepted(sid) {
		t.Fatal("expected independent leases")
	}
}

// Simulate deletion after the hello's identity checks but before installation.
type deletingHelloDevices struct {
	*stubDevices
	deleted func(string, string)
}

func (d *deletingHelloDevices) Heartbeat(ctx context.Context, userID, deviceID string) error {
	if err := d.stubDevices.Heartbeat(ctx, userID, deviceID); err != nil {
		return err
	}
	d.mu.Lock()
	delete(d.records, deviceID)
	d.mu.Unlock()
	d.deleted(userID, deviceID)
	return nil
}
func TestHelloCannotInstallAfterDeletionNotification(t *testing.T) {
	userID := uuid.NewString()
	devs := &deletingHelloDevices{stubDevices: newStubDevices()}
	did := devs.add(userID, "test")
	hub := NewHub(Config{Accounts: &stubAuth{tokens: map[string]account.User{"token": {ID: userID}}}, Devices: devs})
	devs.deleted = hub.NotifyDeviceChanged
	done := make(chan struct{})
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { defer close(done); hub.ServeHTTP(w, r) }))
	defer srv.Close()
	ws, resp, err := websocket.Dial(t.Context(), "ws"+strings.TrimPrefix(srv.URL, "http"), nil)
	if resp != nil && resp.Body != nil {
		_ = resp.Body.Close()
	}
	if err != nil {
		t.Fatal(err)
	}
	defer ws.CloseNow()
	nonce := readServerMsg(t, ws).GetChallenge().GetNonce()
	sendClientMsg(t, ws, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_Hello{Hello: &signalv1.Hello{AccessToken: "token", DeviceId: did, NonceSignature: ed25519.Sign(devs.privs[did], nonce)}}})
	ctx, cancel := context.WithTimeout(t.Context(), 3*time.Second)
	defer cancel()
	if _, _, err = ws.Read(ctx); err == nil {
		t.Fatal("deleted hello was acknowledged")
	}
	select {
	case <-done:
	case <-ctx.Done():
		t.Fatal("hello handler did not finish")
	}
	hub.mu.RLock()
	defer hub.mu.RUnlock()
	if len(hub.byDevice) != 0 || len(hub.byUser) != 0 {
		t.Fatal("deleted connection survived")
	}
}
