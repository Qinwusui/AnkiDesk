package main

import (
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"strings"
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

func TestEdgeDownloads(t *testing.T) {
	dir := t.TempDir()
	outside := t.TempDir()
	secretPath := filepath.Join(outside, "secret.txt")
	if err := os.WriteFile(secretPath, []byte("secret"), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(dir, "index.html"), []byte("<h1>AnkiDesk</h1>"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(dir, "AnkiDesk-macos-arm64.dmg"), []byte("0123456789"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(dir, "AnkiDesk-windows-x64.exe"), []byte("MZtest"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(dir, "AnkiDesk-0.1.6-android-release.apk"), []byte("PKtest"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(dir, "SHA256SUMS"), []byte("abc  AnkiDesk-macos-arm64.dmg\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(dir, ".hidden"), []byte("nope"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.Mkdir(filepath.Join(dir, "sub"), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(dir, "sub", "file"), []byte("nope"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.Symlink(secretPath, filepath.Join(dir, "escape.txt")); err != nil {
		t.Fatal(err)
	}

	backendHits := 0
	backend := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		backendHits++
		if r.Header.Get("X-Real-IP") != "203.0.113.9" || r.Header.Get("X-Forwarded-For") != "203.0.113.9" || r.Header.Get("X-Forwarded-Proto") != "https" {
			t.Errorf("unexpected forwarding headers: %v", r.Header)
		}
		w.WriteHeader(http.StatusNoContent)
	}))
	defer backend.Close()
	u, _ := url.Parse(backend.URL)

	root, err := openDownloads(dir)
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	h := handlerWithDownloads(u, root)

	// /downloads redirects 301 to /downloads/.
	r := httptest.NewRequest(http.MethodGet, "https://public/downloads", nil)
	w := httptest.NewRecorder()
	h.ServeHTTP(w, r)
	if w.Code != http.StatusMovedPermanently || w.Header().Get("Location") != "/downloads/" {
		t.Fatalf("redirect: got %d loc=%q", w.Code, w.Header().Get("Location"))
	}

	// /downloads/ serves index.html with CSP and nosniff.
	r = httptest.NewRequest(http.MethodGet, "https://public/downloads/", nil)
	w = httptest.NewRecorder()
	h.ServeHTTP(w, r)
	if w.Code != http.StatusOK || !strings.HasPrefix(w.Header().Get("Content-Type"), "text/html") ||
		w.Header().Get("X-Content-Type-Options") != "nosniff" || w.Header().Get("Content-Security-Policy") == "" {
		t.Fatalf("index: got %d headers=%v", w.Code, w.Header())
	}

	// Installers & SHA256SUMS MIME + Content-Disposition.
	cases := []struct {
		path string
		ct   string
		cd   string
	}{
		{"/downloads/AnkiDesk-macos-arm64.dmg", "application/x-apple-diskimage", `attachment; filename="AnkiDesk-macos-arm64.dmg"`},
		{"/downloads/AnkiDesk-windows-x64.exe", "application/vnd.microsoft.portable-executable", `attachment; filename="AnkiDesk-windows-x64.exe"`},
		{"/downloads/AnkiDesk-0.1.6-android-release.apk", "application/vnd.android.package-archive", `attachment; filename="AnkiDesk-0.1.6-android-release.apk"`},
		{"/downloads/SHA256SUMS", "text/plain; charset=utf-8", ""},
	}
	for _, tc := range cases {
		r = httptest.NewRequest(http.MethodGet, "https://public"+tc.path, nil)
		w = httptest.NewRecorder()
		h.ServeHTTP(w, r)
		if w.Code != http.StatusOK || w.Header().Get("Content-Type") != tc.ct ||
			w.Header().Get("Content-Disposition") != tc.cd || w.Header().Get("X-Content-Type-Options") != "nosniff" {
			t.Fatalf("%s: got %d headers=%v", tc.path, w.Code, w.Header())
		}
	}

	// Range request -> 206 Partial Content.
	r = httptest.NewRequest(http.MethodGet, "https://public/downloads/AnkiDesk-macos-arm64.dmg", nil)
	r.Header.Set("Range", "bytes=0-3")
	w = httptest.NewRecorder()
	h.ServeHTTP(w, r)
	if w.Code != http.StatusPartialContent || w.Body.String() != "0123" {
		t.Fatalf("range: got %d body=%q", w.Code, w.Body.String())
	}

	// POST -> 405 Method Not Allowed.
	r = httptest.NewRequest(http.MethodPost, "https://public/downloads/AnkiDesk-macos-arm64.dmg", nil)
	w = httptest.NewRecorder()
	h.ServeHTTP(w, r)
	if w.Code != http.StatusMethodNotAllowed || w.Header().Get("Allow") != "GET, HEAD" {
		t.Fatalf("POST: got %d allow=%q", w.Code, w.Header().Get("Allow"))
	}

	// Traversal, hidden, subdirectory, and symlink escape -> 404 without hitting backend.
	for _, p := range []string{
		"/downloads/../secret",
		"/downloads/.hidden",
		"/downloads/sub/file",
		"/downloads/escape.txt",
		"/downloads/sub",
		"/downloads/missing",
	} {
		r = httptest.NewRequest(http.MethodGet, "https://public"+p, nil)
		w = httptest.NewRecorder()
		h.ServeHTTP(w, r)
		if w.Code != http.StatusNotFound {
			t.Fatalf("%s: expected 404, got %d", p, w.Code)
		}
	}
	if backendHits != 0 {
		t.Fatalf("downloads requests leaked to backend: %d", backendHits)
	}

	// Non-downloads route still proxies with rewritten headers.
	r = httptest.NewRequest(http.MethodGet, "https://public/v1/version", nil)
	r.RemoteAddr = "203.0.113.9:1234"
	r.Header.Set("X-Real-IP", "203.0.113.5")
	r.Header.Set("X-Forwarded-For", "203.0.113.5")
	w = httptest.NewRecorder()
	h.ServeHTTP(w, r)
	if w.Code != http.StatusNoContent || backendHits != 1 {
		t.Fatalf("proxy: got %d hits=%d", w.Code, backendHits)
	}
}

func TestOpenDownloadsRejectsInvalid(t *testing.T) {
	if root, err := openDownloads(""); err != nil || root != nil {
		t.Fatalf("empty dir: root=%v err=%v", root, err)
	}
	if _, err := openDownloads("relative/path"); err == nil {
		t.Fatal("relative path accepted")
	}
	f := filepath.Join(t.TempDir(), "file")
	if err := os.WriteFile(f, []byte("x"), 0o600); err != nil {
		t.Fatal(err)
	}
	if _, err := openDownloads(f); err == nil {
		t.Fatal("regular file accepted")
	}
}
