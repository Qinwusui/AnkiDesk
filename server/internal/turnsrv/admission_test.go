package turnsrv

import (
	"context"
	"net"
	"net/http/httptest"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/pion/stun/v4"
	"github.com/pion/turn/v5"
)

type channelCounter struct {
	net.PacketConn
	channels atomic.Int32
}

func (c *channelCounter) WriteTo(b []byte, a net.Addr) (int, error) {
	if len(b) >= 4 && b[0]&0xc0 == 0x40 {
		c.channels.Add(1)
	}
	return c.PacketConn.WriteTo(b, a)
}

func TestPublicAdmissionDoesNotBlockBindingOrChannelData(t *testing.T) {
	const token = "test-only-token-not-a-real-secret-0000"
	const warmID = "01930000-0000-7000-8000-000000000001"
	const slowID = "01930000-0000-7000-8000-000000000002"
	var calls atomic.Int32
	slowStarted := make(chan struct{})
	release := make(chan struct{})
	var releaseOnce, startOnce sync.Once
	defer releaseOnce.Do(func() { close(release) })
	control := httptest.NewServer(SessionHandler(token, func(id string) bool {
		calls.Add(1)
		if id == slowID {
			startOnce.Do(func() { close(slowStarted) })
			<-release
		}
		return id == warmID || id == slowID
	}))
	defer control.Close()
	srv, err := Start(Config{ListenAddr: "127.0.0.1:0", PublicIP: "127.0.0.1", Secret: []byte(token), IsSessionActive: RemoteSessionCheck(control.URL, token), AsyncAdmission: true})
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = srv.Close() }()
	defer releaseOnce.Do(func() { close(release) })
	newClient := func(id, password string) (*turn.Client, *channelCounter) {
		t.Helper()
		sock, err := net.ListenPacket("udp4", "127.0.0.1:0")
		if err != nil {
			t.Fatal(err)
		}
		conn := &channelCounter{PacketConn: sock}
		t.Cleanup(func() { _ = conn.Close() })
		ice := srv.IssueCredentials(id, time.Hour)
		if password == "" {
			password = ice.Credential
		}
		client, err := turn.NewClient(&turn.ClientConfig{Conn: conn, STUNServerAddr: srv.packetConn.LocalAddr().String(), TURNServerAddr: srv.packetConn.LocalAddr().String(), Username: ice.Username, Password: password, Realm: turnRealm, RTO: 100 * time.Millisecond})
		if err != nil {
			t.Fatal(err)
		}
		t.Cleanup(client.Close)
		if err := client.Listen(); err != nil {
			t.Fatal(err)
		}
		return client, conn
	}
	warm, counted := newClient(warmID, "")
	relay, err := warm.Allocate()
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = relay.Close() }()
	peer, err := net.ListenPacket("udp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = peer.Close() }()
	buf := make([]byte, 64)
	// Warm a real permission and channel binding before delaying admission.
	deadline := time.Now().Add(time.Second)
	for counted.channels.Load() == 0 && time.Now().Before(deadline) {
		if _, err = relay.WriteTo([]byte("warm"), peer.LocalAddr()); err != nil {
			t.Fatal(err)
		}
		_ = peer.SetReadDeadline(time.Now().Add(time.Second))
		if _, _, err = peer.ReadFrom(buf); err != nil {
			t.Fatal(err)
		}
		time.Sleep(5 * time.Millisecond)
	}
	if counted.channels.Load() == 0 {
		t.Fatal("channel binding never became ready")
	}
	// Normal Allocate obtains a real server challenge nonce, then signs with the
	// wrong key. This must not issue even one remote control request.
	before := calls.Load()
	bad, _ := newClient(warmID, "invalid-password")
	cancelCtx, cancel := context.WithTimeout(t.Context(), time.Second)
	defer cancel()
	if c, err := bad.AllocateWithContext(cancelCtx); err == nil {
		_ = c.Close()
		t.Fatal("bad integrity allocated")
	}
	if calls.Load() != before {
		t.Fatal("invalid integrity caused remote I/O")
	}
	slow, _ := newClient(slowID, "")
	allocated := make(chan error, 1)
	go func() {
		c, err := slow.Allocate()
		if err == nil {
			_ = c.Close()
		}
		allocated <- err
	}()
	select {
	case <-slowStarted:
	case <-time.After(time.Second):
		t.Fatal("slow valid admission not reached")
	}
	// A valid credential holder awaiting a slow control response must not freeze
	// independent Binding or already-bound client-to-relay ChannelData packets.
	start := time.Now()
	if _, err := warm.SendBindingRequest(); err != nil {
		t.Fatal(err)
	}
	if time.Since(start) > 250*time.Millisecond {
		t.Fatal("Binding blocked behind control")
	}
	beforeChannel := counted.channels.Load()
	if _, err = relay.WriteTo([]byte("during-slow-control"), peer.LocalAddr()); err != nil {
		t.Fatal(err)
	}
	_ = peer.SetReadDeadline(time.Now().Add(250 * time.Millisecond))
	n, _, err := peer.ReadFrom(buf)
	if err != nil || string(buf[:n]) != "during-slow-control" || counted.channels.Load() <= beforeChannel {
		t.Fatal("existing ChannelData blocked", err)
	}
	releaseOnce.Do(func() { close(release) })
	select {
	case err := <-allocated:
		if err != nil {
			t.Fatal(err)
		}
	case <-time.After(2 * time.Second):
		t.Fatal("valid allocation did not finish")
	}
}

