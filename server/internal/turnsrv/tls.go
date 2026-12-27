package turnsrv

import (
	"crypto/tls"
	"errors"
	"net"
	"regexp"
	"strconv"
	"time"

	"github.com/pion/turn/v5"
)

// Publish the TLS origin only when it was explicitly provisioned. Never put
// credentials, an arbitrary URL or the private control endpoint in ICE URLs.
func (s *Server) SetTLSOrigin(address string) error {
	if address == "" {
		return nil
	}
	host, port, err := net.SplitHostPort(address)
	n, portErr := strconv.ParseUint(port, 10, 16)
	if err != nil || portErr != nil || n == 0 || len(host) > 253 || !regexp.MustCompile(`^[a-zA-Z0-9.-]+$`).MatchString(host) {
		return errors.New("TURN TLS origin must be hostname:port")
	}
	s.tlsOrigin = address
	return nil
}

// A TLS connection transports TURN requests over TCP but still allocates UDP relay addresses.
// It has its own authentication path: the UDP admission queue only owns datagrams.
func (s *Server) startStream(addr string, cfg *tls.Config, edge bool, gen turn.RelayAddressGenerator) error {
	if !edge && addr == "" && cfg == nil {
		return nil
	}
	if s.isSessionActive == nil {
		return errors.New("TURN streams require session admission")
	}
	var ln net.Listener
	var err error
	switch {
	case edge && addr == "" && cfg == nil:
		// The plaintext leg must never listen on a public interface.
		ln, err = net.Listen("tcp4", "127.0.0.1:5349")
	case !edge && addr != "" && cfg != nil:
		c := cfg.Clone()
		if c.MinVersion < tls.VersionTLS12 {
			c.MinVersion = tls.VersionTLS12
		}
		ln, err = tls.Listen("tcp4", addr, c)
	default:
		return errors.New("select shared edge or standalone TURN TLS with certificates")
	}
	if err != nil {
		return err
	}
	// Bound the duration of silent connections, including incomplete handshakes.
	guard := &Server{secret: s.secret, now: s.now, isSessionActive: s.isSessionActive}
	srv, err := turn.NewServer(turn.ServerConfig{Realm: turnRealm, AuthHandler: guard.authenticate,
		ListenerConfigs: []turn.ListenerConfig{{Listener: idleListener{ln}, RelayAddressGenerator: gen}}})
	if err != nil {
		_ = ln.Close()
		return err
	}
	s.tlsServer = srv
	s.tlsAddress = ln.Addr().String()
	return nil
}

type idleListener struct{ net.Listener }
type idleConn struct{ net.Conn }

func (l idleListener) Accept() (net.Conn, error) {
	c, err := l.Listener.Accept()
	if err != nil {
		return nil, err
	}
	return idleConn{c}, nil
}
func (c idleConn) Read(p []byte) (int, error) {
	if err := c.SetReadDeadline(time.Now().Add(2 * time.Minute)); err != nil {
		return 0, err
	}
	return c.Conn.Read(p)
}
