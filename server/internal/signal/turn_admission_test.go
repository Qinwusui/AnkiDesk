package signal

import (
	"fmt"
	"net"
	"net/http"
	"net/http/httptest"
	"testing"
	"time"

	"github.com/Qinwusui/AnkiDesk/server/internal/account"
	pb "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
	"github.com/Qinwusui/AnkiDesk/server/internal/turnsrv"
	"github.com/coder/websocket"
	"github.com/google/uuid"
	"github.com/pion/turn/v5"
)

func TestTURNRequiresCurrentHostAcceptanceIncludingReusedUUID(t *testing.T) {
	const token = "test-only-token-not-a-real-secret-0000"
	user := uuid.NewString()
	devices := newStubDevices()
	controller, host := devices.add(user, "controller"), devices.add(user, "host")
	hub := NewHub(Config{Accounts: &stubAuth{tokens: map[string]account.User{"token": {ID: user, EmailVerified: true}}}, Devices: devices})
	api := httptest.NewServer(hub)
	defer api.Close()
	control := httptest.NewServer(turnsrv.SessionHandler(token, hub.IsSessionAccepted))
	defer control.Close()
	relay, err := turnsrv.Start(turnsrv.Config{ListenAddr: "127.0.0.1:0", PublicIP: "127.0.0.1", Secret: []byte(token), IsSessionActive: turnsrv.RemoteSessionCheck(control.URL, token), AsyncAdmission: true})
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = relay.Close() }()
	ctrl := dialAndHello(t, "ws"+api.URL[4:], "token", controller, devices.privs[controller])
	defer func() { _ = ctrl.CloseNow() }()
	guest := dialAndHello(t, "ws"+api.URL[4:], "token", host, devices.privs[host])
	defer func() { _ = guest.CloseNow() }()
	sid := uuid.NewString()
	wait := func(ws *websocket.Conn, matches func(*pb.ServerMessage) bool) {
		t.Helper()
		for i := 0; i < 10; i++ {
			if matches(readServerMsg(t, ws)) {
				return
			}
		}
		t.Fatal("expected signaling event absent")
	}
	status := func(want int) {
		t.Helper()
		req, err := http.NewRequest(http.MethodGet, control.URL+"/session-active?id="+sid, nil)
		if err != nil {
			t.Fatal(err)
		}
		req.Header.Set("Authorization", "Bearer "+token)
		resp, err := http.DefaultClient.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		_ = resp.Body.Close()
		if resp.StatusCode != want {
			t.Fatalf("control status = %d, want %d", resp.StatusCode, want)
		}
	}
	request := func() {
		t.Helper()
		sendClientMsg(t, ctrl, &pb.ClientMessage{Payload: &pb.ClientMessage_ConnectRequest{ConnectRequest: &pb.ConnectRequest{SessionId: sid, TargetDeviceId: host}}})
		wait(guest, func(m *pb.ServerMessage) bool { return m.GetIncomingConnect() != nil })
	}
	request()
	if !hub.IsSessionActive(sid) || hub.IsSessionAccepted(sid) {
		t.Fatal("pending lifecycle/admission conflated")
	}
	status(http.StatusNotFound)
	sendClientMsg(t, guest, &pb.ClientMessage{Payload: &pb.ClientMessage_ConnectResponse{ConnectResponse: &pb.ConnectResponse{SessionId: sid, Accepted: true}}})
	wait(ctrl, func(m *pb.ServerMessage) bool { return m.GetSessionReady() != nil })
	wait(guest, func(m *pb.ServerMessage) bool { return m.GetSessionReady() != nil })
	status(http.StatusNoContent)
	// These credentials remain cryptographically valid across the complete test.
	ice := relay.IssueCredentials(sid, time.Hour)
	if !allocationSucceeds(t, relay.Port(), ice) {
		t.Fatal("accepted session did not allocate")
	}
	sendClientMsg(t, ctrl, &pb.ClientMessage{Payload: &pb.ClientMessage_SessionEnd{SessionEnd: &pb.SessionEnd{SessionId: sid}}})
	wait(guest, func(m *pb.ServerMessage) bool { return m.GetSessionEnded() != nil })
	status(http.StatusNotFound)
	if allocationSucceeds(t, relay.Port(), ice) {
		t.Fatal("ended session allocated")
	}
	request()
	status(http.StatusNotFound)
	if allocationSucceeds(t, relay.Port(), ice) {
		t.Fatal("prior valid credentials admitted a reused pending UUID")
	}
	// Reaccepting the current offer makes it live, but an unavailable control
	// tunnel must still reject a fresh allocation while that offer stays accepted.
	sendClientMsg(t, guest, &pb.ClientMessage{Payload: &pb.ClientMessage_ConnectResponse{ConnectResponse: &pb.ConnectResponse{SessionId: sid, Accepted: true}}})
	wait(guest, func(m *pb.ServerMessage) bool { return m.GetSessionReady() != nil })
	status(http.StatusNoContent)
	control.Close()
	if !hub.IsSessionAccepted(sid) {
		t.Fatal("control outage test lost the actual accepted session")
	}
	if allocationSucceeds(t, relay.Port(), ice) {
		t.Fatal("control outage admitted allocation")
	}
}

func allocationSucceeds(t *testing.T, port int, ice *pb.IceServer) bool {
	t.Helper()
	socket, err := net.ListenPacket("udp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = socket.Close() }()
	client, err := turn.NewClient(&turn.ClientConfig{TURNServerAddr: fmt.Sprintf("127.0.0.1:%d", port), Conn: socket,
		Username: ice.Username, Password: ice.Credential, Realm: "ankidesk", RTO: 100 * time.Millisecond})
	if err != nil {
		t.Fatal(err)
	}
	defer client.Close()
	if err := client.Listen(); err != nil {
		t.Fatal(err)
	}
	conn, err := client.Allocate()
	if err != nil {
		return false
	}
	_ = conn.Close()
	return true
}
