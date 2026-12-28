package signal

import (
	"context"
	"testing"
	"time"

	pb "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
)

type managedTURN struct {
	started, resume chan struct{}
	revoked         chan string
}

func (m managedTURN) Issue(context.Context, string, time.Duration, bool) (*pb.IceServer, error) {
	close(m.started)
	<-m.resume
	return &pb.IceServer{Username: "temporary-user", Credential: "password"}, nil
}
func (m managedTURN) Revoke(_ context.Context, username string) error {
	m.revoked <- username
	return nil
}

func TestManagedTURNRevokeIncludingLateIssue(t *testing.T) {
	for _, late := range []bool{false, true} {
		m := managedTURN{make(chan struct{}), make(chan struct{}), make(chan string, 2)}
		h := NewHub(Config{TURN: m})
		controller := &clientConn{deviceID: "c", out: make(chan []byte, 3)}
		host := &clientConn{deviceID: "h", out: make(chan []byte, 3)}
		h.byDevice["c"], h.byDevice["h"] = controller, host
		s := &liveSession{id: "sid", controller: "c", host: "h"}
		h.liveByID[s.id] = s
		done := make(chan struct{})
		go func() {
			defer close(done)
			h.handleConnectResponse(t.Context(), host, &pb.ConnectResponse{SessionId: s.id, Accepted: true})
		}()
		<-m.started
		if late {
			h.endIfCurrent(s, pb.EndReason_END_REASON_PEER_CLOSED, "c")
		}
		close(m.resume)
		<-done
		if late && len(controller.out) != 0 {
			t.Fatal("delivered late ICE")
		}
		if !late {
			if len(controller.out) != 1 {
				t.Fatal("no grant")
			}
			h.endIfCurrent(s, pb.EndReason_END_REASON_PEER_CLOSED, "c")
		}
		select {
		case name := <-m.revoked:
			if name != "temporary-user" {
				t.Fatal("wrong revocation handle")
			}
		case <-time.After(time.Second):
			t.Fatal("revocation missing")
		}
	}
}

func TestLegacyWindowsCloudflareGrant(t *testing.T) {
	ice := []*pb.IceServer{{Urls: []string{"stun:stun.cloudflare.com:3478", "turn:turn.cloudflare.com:3478?transport=udp", "turns:turn.cloudflare.com:443?transport=tcp"}, Username: "test", Credential: "temp"}}
	win := clientConn{platform: "windows"}
	old := win.compatibleICE(ice)[0]
	if len(old.Urls) != 2 || old.Credential != "temp" || old.Username != "test" {
		t.Fatal("legacy desktop must keep UDP")
	}
	for _, c := range []*clientConn{{platform: "windows", cloudflareTLS: true}, {platform: "macos"}, {platform: "android"}} {
		if len(c.compatibleICE(ice)[0].Urls) != 3 {
			t.Fatal("other peers lost TLS")
		}
	}
	ice[0].Urls[2] = "turns:example.invalid:8443?transport=tcp"
	if len(win.compatibleICE(ice)[0].Urls) != 3 {
		t.Fatal("old relay lost TLS")
	}
}
