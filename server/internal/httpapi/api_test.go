package httpapi

import (
	"bytes"
	"context"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"net/netip"
	"strings"
	"testing"
	"time"

	"github.com/Qinwusui/AnkiDesk/server/internal/account"
	"github.com/Qinwusui/AnkiDesk/server/internal/device"
)

type stubAccountService struct {
	authedUser account.User
	authErr    error
	loginRes   account.Tokens
	loginErr   error
}

func (s *stubAccountService) Register(context.Context, account.RegisterInput) error { return nil }
func (s *stubAccountService) VerifyEmail(context.Context, string, string, netip.Addr) (account.Tokens, error) {
	return s.loginRes, s.loginErr
}
func (s *stubAccountService) Login(context.Context, string, string, netip.Addr) (account.Tokens, error) {
	return s.loginRes, s.loginErr
}
func (s *stubAccountService) Refresh(context.Context, string, netip.Addr) (account.Tokens, error) {
	return s.loginRes, s.loginErr
}
func (s *stubAccountService) Logout(context.Context, string) error { return nil }
func (s *stubAccountService) Authenticate(_ context.Context, tok string) (account.User, error) {
	if s.authErr != nil {
		return account.User{}, s.authErr
	}
	if tok != "good-token" {
		return account.User{}, account.ErrInvalidToken
	}
	return s.authedUser, nil
}

type stubDeviceService struct {
	devices   []device.View
	lastUser  string
	revokeErr error
	rotated   string
	allowCode bool
}

func (s *stubDeviceService) Register(_ context.Context, userID string, in device.RegisterInput) (device.View, error) {
	s.lastUser = userID
	return device.View{ID: "dev-1", Name: in.Name, Platform: in.Platform, Online: true, ConnectCode: "123456789", AllowCodeConnect: true}, nil
}

func (s *stubDeviceService) List(_ context.Context, userID string) ([]device.View, error) {
	s.lastUser = userID
	return s.devices, nil
}

func (s *stubDeviceService) Heartbeat(_ context.Context, userID, _ string) error {
	s.lastUser = userID
	return nil
}

func (s *stubDeviceService) Offline(_ context.Context, userID, _ string) error {
	s.lastUser = userID
	return nil
}

func (s *stubDeviceService) Revoke(_ context.Context, userID, _ string, _ netip.Addr) error {
	s.lastUser = userID
	return s.revokeErr
}

func (s *stubDeviceService) RotateConnectCode(_ context.Context, userID, deviceID string, _ netip.Addr) (device.View, error) {
	s.lastUser = userID
	s.rotated = deviceID
	return device.View{ID: deviceID, Name: "Mac mini", Platform: "macos", Online: true, ConnectCode: "987654321", AllowCodeConnect: s.allowCode}, nil
}

func (s *stubDeviceService) SetAllowCodeConnect(_ context.Context, userID, deviceID string, allow bool, _ netip.Addr) (device.View, error) {
	s.lastUser = userID
	s.allowCode = allow
	return device.View{ID: deviceID, Name: "Mac mini", Platform: "macos", Online: true, ConnectCode: "123456789", AllowCodeConnect: allow}, nil
}

func TestProtectedEndpointsRejectMissingOrBadToken(t *testing.T) {
	acct := &stubAccountService{authedUser: account.User{ID: "u1", Email: "a@b.c"}}
	dev := &stubDeviceService{}
	h := NewRouter(Deps{Logger: quiet(), Accounts: acct, Devices: dev})

	cases := []struct {
		method string
		path   string
		body   string
	}{
		{http.MethodGet, "/v1/me", ""},
		{http.MethodGet, "/v1/devices", ""},
		{http.MethodPost, "/v1/devices", `{"name":"x","platform":"macos","public_key":"AA=="}`},
		{http.MethodPost, "/v1/devices/d1/heartbeat", ""},
		{http.MethodPost, "/v1/devices/d1/offline", ""},
		{http.MethodPost, "/v1/devices/d1/connect-code/rotate", ""},
		{http.MethodPatch, "/v1/devices/d1/connect-code", `{"allow_code_connect":false}`},
		{http.MethodDelete, "/v1/devices/d1", ""},
	}
	for _, tc := range cases {
		req := httptest.NewRequestWithContext(t.Context(), tc.method, tc.path, strings.NewReader(tc.body))
		rec := httptest.NewRecorder()
		h.ServeHTTP(rec, req)
		if rec.Code != http.StatusUnauthorized {
			t.Errorf("%s %s without token = %d, want 401", tc.method, tc.path, rec.Code)
		}

		req2 := httptest.NewRequestWithContext(t.Context(), tc.method, tc.path, strings.NewReader(tc.body))
		req2.Header.Set("Authorization", "Bearer bad-token")
		rec2 := httptest.NewRecorder()
		h.ServeHTTP(rec2, req2)
		if rec2.Code != http.StatusUnauthorized {
			t.Errorf("%s %s with bad token = %d, want 401", tc.method, tc.path, rec2.Code)
		}
	}
}

