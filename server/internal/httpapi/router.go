// Package httpapi wires the HTTP routes of ankideskd.
package httpapi

import (
	"context"
	"encoding/json"
	"log/slog"
	"net/http"
	"net/netip"
	"time"

	"github.com/go-chi/chi/v5"
	"github.com/go-chi/chi/v5/middleware"
)

// Deps are the collaborators the router needs.
type Deps struct {
	Logger         *slog.Logger
	Version        string
	Ready          func(ctx context.Context) map[string]error
	Accounts       AccountService
	Captcha        CaptchaService
	Devices        DeviceService
	Signal         http.Handler
	TrustedProxies []netip.Prefix
}

// NewRouter returns the HTTP handler for the whole service.
func NewRouter(d Deps) http.Handler {
	if d.Logger == nil {
		d.Logger = slog.Default()
	}
	r := chi.NewRouter()
	r.Use(middleware.RequestID)
	r.Use(middleware.Recoverer)
	r.Use(trustedProxy(d.TrustedProxies))

	r.Get("/healthz", func(w http.ResponseWriter, _ *http.Request) {
		writeJSON(w, http.StatusOK, map[string]string{"status": "ok"})
	})
	r.Get("/readyz", d.readyz)

	r.Route("/v1", func(r chi.Router) {
		r.Get("/version", func(w http.ResponseWriter, _ *http.Request) {
			writeJSON(w, http.StatusOK, map[string]string{"version": d.Version})
		})
		if d.Accounts != nil {
			mountAccountRoutes(r, d.Accounts, d.Logger)
		}
		if d.Captcha != nil {
			mountCaptchaRoutes(r, d.Captcha, d.Logger)
		}
		if d.Accounts != nil && d.Devices != nil {
			mountDeviceRoutes(r, d.Accounts, d.Devices, d.Logger)
		}
		if d.Signal != nil {
			r.Get("/signal", d.Signal.ServeHTTP)
		}
	})
	return r
}

type readyResponse struct {
	Status string            `json:"status"`
	Checks map[string]string `json:"checks"`
}

func (d Deps) readyz(w http.ResponseWriter, r *http.Request) {
	ctx, cancel := context.WithTimeout(r.Context(), 3*time.Second)
	defer cancel()

	resp := readyResponse{Status: "ok", Checks: map[string]string{}}
	code := http.StatusOK
	if d.Ready != nil {
		for name, err := range d.Ready(ctx) {
			if err != nil {
				// The cause is logged, not returned: it can contain internal addresses.
				d.Logger.Warn("readiness check failed", "check", name, "err", err)
				resp.Checks[name] = "fail"
				resp.Status = "unavailable"
				code = http.StatusServiceUnavailable
				continue
			}
			resp.Checks[name] = "ok"
		}
	}
	writeJSON(w, code, resp)
}

func writeJSON(w http.ResponseWriter, code int, v any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.WriteHeader(code)
	_ = json.NewEncoder(w).Encode(v)
}
