package signal

import (
	"sync"
	"testing"

	pb "github.com/Qinwusui/AnkiDesk/server/internal/pb/ankidesk/signal/v1"
)

func TestOutboundConcurrentCloseAndBroadcast(t *testing.T) {
	for range 100 {
		c := &clientConn{out: make(chan []byte, 8)}
		var workers sync.WaitGroup
		workers.Add(18)
		for range 16 {
			go func() {
				defer workers.Done()
				for range 20 {
					c.send(&pb.ServerMessage{})
				}
			}()
		}
		go func() { defer workers.Done(); c.kick(pb.KickReason_KICK_REASON_DEVICE_REVOKED) }()
		go func() { defer workers.Done(); c.shutdown() }()
		workers.Wait()
		if c.send(&pb.ServerMessage{}) {
			t.Fatal("closed connection accepted a broadcast")
		}
		for range c.out {
		}
	}
}
