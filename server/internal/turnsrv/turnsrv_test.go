package turnsrv

import (
	"fmt"
	"net"
	"sync/atomic"
	"testing"
	"time"

	"github.com/pion/turn/v5"
)

func TestTURNAllocateEchoAndSessionGuard(t *testing.T) {
	var active atomic.Bool
	active.Store(true)
	sessionID := "01930000-0000-7000-8000-000000000001"

	srv, err := Start(Config{
		ListenAddr:      "127.0.0.1:0",
		PublicIP:        "127.0.0.1",
		Secret:          []byte("test-only-token-not-a-real-secret-0000"),
		IsSessionActive: func(id string) bool { return id == sessionID && active.Load() },
	})
	if err != nil {
		t.Fatalf("Start: %v", err)
	}
	defer func() { _ = srv.Close() }()

	ice := srv.IssueCredentials(sessionID, time.Hour)
	clientConn, err := (&net.ListenConfig{}).ListenPacket(t.Context(), "udp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = clientConn.Close() }()

	client, err := turn.NewClient(&turn.ClientConfig{
		TURNServerAddr: fmt.Sprintf("127.0.0.1:%d", srv.Port()),
		Conn:           clientConn,
		Username:       ice.Username,
		Password:       ice.Credential,
		Realm:          turnRealm,
	})
	if err != nil {
		t.Fatalf("NewClient: %v", err)
	}
	defer client.Close()
	if err := client.Listen(); err != nil {
		t.Fatalf("Listen: %v", err)
	}

	relayConn, err := client.Allocate()
	if err != nil {
		t.Fatalf("Allocate while active: %v", err)
	}
	defer func() { _ = relayConn.Close() }()

	peerConn, err := (&net.ListenConfig{}).ListenPacket(t.Context(), "udp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = peerConn.Close() }()

	if _, err := relayConn.WriteTo([]byte("ping-turn"), peerConn.LocalAddr()); err != nil {
		t.Fatalf("relay WriteTo: %v", err)
	}
	buf := make([]byte, 64)
	_ = peerConn.SetReadDeadline(time.Now().Add(3 * time.Second))
	n, _, err := peerConn.ReadFrom(buf)
	if err != nil || string(buf[:n]) != "ping-turn" {
		t.Fatalf("peer ReadFrom = %q err=%v", string(buf[:n]), err)
	}

	// Inactive session credentials must fail subsequent allocations.
	active.Store(false)
	conn2, err := (&net.ListenConfig{}).ListenPacket(t.Context(), "udp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = conn2.Close() }()
	client2, err := turn.NewClient(&turn.ClientConfig{
		TURNServerAddr: fmt.Sprintf("127.0.0.1:%d", srv.Port()),
		Conn:           conn2,
		Username:       ice.Username,
		Password:       ice.Credential,
		Realm:          turnRealm,
	})
	if err != nil {
		t.Fatal(err)
	}
	defer client2.Close()
	_ = client2.Listen()
	if _, err := client2.Allocate(); err == nil {
		t.Fatal("expected Allocate to fail for ended session")
	}
}
