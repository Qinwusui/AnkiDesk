package httpapi

import (
	"context"
	"encoding/json"
	"errors"
	"log/slog"
	"math"
	"net/http"
	"net/netip"
	"strconv"
	"strings"
	"time"

	"github.com/go-chi/chi/v5"

	"github.com/Qinwusui/AnkiDesk/server/internal/account"
)

const maxBodyBytes = 64 << 10

// AccountService is the subset of account.Service required by HTTP handlers.
type AccountService interface {
	Register(ctx context.Context, in account.RegisterInput) error
	RequestDeletion(ctx context.Context, email, password, captchaToken string, ip netip.Addr) error
	ConfirmDeletion(context.Context, string, string, netip.Addr) error
	VerifyEmail(ctx context.Context, email, code string, ip netip.Addr) (account.Tokens, error)
	Login(ctx context.Context, email, password string, ip netip.Addr) (account.Tokens, error)
	Refresh(ctx context.Context, refreshToken string, ip netip.Addr) (account.Tokens, error)
	Logout(ctx context.Context, refreshToken string) error
	Authenticate(ctx context.Context, accessToken string) (account.User, error)
}

type accountRoutes struct {
	svc AccountService
	log *slog.Logger
}

func mountAccountRoutes(r chi.Router, svc AccountService, logger *slog.Logger) {
	h := accountRoutes{svc: svc, log: logger}
	r.Post("/auth/register", h.register)
	r.Post("/auth/verify-email", h.verifyEmail)
	r.Post("/auth/login", h.login)
	r.Post("/auth/refresh", h.refresh)
	r.Post("/auth/logout", h.logout)
	r.Get("/me", h.me)
	r.Post("/account/deletion/request", h.requestDeletion)
	r.Post("/account/deletion/confirm", h.confirmDeletion)
}

type credentialsRequest struct {
	Email        string `json:"email"`
	Password     string `json:"password"`
	Locale       string `json:"locale,omitempty"`
	CaptchaToken string `json:"captcha_token,omitempty"`
}

type verifyEmailRequest struct {
	Email string `json:"email"`
	Code  string `json:"code"`
}

type refreshRequest struct {
	RefreshToken string `json:"refresh_token"`
}

type tokenResponse struct {
	AccessToken  string       `json:"access_token"`
	TokenType    string       `json:"token_type"`
	ExpiresIn    int64        `json:"expires_in"`
	RefreshToken string       `json:"refresh_token"`
	User         userResponse `json:"user"`
}

type userResponse struct {
	ID            string `json:"id"`
	Email         string `json:"email"`
	EmailVerified bool   `json:"email_verified"`
	Locale        string `json:"locale"`
}

type errorResponse struct {
	Error errorBody `json:"error"`
}

type errorBody struct {
	Code    string `json:"code"`
	Message string `json:"message"`
	Field   string `json:"field,omitempty"`
}

func (h accountRoutes) register(w http.ResponseWriter, r *http.Request) {
	var req credentialsRequest
	if !decodeJSON(w, r, &req) {
		return
	}
	err := h.svc.Register(r.Context(), account.RegisterInput{
		Email:        req.Email,
		Password:     req.Password,
		Locale:       req.Locale,
		CaptchaToken: req.CaptchaToken,
		IP:           clientIP(r),
	})
	if err != nil {
		h.fail(w, r, err)
		return
	}
	writeJSON(w, http.StatusAccepted, map[string]any{"status": "verification_required", "cooldown_seconds": 60})
}

func (h accountRoutes) verifyEmail(w http.ResponseWriter, r *http.Request) {
	var req verifyEmailRequest
	if !decodeJSON(w, r, &req) {
		return
	}
	tokens, err := h.svc.VerifyEmail(r.Context(), req.Email, req.Code, clientIP(r))
	h.respondWithTokens(w, r, tokens, err)
}

func (h accountRoutes) login(w http.ResponseWriter, r *http.Request) {
	var req credentialsRequest
	if !decodeJSON(w, r, &req) {
		return
	}
	tokens, err := h.svc.Login(r.Context(), req.Email, req.Password, clientIP(r))
	h.respondWithTokens(w, r, tokens, err)
}

func (h accountRoutes) refresh(w http.ResponseWriter, r *http.Request) {
	var req refreshRequest
	if !decodeJSON(w, r, &req) {
		return
	}
	tokens, err := h.svc.Refresh(r.Context(), req.RefreshToken, clientIP(r))
	h.respondWithTokens(w, r, tokens, err)
}

