package signal

import (
	"bytes"
	"crypto/sha256"
	"net/http/httptest"
	"strings"
	"testing"

	"github.com/google/uuid"

	"github.com/Qinwusui/AnkiDesk/server/internal/account"
	signalv1 "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
	"github.com/Qinwusui/AnkiDesk/server/internal/ratelimit"
)

func TestCrossAccountConnectCodeFlowAndBusyRules(t *testing.T) {
	userA, userB, userC := uuid.NewString(), uuid.NewString(), uuid.NewString()
	devs := newStubDevices()
	devA := devs.add(userA, "Phone-A")
	devB := devs.add(userB, "Mac-B")
	devC := devs.add(userC, "Win-C")
	codeB := devs.records[devB].ConnectCode
	codeC := devs.records[devC].ConnectCode

	hub := NewHub(Config{
		Accounts: &stubAuth{tokens: map[string]account.User{
			"tokA": {ID: userA, Email: "a@example.com", EmailVerified: true},
			"tokB": {ID: userB, Email: "b@example.com", EmailVerified: true},
			"tokC": {ID: userC, Email: "c@example.com", EmailVerified: true},
		}},
		Devices: devs,
		TURN:    stubTURN{},
		Limiter: ratelimit.NewMemoryLimiter(),
	})
	srv := httptest.NewServer(hub)
	defer srv.Close()
	wsURL := "ws" + strings.TrimPrefix(srv.URL, "http")

	wsA := dialAndHello(t, wsURL, "tokA", devA, devs.privs[devA])
	defer func() { _ = wsA.CloseNow() }()
	wsB := dialAndHello(t, wsURL, "tokB", devB, devs.privs[devB])
	defer func() { _ = wsB.CloseNow() }()
	wsC := dialAndHello(t, wsURL, "tokC", devC, devs.privs[devC])
	defer func() { _ = wsC.CloseNow() }()

	// Cross-account desktop connect by raw UUID must be rejected.
	badSID := uuid.NewString()
	sendClientMsg(t, wsA, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_ConnectRequest{
		ConnectRequest: &signalv1.ConnectRequest{SessionId: badSID, TargetDeviceId: devB, SupportsAccountAuth: true},
	}})
	if end := readServerMsg(t, wsA).GetSessionEnded(); end == nil || end.GetReason() != signalv1.EndReason_END_REASON_NOT_AUTHORIZED {
		t.Fatalf("raw UUID cross-account connect got %+v", end)
	}

	// Unknown connect code must be rejected.
	unkSID := uuid.NewString()
	sendClientMsg(t, wsA, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_ConnectRequest{
		ConnectRequest: &signalv1.ConnectRequest{SessionId: unkSID, TargetConnectCode: "999999999", SupportsAccountAuth: true},
	}})
	if end := readServerMsg(t, wsA).GetSessionEnded(); end == nil || end.GetReason() != signalv1.EndReason_END_REASON_NOT_AUTHORIZED {
		t.Fatalf("unknown connect code got %+v", end)
	}

	// Disabled connect code must return CODE_DISABLED.
	devs.mu.Lock()
	recB := devs.records[devB]
	recB.AllowCodeConnect = false
	devs.records[devB] = recB
	devs.mu.Unlock()
	disSID := uuid.NewString()
	sendClientMsg(t, wsA, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_ConnectRequest{
		ConnectRequest: &signalv1.ConnectRequest{SessionId: disSID, TargetConnectCode: codeB, SupportsAccountAuth: true},
	}})
	if end := readServerMsg(t, wsA).GetSessionEnded(); end == nil || end.GetReason() != signalv1.EndReason_END_REASON_CODE_DISABLED {
		t.Fatalf("disabled connect code got %+v", end)
	}

	// Cross-account file transfer by raw UUID is rejected when no desktop session exists.
	noPairFile := uuid.NewString()
	sendClientMsg(t, wsA, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_TransferRequest{
		TransferRequest: &signalv1.TransferRequest{SessionId: noPairFile, TargetDeviceId: devB, Route: 1},
	}})
	if end := readServerMsg(t, wsA).GetSessionEnded(); end == nil || end.GetReason() != signalv1.EndReason_END_REASON_NOT_AUTHORIZED {
		t.Fatalf("unpaired cross-account file transfer got %+v", end)
	}

	// Re-enable code and connect A -> B using formatted connect code.
	devs.mu.Lock()
	recB.AllowCodeConnect = true
	devs.records[devB] = recB
	devs.mu.Unlock()
	formatted := codeB[:3] + " " + codeB[3:6] + "-" + codeB[6:]
	sid := uuid.NewString()
	sendClientMsg(t, wsA, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_ConnectRequest{
		ConnectRequest: &signalv1.ConnectRequest{SessionId: sid, TargetConnectCode: formatted, SupportsAccountAuth: true},
	}})
	inc := readServerMsg(t, wsB).GetIncomingConnect()
	if inc == nil || inc.GetSessionId() != sid || !inc.GetCrossAccount() || inc.GetControllerDeviceName() != "Phone-A" || inc.GetControllerPlatform() != "windows" {
		t.Fatalf("unexpected cross-account IncomingConnect: %+v", inc)
	}
	sendClientMsg(t, wsB, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_ConnectResponse{
		ConnectResponse: &signalv1.ConnectResponse{SessionId: sid, Accepted: true, AllowAccountAuth: true},
	}})
	readyA := readServerMsg(t, wsA).GetSessionReady()
	readyB := readServerMsg(t, wsB).GetSessionReady()
	if readyA.GetPeerDeviceId() != devB || readyA.GetPeerDeviceName() != "Mac-B" ||
		readyB.GetPeerDeviceId() != devA || readyB.GetPeerDeviceName() != "Phone-A" {
		t.Fatalf("unexpected SessionReady peer metadata: A=%+v B=%+v", readyA, readyB)
	}
	if len(readyA.GetAccountSessionSecret()) != 32 || !bytes.Equal(readyA.GetAccountSessionSecret(), readyB.GetAccountSessionSecret()) {
		t.Fatal("missing shared secret for accepted passwordless cross-account session")
	}
	if !hub.IsSessionAccepted(sid) {
		t.Fatal("accepted cross-account session must be admitted for TURN")
	}

	// Host already controlled: C trying to control B gets HOST_BUSY.
	busySID := uuid.NewString()
	sendClientMsg(t, wsC, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_ConnectRequest{
		ConnectRequest: &signalv1.ConnectRequest{SessionId: busySID, TargetConnectCode: codeB, SupportsAccountAuth: true},
	}})
	if end := readServerMsg(t, wsC).GetSessionEnded(); end == nil || end.GetReason() != signalv1.EndReason_END_REASON_HOST_BUSY {
		t.Fatalf("second controller expected HOST_BUSY, got %+v", end)
	}

	// Legacy request_takeover gets HOST_BUSY.
	takeSID := uuid.NewString()
	sendClientMsg(t, wsC, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_ConnectRequest{
		ConnectRequest: &signalv1.ConnectRequest{SessionId: takeSID, TargetConnectCode: codeB, RequestTakeover: true},
	}})
	if end := readServerMsg(t, wsC).GetSessionEnded(); end == nil || end.GetReason() != signalv1.EndReason_END_REASON_HOST_BUSY {
		t.Fatalf("legacy takeover expected HOST_BUSY, got %+v", end)
	}

	// Strict single-role: A is actively controlling B, so C trying to control A gets HOST_BUSY.
	codeA := devs.records[devA].ConnectCode
	roleSID := uuid.NewString()
	sendClientMsg(t, wsC, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_ConnectRequest{
		ConnectRequest: &signalv1.ConnectRequest{SessionId: roleSID, TargetConnectCode: codeA, SupportsAccountAuth: true},
	}})
	if end := readServerMsg(t, wsC).GetSessionEnded(); end == nil || end.GetReason() != signalv1.EndReason_END_REASON_HOST_BUSY {
		t.Fatalf("connecting to active controller expected HOST_BUSY, got %+v", end)
	}

	// Cross-account file transfer between paired A <-> B succeeds by raw UUID during active session.
	fileSID := uuid.NewString()
	sendClientMsg(t, wsA, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_TransferRequest{
		TransferRequest: &signalv1.TransferRequest{SessionId: fileSID, TargetDeviceId: devB, Route: 1},
	}})
	inv := readServerMsg(t, wsB).GetTransferInvite()
	if inv == nil || inv.GetSessionId() != fileSID || !inv.GetCrossAccount() || inv.GetSenderDeviceName() != "Phone-A" {
		t.Fatalf("unexpected paired cross-account TransferInvite: %+v", inv)
	}
	sendClientMsg(t, wsB, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_ConnectResponse{
		ConnectResponse: &signalv1.ConnectResponse{SessionId: fileSID, Accepted: true, AllowAccountAuth: true},
	}})
	if ready := readServerMsg(t, wsA).GetSessionReady(); ready == nil || ready.GetSessionId() != fileSID || ready.GetTransferRoute() != 1 {
		t.Fatalf("expected file SessionReady for A, got %+v", ready)
	}
	if ready := readServerMsg(t, wsB).GetSessionReady(); ready == nil || ready.GetSessionId() != fileSID || ready.GetTransferRoute() != 1 {
		t.Fatalf("expected file SessionReady for B, got %+v", ready)
	}
	if !hub.IsSessionAccepted(fileSID) {
		t.Fatal("accepted cross-account file transfer must be admitted for TURN")
	}
	sendClientMsg(t, wsA, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_SessionEnd{
		SessionEnd: &signalv1.SessionEnd{SessionId: fileSID},
	}})
	if end := readServerMsg(t, wsB).GetSessionEnded(); end == nil || end.GetSessionId() != fileSID {
		t.Fatalf("expected fileSID ended on B, got %+v", end)
	}

	// Cross-account file transfer directly by connect code also works (A -> C).
	codeFileSID := uuid.NewString()
	sendClientMsg(t, wsA, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_TransferRequest{
		TransferRequest: &signalv1.TransferRequest{SessionId: codeFileSID, TargetConnectCode: codeC, Route: 2},
	}})
	invC := readServerMsg(t, wsC).GetTransferInvite()
	if invC == nil || invC.GetSessionId() != codeFileSID || !invC.GetCrossAccount() {
		t.Fatalf("unexpected connect-code TransferInvite: %+v", invC)
	}
	sendClientMsg(t, wsC, &signalv1.ClientMessage{Payload: &signalv1.ClientMessage_ConnectResponse{
		ConnectResponse: &signalv1.ConnectResponse{SessionId: codeFileSID, Accepted: true, AllowAccountAuth: true},
	}})
	if ready := readServerMsg(t, wsA).GetSessionReady(); ready == nil || ready.GetSessionId() != codeFileSID || ready.GetTransferRoute() != 2 {
		t.Fatalf("expected code-file SessionReady for A, got %+v", ready)
	}
	if ready := readServerMsg(t, wsC).GetSessionReady(); ready == nil || ready.GetSessionId() != codeFileSID || ready.GetTransferRoute() != 2 {
		t.Fatalf("expected code-file SessionReady for C, got %+v", ready)
	}
	if !hub.IsSessionAccepted(codeFileSID) {
		t.Fatal("accepted connect-code file transfer must be admitted for TURN")
	}
}

