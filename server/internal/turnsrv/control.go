package turnsrv

import (
	"context"
	"crypto/sha256"
	"crypto/subtle"
	"net"
	"net/http"
	"net/url"
	"time"

	"github.com/google/uuid"
)

// SessionHandler belongs on a separate loopback listener, never the public API.
func SessionHandler(token string, active func(string) bool) http.Handler {
	want := sha256.Sum256([]byte("Bearer " + token))
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		got := sha256.Sum256([]byte(r.Header.Get("Authorization")))
		if len(token) < 32 || subtle.ConstantTimeCompare(want[:], got[:]) != 1 {
			w.WriteHeader(http.StatusUnauthorized)
			return
		}
		if r.Method != http.MethodGet || r.URL.Path != "/session-active" {
			w.WriteHeader(http.StatusNotFound)
			return
		}
		id := r.URL.Query().Get("id")
		if _, err := uuid.Parse(id); err != nil || active == nil || !active(id) {
			w.WriteHeader(http.StatusNotFound)
			return
		}
		w.WriteHeader(http.StatusNoContent)
	})
}

// RemoteSessionCheck fails closed when the private control tunnel is unavailable.
// No positive cache is used: ended sessions must fail the next authentication.
func RemoteSessionCheck(endpoint, token string) func(string) bool {
	transport := &http.Transport{Proxy: nil, MaxConnsPerHost: 16, MaxIdleConnsPerHost: 16,
		DialContext:           (&net.Dialer{Timeout: time.Second}).DialContext,
		ResponseHeaderTimeout: time.Second, IdleConnTimeout: 30 * time.Second}
	client := &http.Client{Transport: transport, Timeout: time.Second,
		CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	limit := make(chan struct{}, 16)
	return func(id string) bool {
		if _, err := uuid.Parse(id); err != nil || len(token) < 32 {
			return false
		}
		select {
		case limit <- struct{}{}:
			defer func() { <-limit }()
		default:
			return false
		}
		ctx, cancel := context.WithTimeout(context.Background(), time.Second)
		defer cancel()
		req, err := http.NewRequestWithContext(ctx, http.MethodGet, endpoint+"/session-active?id="+url.QueryEscape(id), nil)
		if err != nil {
			return false
		}
		req.Header.Set("Authorization", "Bearer "+token)
		resp, err := client.Do(req)
		if err != nil {
			return false
		}
		defer func() { _ = resp.Body.Close() }()
		return resp.StatusCode == http.StatusNoContent
	}
}
