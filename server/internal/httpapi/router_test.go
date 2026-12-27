package httpapi

import (
	"context"
	"encoding/json"
	"errors"
	"io"
	"log/slog"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
)

func get(t *testing.T, h http.Handler, path string) (int, string) {
	t.Helper()
	rec := httptest.NewRecorder()
	h.ServeHTTP(rec, httptest.NewRequestWithContext(t.Context(), http.MethodGet, path, nil))
	return rec.Code, rec.Body.String()
}

func quiet() *slog.Logger { return slog.New(slog.NewTextHandler(io.Discard, nil)) }

func TestHealthz(t *testing.T) {
	code, body := get(t, NewRouter(Deps{Logger: quiet()}), "/healthz")
	if code != http.StatusOK || !strings.Contains(body, `"status":"ok"`) {
		t.Fatalf("got %d %s", code, body)
	}
}

func TestVersion(t *testing.T) {
	code, body := get(t, NewRouter(Deps{Logger: quiet(), Version: "1.2.3"}), "/v1/version")
	if code != http.StatusOK || !strings.Contains(body, `"version":"1.2.3"`) {
		t.Fatalf("got %d %s", code, body)
	}
}

func TestReadyzAllHealthy(t *testing.T) {
	h := NewRouter(Deps{Logger: quiet(), Ready: func(context.Context) map[string]error {
		return map[string]error{"postgres": nil, "redis": nil}
	}})
	code, body := get(t, h, "/readyz")
	if code != http.StatusOK {
		t.Fatalf("code = %d, body %s", code, body)
	}
	var resp readyResponse
	if err := json.Unmarshal([]byte(body), &resp); err != nil {
		t.Fatal(err)
	}
	if resp.Status != "ok" || resp.Checks["postgres"] != "ok" || resp.Checks["redis"] != "ok" {
		t.Fatalf("unexpected response %+v", resp)
	}
}

func TestReadyzFailureHidesCause(t *testing.T) {
	h := NewRouter(Deps{Logger: quiet(), Ready: func(context.Context) map[string]error {
		return map[string]error{"postgres": errors.New("dial tcp 203.0.113.65:5432: refused"), "redis": nil}
	}})
	code, body := get(t, h, "/readyz")
	if code != http.StatusServiceUnavailable {
		t.Fatalf("code = %d, want 503", code)
	}
	if strings.Contains(body, "203.0.113.65") {
		t.Fatalf("response leaks the failure cause: %s", body)
	}
	if !strings.Contains(body, `"postgres":"fail"`) || !strings.Contains(body, `"redis":"ok"`) {
		t.Fatalf("unexpected body %s", body)
	}
}

func TestUnknownRoute(t *testing.T) {
	if code, _ := get(t, NewRouter(Deps{Logger: quiet()}), "/nope"); code != http.StatusNotFound {
		t.Fatalf("code = %d, want 404", code)
	}
}
