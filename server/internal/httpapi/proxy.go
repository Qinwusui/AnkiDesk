package httpapi

import (
	"net"
	"net/http"
	"net/netip"
	"strconv"
)

// trustedProxy accepts one overwritten X-Real-IP value only from explicitly
// configured proxy peers. Forwarded chains supplied by clients are never used.
func trustedProxy(prefixes []netip.Prefix) func(http.Handler) http.Handler {
	return func(next http.Handler) http.Handler {
		return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			peer, err := netip.ParseAddrPort(r.RemoteAddr)
			if err == nil {
				for _, prefix := range prefixes {
					if prefix.Contains(peer.Addr().Unmap()) {
						if ip, err := netip.ParseAddr(r.Header.Get("X-Real-IP")); err == nil && ip.Zone() == "" {
							r.RemoteAddr = net.JoinHostPort(ip.Unmap().String(), strconv.Itoa(int(peer.Port())))
						}
						break
					}
				}
			}
			next.ServeHTTP(w, r)
		})
	}
}