func (h accountRoutes) logout(w http.ResponseWriter, r *http.Request) {
	var req refreshRequest
	if !decodeJSON(w, r, &req) {
		return
	}
	if err := h.svc.Logout(r.Context(), req.RefreshToken); err != nil {
		h.fail(w, r, err)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

func (h accountRoutes) me(w http.ResponseWriter, r *http.Request) {
	user, ok := authenticateRequest(w, r, h.svc, h.log)
	if !ok {
		return
	}
	writeJSON(w, http.StatusOK, toUserResponse(user))
}

func (h accountRoutes) respondWithTokens(w http.ResponseWriter, r *http.Request, tokens account.Tokens, err error) {
	if err != nil {
		h.fail(w, r, err)
		return
	}
	w.Header().Set("Cache-Control", "no-store")
	writeJSON(w, http.StatusOK, tokenResponse{
		AccessToken:  tokens.AccessToken,
		TokenType:    "Bearer",
		ExpiresIn:    int64(tokens.ExpiresIn / time.Second),
		RefreshToken: tokens.RefreshToken,
		User:         toUserResponse(tokens.User),
	})
}

func (h accountRoutes) fail(w http.ResponseWriter, r *http.Request, err error) {
	failServiceError(w, r, h.log, err)
}

func toUserResponse(u account.User) userResponse {
	return userResponse{ID: u.ID, Email: u.Email, EmailVerified: u.EmailVerified, Locale: u.Locale}
}

func authenticateRequest(w http.ResponseWriter, r *http.Request, authSvc AccountService, logger *slog.Logger) (account.User, bool) {
	token, ok := bearerToken(r)
	if !ok {
		w.Header().Set("WWW-Authenticate", "Bearer")
		writeError(w, http.StatusUnauthorized, errorBody{Code: "invalid_token", Message: "an access token is required"})
		return account.User{}, false
	}
	user, err := authSvc.Authenticate(r.Context(), token)
	if err != nil {
		failServiceError(w, r, logger, err)
		return account.User{}, false
	}
	return user, true
}

func failServiceError(w http.ResponseWriter, r *http.Request, logger *slog.Logger, err error) {
	var input *account.InputError
	var limited *account.RateLimitError
	switch {
	case errors.As(err, &input):
		writeError(w, http.StatusBadRequest, errorBody{Code: "invalid_input", Message: input.Message, Field: input.Field})
	case errors.As(err, &limited):
		seconds := max(1, int(math.Ceil(limited.RetryAfter.Seconds())))
		w.Header().Set("Retry-After", strconv.Itoa(seconds))
		writeError(w, http.StatusTooManyRequests, errorBody{Code: "rate_limited", Message: "too many attempts, try again later"})
	case errors.Is(err, account.ErrInvalidCredentials):
		writeError(w, http.StatusUnauthorized, errorBody{Code: "invalid_credentials", Message: "the email or password is wrong"})
	case errors.Is(err, account.ErrEmailNotVerified):
		writeError(w, http.StatusForbidden, errorBody{Code: "email_not_verified", Message: "the email address is not verified yet"})
	case errors.Is(err, account.ErrEmailAlreadyRegistered):
		writeError(w, http.StatusConflict, errorBody{Code: "email_already_registered", Message: "this email address is already registered"})
	case errors.Is(err, account.ErrCaptchaRequired):
		writeError(w, http.StatusBadRequest, errorBody{Code: "captcha_required", Message: "human verification is required"})
	case errors.Is(err, account.ErrInvalidCode):
		writeError(w, http.StatusBadRequest, errorBody{Code: "invalid_code", Message: "the code is wrong or has expired"})
	case errors.Is(err, account.ErrInvalidToken):
		w.Header().Set("WWW-Authenticate", "Bearer")
		writeError(w, http.StatusUnauthorized, errorBody{Code: "invalid_token", Message: "the token is invalid or has expired"})
	default:
		logger.ErrorContext(r.Context(), "request failed", "path", r.URL.Path, "err", err)
		writeError(w, http.StatusInternalServerError, errorBody{Code: "internal", Message: "something went wrong"})
	}
}

func writeError(w http.ResponseWriter, status int, body errorBody) {
	writeJSON(w, status, errorResponse{Error: body})
}

func decodeJSON(w http.ResponseWriter, r *http.Request, v any) bool {
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, maxBodyBytes))
	dec.DisallowUnknownFields()
	if err := dec.Decode(v); err != nil {
		writeError(w, http.StatusBadRequest, errorBody{Code: "invalid_request", Message: "the request body is not valid JSON for this endpoint"})
		return false
	}
	return true
}

func bearerToken(r *http.Request) (string, bool) {
	scheme, token, found := strings.Cut(r.Header.Get("Authorization"), " ")
	if !found || !strings.EqualFold(scheme, "Bearer") || token == "" {
		return "", false
	}
	return token, true
}

func clientIP(r *http.Request) netip.Addr {
	addrPort, err := netip.ParseAddrPort(r.RemoteAddr)
	if err != nil {
		return netip.Addr{}
	}
	return addrPort.Addr().Unmap()
}

func decodeDeletion(w http.ResponseWriter, r *http.Request, body any) bool {
	w.Header().Set("Cache-Control", "no-store")
	media, _, _ := strings.Cut(r.Header.Get("Content-Type"), ";")
	if !strings.EqualFold(strings.TrimSpace(media), "application/json") || r.URL.RawQuery != "" {
		writeError(w, http.StatusBadRequest, errorBody{Code: "invalid_request", Message: "send a JSON body only"})
		return false
	}
	return decodeJSON(w, r, body)
}
func (h accountRoutes) requestDeletion(w http.ResponseWriter, r *http.Request) {
	var body credentialsRequest
	if !decodeDeletion(w, r, &body) {
		return
	}
	if err := h.svc.RequestDeletion(r.Context(), body.Email, body.Password, body.CaptchaToken, clientIP(r)); err != nil {
		failServiceError(w, r, h.log, err)
		return
	}
	w.Header().Set("X-Cooldown-Seconds", "60")
	w.WriteHeader(http.StatusNoContent)
}
func (h accountRoutes) confirmDeletion(w http.ResponseWriter, r *http.Request) {
	var body struct {
		Email   string `json:"email"`
		Token   string `json:"token"`
		Confirm bool   `json:"confirm"`
	}
	if !decodeDeletion(w, r, &body) {
		return
	}
	if !body.Confirm {
		writeError(w, http.StatusBadRequest, errorBody{Code: "confirmation_required", Message: "explicit confirmation required"})
		return
	}
	if err := h.svc.ConfirmDeletion(r.Context(), body.Email, body.Token, clientIP(r)); err != nil {
		failServiceError(w, r, h.log, err)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}