func TestPacketGrantsAreOneUseMatchedAndExpire(t *testing.T) {
	a := &net.UDPAddr{IP: net.IPv4(127, 0, 0, 1), Port: 1234}
	c := &admissionConn{fast: make(chan admittedPacket, 128), ready: make(chan admittedPacket, 32), done: make(chan struct{})}
	attrs := &turn.RequestAttributes{Username: "user", Realm: turnRealm, SrcAddr: a, Method: stun.MethodAllocate}
	packet := func() admittedPacket {
		return admittedPacket{data: []byte{1}, addr: a, username: "user", method: stun.MethodAllocate, granted: true, expires: time.Now().Add(time.Second)}
	}
	buf := make([]byte, 32)
	c.ready <- packet()
	_, _, _ = c.ReadFrom(buf)
	if !c.admitCurrent(attrs) || c.admitCurrent(attrs) {
		t.Fatal("grant not exactly once")
	}
	c.ready <- packet()
	_, _, _ = c.ReadFrom(buf)
	wrong := *attrs
	wrong.Method = stun.MethodRefresh
	if c.admitCurrent(&wrong) || c.admitCurrent(attrs) {
		t.Fatal("mismatched packet reused grant")
	}
	c.ready <- packet()
	_, _, _ = c.ReadFrom(buf)
	c.fast <- admittedPacket{data: []byte{2}, addr: a}
	_, _, _ = c.ReadFrom(buf)
	if c.admitCurrent(attrs) {
		t.Fatal("next packet inherited previous grant")
	}
	expired := packet()
	expired.expires = time.Now().Add(-time.Second)
	c.ready <- expired
	_, _, _ = c.ReadFrom(buf)
	if c.admitCurrent(attrs) {
		t.Fatal("expired queued grant admitted")
	}
	for range 12 {
		c.fast <- admittedPacket{data: []byte{2}, addr: a}
	}
	c.ready <- packet()
	seen := false
	for range 9 {
		_, _, _ = c.ReadFrom(buf)
		if buf[0] == 1 {
			seen = true
			break
		}
	}
	if !seen {
		t.Fatal("continuous fast traffic starved admission")
	}
}

func TestAdmissionWorkerBoundsAndClose(t *testing.T) {
	sock, err := net.ListenPacket("udp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	release := make(chan struct{})
	var inFlight, maximum atomic.Int32
	c := newAdmissionConn(sock, func([]byte) (string, stun.Method, bool) { return "1800000000:session", stun.MethodAllocate, true }, func(string) bool {
		n := inFlight.Add(1)
		for {
			old := maximum.Load()
			if n <= old || maximum.CompareAndSwap(old, n) {
				break
			}
		}
		<-release
		inFlight.Add(-1)
		return true
	})
	peer, err := net.Dial("udp4", sock.LocalAddr().String())
	if err != nil {
		t.Fatal(err)
	}
	defer peer.Close()
	for range 200 {
		_, _ = peer.Write([]byte{1})
	}
	deadline := time.Now().Add(time.Second)
	for maximum.Load() < admissionWorkers && time.Now().Before(deadline) {
		time.Sleep(time.Millisecond)
	}
	if maximum.Load() > admissionWorkers || cap(c.checks) != 32 || cap(c.fast) != 128 || cap(c.ready) != 32 {
		t.Fatal("unbounded admission")
	}
	done := make(chan struct{})
	go func() { _ = c.Close(); close(done) }()
	close(release)
	select {
	case <-done:
	case <-time.After(time.Second):
		t.Fatal("worker shutdown blocked")
	}
	if n, _, err := c.ReadFrom(make([]byte, 16)); n != 0 || err == nil {
		t.Fatal("read after close admitted a packet")
	}
}
