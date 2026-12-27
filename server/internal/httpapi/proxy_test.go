package httpapi

import (
	"net/http"
	"net/http/httptest"
	"net/netip"
	"testing"
)

func TestProxyTrustAndSpoofing(t *testing.T) {
	for _, tc := range []struct {
		peer, header, want string
		trust              bool
	}{
		{"127.0.0.1:1234", "203.0.113.10", "203.0.113.10:1234", true},
		{"192.0.2.10:1234", "203.0.113.10", "192.0.2.10:1234", true},
		{"127.0.0.1:1234", "203.0.113.10", "127.0.0.1:1234", false},
		{"127.0.0.1:1234", "203.0.113.10, 203.0.113.41", "127.0.0.1:1234", true},
		{"127.0.0.1:1234", "::ffff:203.0.113.10", "203.0.113.10:1234", true},
	} {
		var prefixes []netip.Prefix
		if tc.trust {
			prefixes = []netip.Prefix{netip.MustParsePrefix("127.0.0.1/32")}
		}
		r := httptest.NewRequest("GET", "http://local/", nil)
		r.RemoteAddr = tc.peer
		r.Header.Set("X-Real-IP", tc.header)
		r.Header.Set("X-Forwarded-For", "203.0.113.5")
		trustedProxy(prefixes)(http.HandlerFunc(func(_ http.ResponseWriter, r *http.Request) {
			if r.RemoteAddr != tc.want {
				t.Errorf("%+v got %s", tc, r.RemoteAddr)
			}
		})).ServeHTTP(httptest.NewRecorder(), r)
	}
}
