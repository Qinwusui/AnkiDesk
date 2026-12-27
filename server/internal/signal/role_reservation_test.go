package signal

import (
	"context"
	"sync"
	"testing"

	pb "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
	"github.com/google/uuid"
	"google.golang.org/protobuf/proto"
)

// A second incoming connection must never get a live lease merely because
// both controllers got as far as signaling. A future takeover must make a
// separate, explicitly confirmed transition rather than using this code path.
func TestRemoteHostHasOneReservationAcrossControllers(t *testing.T) {
	user := uuid.NewString()
	devices := newStubDevices()
	hub := NewHub(Config{Devices: devices})
	client := func(name string) *clientConn {
		id := devices.add(user, name)
		c := &clientConn{deviceID: id, userID: user, out: make(chan []byte, 20)}
		hub.byDevice[id] = c
		return c
	}
	a, b, host, other := client("A"), client("B"), client("host"), client("other")
	request := func(c, to *clientConn, id string) {
		hub.handleConnectRequest(t.Context(), c, &pb.ConnectRequest{SessionId: id, TargetDeviceId: to.deviceID})
	}
	take := func(c *clientConn) *pb.ServerMessage {
		t.Helper()
		var msg pb.ServerMessage
		select {
		case raw := <-c.out:
			if err := proto.Unmarshal(raw, &msg); err != nil {
				t.Fatal(err)
			}
		default:
			t.Fatal("missing expected event")
		}
		return &msg
	}
	t.Cleanup(func() {
		for _, c := range []*clientConn{a, b, host, other} {
			hub.endDeviceSessions(context.Background(), c.deviceID, pb.EndReason_END_REASON_PEER_CLOSED)
		}
	})
	idA, idB := uuid.NewString(), uuid.NewString()
	var wg sync.WaitGroup
	gate := make(chan struct{})
	for c, id := range map[*clientConn]string{a: idA, b: idB} {
		wg.Go(func() { <-gate; request(c, host, id) })
	}
	close(gate)
	wg.Wait()
	if len(host.out) != 1 {
		t.Fatalf("concurrent requests produced %d invitations, want one", len(host.out))
	}
	winner, loser, id, otherID := a, b, idA, idB
	invitation := take(host).GetIncomingConnect()
	if invitation.GetSessionId() == idB {
		winner, loser, id, otherID = b, a, idB, idA
	}
	if invitation.GetControllerDeviceId() != winner.deviceID || invitation.GetSessionId() != id {
		t.Fatal("unknown controller")
	}
	rejected := func(c *clientConn, sid string) {
		t.Helper()
		end := take(c).GetSessionEnded()
		if end.GetSessionId() != sid || end.GetReason() != pb.EndReason_END_REASON_HOST_BUSY || hub.IsSessionActive(sid) {
			t.Fatalf("conflicting session expected HOST_BUSY, got %v", end)
		}
	}
	rejected(loser, otherID)
	hub.handleConnectResponse(t.Context(), host, &pb.ConnectResponse{SessionId: id, Accepted: true})
	if take(winner).GetSessionReady().GetSessionId() != id || take(host).GetSessionReady().GetSessionId() != id {
		t.Fatal("winner not ready")
	}
	for _, c := range []*clientConn{winner, loser} {
		retry := uuid.NewString()
		request(c, host, retry)
		rejected(c, retry)
	}
	if len(host.out) != 0 || !hub.IsSessionAccepted(id) {
		t.Fatal("retry disrupted the active session")
	}
	parallel := uuid.NewString()
	request(winner, other, parallel)
	if take(other).GetIncomingConnect().GetSessionId() != parallel {
		t.Fatal("one controller should support multiple targets")
	}
	hub.endSession(t.Context(), id, pb.EndReason_END_REASON_PEER_CLOSED, winner.deviceID)
	if take(host).GetSessionEnded().GetSessionId() != id {
		t.Fatal("session not closed")
	}
	next := uuid.NewString()
	request(loser, host, next)
	if take(host).GetIncomingConnect().GetSessionId() != next {
		t.Fatal("ended lease should release host")
	}
}

func TestFileSlotsArePerPairAndRequireLocalCapability(t *testing.T) {
	a, b, c := &clientConn{deviceID: "a"}, &clientConn{deviceID: "b"}, &clientConn{deviceID: "c"}
	hub := NewHub(Config{})
	hub.liveByID["first"] = &liveSession{controller: "a", host: "b", transferRoute: 1}
	if hub.canReserveLocked(a, c, 2) || hub.canReserveLocked(c, b, 2) {
		t.Fatal("single-slot endpoint overbooked")
	}
	a.parallelFiles = true
	if !hub.canReserveLocked(a, c, 2) || !hub.canReserveLocked(c, a, 3) {
		t.Fatal("distinct peer blocked")
	}
	if hub.canReserveLocked(c, b, 2) {
		t.Fatal("the sender cannot increase its peer's limit")
	}
	b.parallelFiles = true
	if hub.canReserveLocked(a, b, 2) || hub.canReserveLocked(b, a, 3) {
		t.Fatal("same pair reserved twice")
	}
	for _, id := range []string{"d", "e", "f", "g"} {
		hub.liveByID[id] = &liveSession{controller: id, host: "a", transferRoute: 2}
	}
	if hub.canReserveLocked(a, c, 2) || hub.canReserveLocked(c, a, 3) {
		t.Fatal("sixth active file lease allowed")
	}
	if !hub.canReserveLocked(a, b, 0) {
		t.Fatal("file leases must not occupy a desktop role")
	}
	hub.liveByID["view"] = &liveSession{controller: "a", host: "b"}
	if hub.canReserveLocked(b, c, 0) || hub.canReserveLocked(c, b, 0) {
		t.Fatal("file capability changed desktop admission")
	}
}
