package turnsrv

import (
	"net/http"
	"net/http/httptest"
	"sync/atomic"
	"testing"
	"time"
)

func TestRemoteSessionAdmissionAndRevocation(t *testing.T) {
	const id = "01930000-0000-7000-8000-000000000001"
	const token = "test-only-token-not-a-real-secret-0000"
	var active atomic.Bool
	active.Store(true)
	srv := httptest.NewServer(SessionHandler(token, func(s string) bool { return s == id && active.Load() }))
	check := RemoteSessionCheck(srv.URL, token)
	if !check(id) {
		t.Fatal("active session rejected")
	}
	if RemoteSessionCheck(srv.URL, "wrong-token-with-enough-characters-1234")(id) {
		t.Fatal("wrong control credential accepted")
	}
	if check("01930000-0000-7000-8000-000000000002") || check("invalid") {
		t.Fatal("unknown session accepted")
	}
	active.Store(false)
	if check(id) {
		t.Fatal("ended session cached as active")
	}
	srv.Close()
	if check(id) {
		t.Fatal("unavailable control accepted")
	}
}

func TestControlRejectsPublicPathsAndMissingAuth(t *testing.T) {
	h := SessionHandler("test-only-token-not-a-real-secret-0000", func(string) bool { return true })
	for _, method := range []string{http.MethodGet, http.MethodPost} {
		r := httptest.NewRequest(method, "http://local/session-active?id=01930000-0000-7000-8000-000000000001", nil)
		w := httptest.NewRecorder()
		h.ServeHTTP(w, r)
		if w.Code != http.StatusUnauthorized {
			t.Fatal(w.Code)
		}
	}
	for _, target := range []string{"http://local/", "http://local/v1/signal", "http://local/session-active/extra"} {
		r := httptest.NewRequest(http.MethodGet, target, nil)
		r.Header.Set("Authorization", "Bearer test-only-token-not-a-real-secret-0000")
		w := httptest.NewRecorder()
		h.ServeHTTP(w, r)
		if w.Code != http.StatusNotFound {
			t.Fatal("authenticated wrong path accepted", target, w.Code)
		}
	}
}

func TestRemoteControlIsBoundedAndDoesNotFollowRedirect(t *testing.T) {
	const token = "test-only-token-not-a-real-secret-0000"
	const id = "01930000-0000-7000-8000-000000000001"
	var leaked atomic.Bool
	destination := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { leaked.Store(true); w.WriteHeader(204) }))
	defer destination.Close()
	redirect := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { http.Redirect(w, r, destination.URL, 302) }))
	defer redirect.Close()
	if RemoteSessionCheck(redirect.URL, token)(id) || leaked.Load() {
		t.Fatal("redirect followed")
	}
	slow := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { <-r.Context().Done() }))
	defer slow.Close()
	start := time.Now()
	if RemoteSessionCheck(slow.URL, token)(id) {
		t.Fatal("timeout admitted")
	}
	if time.Since(start) > 2*time.Second {
		t.Fatal("unbounded request")
	}
}

func TestExternalIssuerMatchesEmbeddedCredentialContract(t *testing.T) {
	secret := []byte("test-only-token-not-a-real-secret-0000")
	external, err := NewIssuer("203.0.113.15:5349", secret)
	if err != nil {
		t.Fatal(err)
	}
	fixed := time.Unix(1800000000, 0)
	external.now = func() time.Time { return fixed }
	embedded := &Server{publicIP: "203.0.113.15", port: 5349, secret: secret, now: func() time.Time { return fixed }}
	a, b := external.IssueCredentials("session", time.Minute), embedded.IssueCredentials("session", time.Minute)
	if a.Username != b.Username || a.Credential != b.Credential || a.Urls[1] != "turn:203.0.113.15:5349?transport=udp" {
		t.Fatal("credential contract changed")
	}
	if _, err := NewIssuer("not-an-ip:0", secret); err == nil {
		t.Fatal("invalid issuer accepted")
	}
}
