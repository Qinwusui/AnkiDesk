package main

import (
	"net/http"
	"net/http/httptest"
	"net/url"
	"testing"
)

func TestEdgeOverwritesUntrustedClientHeaders(t *testing.T) {
	backend := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Header.Get("X-Real-IP") != "203.0.113.9" || r.Header.Get("X-Forwarded-For") != "203.0.113.9" || r.Header.Get("X-Forwarded-Proto") != "https" {
			t.Errorf("unexpected forwarding headers: %v", r.Header)
		}
		w.WriteHeader(204)
	}))
	defer backend.Close()
	u, _ := url.Parse(backend.URL)
	r := httptest.NewRequest("GET", "https://public/v1/version", nil)
	r.RemoteAddr = "203.0.113.9:1234"
	r.Header.Set("X-Real-IP", "203.0.113.5")
	r.Header.Set("X-Forwarded-For", "203.0.113.5")
	w := httptest.NewRecorder()
	handler(u).ServeHTTP(w, r)
	if w.Code != 204 {
		t.Fatal(w.Code)
	}
}

func TestEdgeOriginCannotTargetControlOrOtherServices(t *testing.T) {
	if _, err := apiOrigin("http://127.0.0.1:18080"); err != nil {
		t.Fatal(err)
	}
	for _, raw := range []string{"http://127.0.0.1:18081", "http://127.0.0.1:8081", "http://localhost:18080", "http://127.0.0.1:18080/session-active", "http://127.0.0.1:18080?x=1", "http://127.0.0.1:18080#control", "http://user@127.0.0.1:18080"} {
		if _, err := apiOrigin(raw); err == nil {
			t.Fatal("unsafe upstream accepted", raw)
		}
	}
}
