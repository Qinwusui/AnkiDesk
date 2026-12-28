package httpapi

import (
	"context"
	"errors"
	"log/slog"
	"math"
	"net/http"
	"net/netip"
	"strconv"

	"github.com/go-chi/chi/v5"

	"github.com/Qinwusui/AnkiDesk/server/internal/captcha"
)

// CaptchaService is the subset of captcha.Service required by HTTP handlers.
type CaptchaService interface {
	Issue(ctx context.Context, purpose string, ip netip.Addr) (captcha.Challenge, error)
	Verify(ctx context.Context, in captcha.VerifyInput, ip netip.Addr) (captcha.Pass, error)
}

type captchaRoutes struct {
	svc CaptchaService
	log *slog.Logger
}

func mountCaptchaRoutes(r chi.Router, svc CaptchaService, logger *slog.Logger) {
	h := captchaRoutes{svc: svc, log: logger}
	r.Post("/captcha/challenge", h.challenge)
	r.Post("/captcha/verify", h.verify)
}

func (h captchaRoutes) challenge(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Cache-Control", "no-store")
	var req struct {
		Purpose string `json:"purpose"`
	}
	if !decodeJSON(w, r, &req) {
		return
	}
	ch, err := h.svc.Issue(r.Context(), req.Purpose, clientIP(r))
	if err != nil {
		h.fail(w, r, err)
		return
	}
	writeJSON(w, http.StatusOK, ch)
}

func (h captchaRoutes) verify(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Cache-Control", "no-store")
	var req captcha.VerifyInput
	if !decodeJSON(w, r, &req) {
		return
	}
	pass, err := h.svc.Verify(r.Context(), req, clientIP(r))
	if err != nil {
		h.fail(w, r, err)
		return
	}
	writeJSON(w, http.StatusOK, pass)
}

func (h captchaRoutes) fail(w http.ResponseWriter, r *http.Request, err error) {
	var limited *captcha.RateLimitError
	switch {
	case errors.As(err, &limited):
		seconds := max(1, int(math.Ceil(limited.RetryAfter.Seconds())))
		w.Header().Set("Retry-After", strconv.Itoa(seconds))
		writeError(w, http.StatusTooManyRequests, errorBody{Code: "rate_limited", Message: "too many attempts, try again later"})
	case errors.Is(err, captcha.ErrInvalidPurpose):
		writeError(w, http.StatusBadRequest, errorBody{Code: "invalid_input", Message: "unsupported captcha purpose", Field: "purpose"})
	case errors.Is(err, captcha.ErrFailed):
		writeError(w, http.StatusBadRequest, errorBody{Code: "captcha_failed", Message: "slider verification failed, please retry"})
	default:
		h.log.ErrorContext(r.Context(), "captcha request failed", "path", r.URL.Path, "err", err)
		writeError(w, http.StatusInternalServerError, errorBody{Code: "internal", Message: "something went wrong"})
	}
}
