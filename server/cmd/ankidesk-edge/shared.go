package main

import (
	"bufio"
	"context"
	"crypto/tls"
	"encoding/binary"
	"io"
	"net"
	"net/http"
	"sync"
	"time"
)

// Sharing is opt-in. Only the edge has the public certificate. No HTTP request,
// SNI, STUN attribute or environment URL can select the stream destination.
const turnUpstream = "127.0.0.1:5349"

type sharedListener struct {
	net.Listener
	ctx    context.Context
	cancel context.CancelFunc
	web    chan net.Conn
	once   sync.Once
}

func serveShared(srv *http.Server, ln net.Listener, upstream string) error {
	srv.TLSConfig.NextProtos = []string{"h2", "http/1.1"}
	cfg := srv.TLSConfig.Clone()
	cfg.NextProtos = []string{"h2", "http/1.1", "stun.turn"}
	ctx, cancel := context.WithCancel(context.Background())
	l := &sharedListener{Listener: tls.NewListener(ln, cfg), ctx: ctx, cancel: cancel, web: make(chan net.Conn)}
	defer l.Close()
	go l.dispatch(upstream)
	return srv.Serve(l)
}

func (l *sharedListener) Accept() (net.Conn, error) {
	select {
	case c := <-l.web:
		return c, nil
	case <-l.ctx.Done():
		return nil, net.ErrClosed
	}
}

func (l *sharedListener) Close() error {
	var err error
	l.once.Do(func() { l.cancel(); err = l.Listener.Close() })
	return err
}

func (l *sharedListener) dispatch(upstream string) {
	defer l.Close()
	handshakes := make(chan struct{}, 128)
	streams := make(chan struct{}, 96)
	for {
		c, err := l.Listener.Accept()
		if err != nil {
			return
		}
		select {
		case handshakes <- struct{}{}:
			go func() {
				web, turn := classify(c.(*tls.Conn))
				<-handshakes
				if web != nil {
					select {
					case l.web <- web:
						return
					case <-l.ctx.Done():
					}
				} else if turn != nil {
					select {
					case streams <- struct{}{}:
						bridge(l.ctx, turn, upstream)
						<-streams
					default:
					}
				}
				c.Close()
			}()
		default:
			c.Close()
		}
	}
}

type buffered struct {
	*tls.Conn
	r *bufio.Reader
}

func (c buffered) Read(p []byte) (int, error) { return c.r.Read(p) }

// ALPN is optional in native WebRTC and WebSocket clients. Peek, never consume,
// a fragmented first request. A TURN client starts with STUN, not ChannelData.
func classify(c *tls.Conn) (web, turn net.Conn) {
	if c.SetDeadline(time.Now().Add(10*time.Second)) != nil || c.Handshake() != nil {
		return nil, nil
	}
	defer c.SetDeadline(time.Time{})
	proto := c.ConnectionState().NegotiatedProtocol
	if proto == "h2" || proto == "http/1.1" {
		return c, nil
	}
	r := bufio.NewReader(c)
	b, err := r.Peek(1)
	if err != nil {
		return nil, nil
	}
	if b[0] != 0 {
		if proto == "" && b[0] >= 'A' && b[0] <= 'Z' {
			return buffered{c, r}, nil
		}
		return nil, nil
	}
	h, err := r.Peek(20)
	if err != nil || (h[1] != 1 && h[1] != 3) || h[3]&3 != 0 || binary.BigEndian.Uint32(h[4:8]) != 0x2112a442 {
		return nil, nil
	}
	return nil, buffered{c, r}
}

func bridge(ctx context.Context, client net.Conn, upstream string) {
	backend, err := (&net.Dialer{Timeout: 2 * time.Second}).DialContext(ctx, "tcp4", upstream)
	if err != nil {
		return
	}
	defer backend.Close()
	defer client.Close()
	stop := context.AfterFunc(ctx, func() { backend.Close(); client.Close() })
	defer stop()
	go func() { io.Copy(backend, client); backend.Close() }()
	io.Copy(client, backend)
}
