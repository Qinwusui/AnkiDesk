package turnsrv

import (
	"net"
	"sync"
	"time"

	"github.com/pion/stun/v4"
	"github.com/pion/turn/v5"
)

const admissionWorkers = 8
const maxGrantQueueAge = 100 * time.Millisecond

type admittedPacket struct {
	data     []byte
	addr     net.Addr
	username string
	method   stun.Method
	granted  bool
	expires  time.Time
}

// admissionConn isolates slow remote admission from Pion's single UDP reader.
// Pion v5.1.3 synchronously handles each ReadFrom packet before its next read.
// Therefore only the grant for that exact current datagram is visible to its
// AuthHandler. This is not a reusable username/session authorization cache.
type admissionConn struct {
	net.PacketConn
	fast      chan admittedPacket
	ready     chan admittedPacket
	checks    chan admittedPacket
	done      chan struct{}
	stop      sync.Once
	closeOnce sync.Once
	closeErr  error
	wg        sync.WaitGroup
	currentMu sync.Mutex
	current   admittedPacket
	readMu    sync.Mutex
	fastBurst int
	validate  func([]byte) (string, stun.Method, bool)
	active    func(string) bool
}

func newAdmissionConn(conn net.PacketConn, validate func([]byte) (string, stun.Method, bool), active func(string) bool) *admissionConn {
	c := &admissionConn{PacketConn: conn, fast: make(chan admittedPacket, 128), ready: make(chan admittedPacket, 32), checks: make(chan admittedPacket, 32), done: make(chan struct{}), validate: validate, active: active}
	c.wg.Add(1 + admissionWorkers)
	go c.receive()
	for range admissionWorkers {
		go c.check()
	}
	return c
}

func (c *admissionConn) receive() {
	defer c.wg.Done()
	// Match the pinned Pion default InboundMTU, dropping oversize datagrams just
	// as its reader does. No unbounded datagram allocations or goroutine spawning.
	buf := make([]byte, 1600)
	for {
		n, addr, err := c.PacketConn.ReadFrom(buf)
		if err != nil {
			c.stop.Do(func() { close(c.done) })
			return
		}
		if n >= len(buf) {
			continue
		}
		packet := admittedPacket{data: append([]byte(nil), buf[:n]...), addr: addr}
		user, method, valid := c.validate(packet.data)
		if valid {
			packet.username = user
			packet.method = method
			select {
			case c.checks <- packet:
			default:
			} // Admission overload fails closed.
		} else {
			// Binding/channel data/challenges/invalid integrity never do HTTP I/O.
			select {
			case c.fast <- packet:
			default:
			}
		}
	}
}

func (c *admissionConn) check() {
	defer c.wg.Done()
	for {
		select {
		case <-c.done:
			return
		case packet := <-c.checks:
			select {
			case <-c.done:
				return
			default:
			}
			// Username was already verified locally, including expiry and HMAC.
			_, sessionID, _ := splitUsername(packet.username)
			packet.granted = c.active != nil && c.active(sessionID)
			packet.expires = time.Now().Add(maxGrantQueueAge)
			select {
			case <-c.done:
				return
			case c.ready <- packet:
			default:
			}
		}
	}
}

func (c *admissionConn) ReadFrom(buf []byte) (int, net.Addr, error) {
	c.readMu.Lock()
	defer c.readMu.Unlock()
	c.currentMu.Lock()
	c.current = admittedPacket{}
	c.currentMu.Unlock()
	select {
	case <-c.done:
		return 0, nil, net.ErrClosed
	default:
	}
	var packet admittedPacket
	if c.fastBurst >= 8 {
		select {
		case packet = <-c.ready:
			c.fastBurst = 0
		default:
		}
	}
	// Prefer fast traffic when an admission RPC is slow or many checks are queued.
	if packet.data == nil {
		select {
		case packet = <-c.fast:
		default:
			select {
			case <-c.done:
				return 0, nil, net.ErrClosed
			case packet = <-c.fast:
			case packet = <-c.ready:
			}
		}
	}
	if packet.username == "" {
		c.fastBurst++
	} else {
		c.fastBurst = 0
	}
	if packet.granted && time.Now().After(packet.expires) {
		packet.granted = false
	}
	c.currentMu.Lock()
	c.current = packet
	c.currentMu.Unlock()
	return copy(buf, packet.data), packet.addr, nil
}

func (c *admissionConn) admitCurrent(ra *turn.RequestAttributes) bool {
	c.currentMu.Lock()
	defer c.currentMu.Unlock()
	packet := c.current
	c.current.granted = false // Consume once, even if attributes do not match.
	return packet.granted && time.Now().Before(packet.expires) && ra != nil && ra.SrcAddr != nil && packet.addr.String() == ra.SrcAddr.String() && packet.username == ra.Username && packet.method == ra.Method && ra.Realm == turnRealm
}

func (c *admissionConn) Close() error {
	c.closeOnce.Do(func() {
		c.stop.Do(func() { close(c.done) })
		c.closeErr = c.PacketConn.Close()
		c.wg.Wait() // RemoteSessionCheck is bounded to one second.
	})
	return c.closeErr
}