func TestCrossAccountContinuityReconnect(t *testing.T) {
	ctx := t.Context()
	userA, userB := uuid.NewString(), uuid.NewString()
	d := newStubDevices()
	h := NewHub(Config{Devices: d})
	add := func(user, name string) *clientConn {
		id := d.add(user, name)
		r, _ := d.LookupActiveForUser(ctx, user, id)
		c := &clientConn{deviceID: id, userID: user, deviceName: name, platform: "macos", continuity: true, keyHash: sha256.Sum256(r.PublicKey), out: make(chan []byte, 32)}
		h.byDevice[id] = c
		return c
	}
	a, b := add(userA, "A"), add(userB, "B")
	sid := uuid.NewString()
	h.handleConnectRequest(ctx, a, &signalv1.ConnectRequest{SessionId: sid, TargetConnectCode: d.records[b.deviceID].ConnectCode, SupportsAccountAuth: true})
	readQueued(t, b)
	h.handleConnectResponse(ctx, b, &signalv1.ConnectResponse{SessionId: sid, Accepted: true, AllowAccountAuth: true})
	readQueued(t, a)
	bp := readQueued(t, b).GetSessionReady().GetContinuityProof()
	h.unregisterConn(b)
	if !h.IsSessionAccepted(sid) {
		t.Fatal("cross-account lease lost during grace")
	}
	nextB := &clientConn{deviceID: b.deviceID, userID: userB, continuity: true, keyHash: b.keyHash, out: make(chan []byte, 32)}
	claims := []*signalv1.ContinuityClaim{{SessionId: sid, Proof: bp}}
	h.installConnection(nextB, h.validateClaims(ctx, nextB, claims))
	ack := readQueued(t, nextB).GetHelloAck()
	if len(ack.GetRetainedSessionIds()) != 1 || ack.RetainedSessionIds[0] != sid {
		t.Fatalf("cross-account continuity failed: %+v", ack)
	}
}
