package turnsrv

import (
	"errors"
	"net"
	"net/netip"
	"strconv"
	"time"
)

// NewIssuer generates the same session-bound credentials without binding a relay.
// The external relay must use the same secret and an active-session checker.
func NewIssuer(address string, secret []byte) (*Server, error) {
	host, port, err := net.SplitHostPort(address)
	if err != nil {
		return nil, errors.New("TURN external address must be IPv4:port")
	}
	ip, err := netip.ParseAddr(host)
	p, perr := strconv.ParseUint(port, 10, 16)
	if err != nil || !ip.Is4() || perr != nil || p == 0 || len(secret) < 16 {
		return nil, errors.New("invalid TURN external address or secret")
	}
	return &Server{publicIP: ip.String(), port: int(p), secret: append([]byte(nil), secret...), now: time.Now}, nil
}