func TestAuthenticatedDeviceRoutesAndErrors(t *testing.T) {
	acct := &stubAccountService{
		authedUser: account.User{ID: "u1", Email: "a@b.c", EmailVerified: true, Locale: "en"},
		loginRes: account.Tokens{
			AccessToken:  "good-token",
			ExpiresIn:    10 * time.Minute,
			RefreshToken: "ref-1",
			User:         account.User{ID: "u1", Email: "a@b.c", EmailVerified: true, Locale: "en"},
		},
	}
	dev := &stubDeviceService{
		devices: []device.View{{ID: "dev-1", Name: "Mac mini", Platform: "macos", Online: true}},
	}
	h := NewRouter(Deps{Logger: quiet(), Accounts: acct, Devices: dev})

	req := httptest.NewRequestWithContext(t.Context(), http.MethodGet, "/v1/devices", nil)
	req.Header.Set("Authorization", "Bearer good-token")
	rec := httptest.NewRecorder()
	h.ServeHTTP(rec, req)
	if rec.Code != http.StatusOK || dev.lastUser != "u1" {
		t.Fatalf("GET /v1/devices = %d, user=%q, body=%s", rec.Code, dev.lastUser, rec.Body.String())
	}

	var listResp listDevicesResponse
	if err := json.Unmarshal(rec.Body.Bytes(), &listResp); err != nil || len(listResp.Devices) != 1 {
		t.Fatalf("unexpected list response: %v %s", err, rec.Body.String())
	}

	dev.revokeErr = device.ErrNotFound
	reqDel := httptest.NewRequestWithContext(t.Context(), http.MethodDelete, "/v1/devices/other", nil)
	reqDel.Header.Set("Authorization", "Bearer good-token")
	recDel := httptest.NewRecorder()
	h.ServeHTTP(recDel, reqDel)
	if recDel.Code != http.StatusNotFound {
		t.Fatalf("DELETE foreign device = %d, want 404", recDel.Code)
	}

	body := bytes.NewBufferString(`{"email":"a@b.c","password":"password123"}`)
	reqLogin := httptest.NewRequestWithContext(t.Context(), http.MethodPost, "/v1/auth/login", body)
	recLogin := httptest.NewRecorder()
	h.ServeHTTP(recLogin, reqLogin)
	if recLogin.Code != http.StatusOK || recLogin.Header().Get("Cache-Control") != "no-store" {
		t.Fatalf("POST /v1/auth/login = %d cache=%q body=%s", recLogin.Code, recLogin.Header().Get("Cache-Control"), recLogin.Body.String())
	}

	reqToggle := httptest.NewRequestWithContext(t.Context(), http.MethodPatch, "/v1/devices/dev-1/connect-code", strings.NewReader(`{"allow_code_connect":false}`))
	reqToggle.Header.Set("Authorization", "Bearer good-token")
	recToggle := httptest.NewRecorder()
	h.ServeHTTP(recToggle, reqToggle)
	if recToggle.Code != http.StatusOK || dev.allowCode {
		t.Fatalf("PATCH /v1/devices/dev-1/connect-code = %d allow=%v body=%s", recToggle.Code, dev.allowCode, recToggle.Body.String())
	}

	reqBadToggle := httptest.NewRequestWithContext(t.Context(), http.MethodPatch, "/v1/devices/dev-1/connect-code", strings.NewReader(`{}`))
	reqBadToggle.Header.Set("Authorization", "Bearer good-token")
	recBadToggle := httptest.NewRecorder()
	h.ServeHTTP(recBadToggle, reqBadToggle)
	if recBadToggle.Code != http.StatusBadRequest {
		t.Fatalf("PATCH missing field = %d, want 400", recBadToggle.Code)
	}

	reqRot := httptest.NewRequestWithContext(t.Context(), http.MethodPost, "/v1/devices/dev-1/connect-code/rotate", nil)
	reqRot.Header.Set("Authorization", "Bearer good-token")
	recRot := httptest.NewRecorder()
	h.ServeHTTP(recRot, reqRot)
	var rotated device.View
	if recRot.Code != http.StatusOK || json.Unmarshal(recRot.Body.Bytes(), &rotated) != nil || rotated.ConnectCode != "987654321" || dev.rotated != "dev-1" {
		t.Fatalf("POST rotate = %d rotated=%q view=%+v body=%s", recRot.Code, dev.rotated, rotated, recRot.Body.String())
	}
}
