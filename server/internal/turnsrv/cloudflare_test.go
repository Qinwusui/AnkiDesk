package turnsrv

import (
	"crypto/sha256"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"slices"
	"strings"
	"testing"
	"time"
)

func mockCloudflare(t *testing.T, handler http.HandlerFunc) *Cloudflare {
	t.Helper()
	srv := httptest.NewServer(handler)
	t.Cleanup(srv.Close)
	c, err := NewCloudflare("test-key", "test-secret")
	if err != nil {
		t.Fatal(err)
	}
	c.endpoint = srv.URL + "/v1/turn/keys/test-key/credentials/"
	return c
}

func TestCloudflareIssueAndRevoke(t *testing.T) {
	c := mockCloudflare(t, func(w http.ResponseWriter, r *http.Request) {
		if r.Method != "POST" || r.Header.Get("Authorization") != "Bearer test-secret" {
			t.Error("bad auth or method")
		}
		switch r.URL.EscapedPath() {
		case "/v1/turn/keys/test-key/credentials/generate-ice-servers":
			data, _ := io.ReadAll(r.Body)
			if string(data) != fmt.Sprintf(`{"ttl":43200,"customIdentifier":"%x"}`, sha256.Sum256([]byte("private-session"))) || r.Header.Get("Content-Type") != "application/json" {
				t.Error("bad request")
			}
			w.WriteHeader(201)
			_, _ = io.WriteString(w, `{"iceServers":[{"urls":["stun:stun.cloudflare.com:3478"]},
			{"urls":["turn:turn.cloudflare.com:3478?transport=tcp","turn:turn.cloudflare.com:3478?transport=udp",
			"turns:turn.cloudflare.com:5349?transport=tcp","turns:turn.cloudflare.com:443?transport=tcp",
			"turn:foreign.example:3478?transport=udp"],"username":"opaque/a?b","credential":"temporary"}]}`)
		case "/v1/turn/keys/test-key/credentials/opaque%2Fa%3Fb/revoke":
			w.WriteHeader(204)
		default:
			t.Error("unexpected URL")
			w.WriteHeader(400)
		}
	})
	ice, err := c.Issue(t.Context(), "private-session", 12*time.Hour, false)
	if err != nil || !slices.Equal(ice.Urls, []string{cfSTUN, cfUDP, cfTLS}) || ice.Username != "opaque/a?b" || ice.Credential != "temporary" {
		t.Fatalf("wrong ICE response: %v", err)
	}
	if err := c.Revoke(t.Context(), ice.Username); err != nil {
		t.Fatal(err)
	}
}

func TestCloudflareDirectAndFailureNeverExposeTURN(t *testing.T) {
	for _, code := range []int{201, 302, 401, 429, 503} {
		t.Run(fmt.Sprint(code), func(t *testing.T) {
			c := mockCloudflare(t, func(w http.ResponseWriter, r *http.Request) {
				if r.URL.Path == "/redirect" {
					t.Error("followed redirect")
				}
				w.Header().Set("Location", "/redirect")
				w.WriteHeader(code)
				_, _ = io.WriteString(w, `{"iceServers":[{"username":"private","credential":"private","urls":["turn:foreign.example:3478"]}]}`)
			})
			ice, err := c.Issue(t.Context(), "id", time.Hour, false)
			if err == nil || strings.Contains(err.Error(), "private") || !slices.Equal(ice.Urls, []string{cfSTUN}) || ice.Username != "" || ice.Credential != "" {
				t.Fatal("bad failover or leaked secrets")
			}
		})
	}
	c := mockCloudflare(t, func(http.ResponseWriter, *http.Request) { t.Error("unexpected API call") })
	ice, err := c.Issue(t.Context(), "id", time.Hour, true)
	if err != nil || !slices.Equal(ice.Urls, []string{cfSTUN}) {
		t.Fatal("direct file route")
	}
}
