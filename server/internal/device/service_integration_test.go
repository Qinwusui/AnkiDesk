package device_test

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"net/http"
	"net/http/httptest"
	"net/netip"
	"os"
	"regexp"
	"testing"
	"time"

	"github.com/jackc/pgx/v5/pgxpool"
	"github.com/redis/go-redis/v9"

	"github.com/Qinwusui/AnkiDesk/server/internal/account"
	"github.com/Qinwusui/AnkiDesk/server/internal/auth"
	"github.com/Qinwusui/AnkiDesk/server/internal/device"
	"github.com/Qinwusui/AnkiDesk/server/internal/httpapi"
	"github.com/Qinwusui/AnkiDesk/server/internal/mail"
	"github.com/Qinwusui/AnkiDesk/server/internal/presence"
	"github.com/Qinwusui/AnkiDesk/server/internal/ratelimit"
	"github.com/Qinwusui/AnkiDesk/server/internal/store"
)

type captureMail struct{ last mail.Message }

func (m *captureMail) Send(_ context.Context, msg mail.Message) error {
	m.last = msg
	return nil
}

func TestIntegrationDeviceIsolationAndHTTPFlow(t *testing.T) {
	dbURL := os.Getenv("ANKIDESK_TEST_DATABASE_URL")
	if dbURL == "" {
		t.Skip("ANKIDESK_TEST_DATABASE_URL is not set; use a disposable test database")
	}
	ctx := t.Context()
	if _, err := store.Migrate(ctx, dbURL); err != nil {
		t.Fatal(err)
	}
	pool, err := pgxpool.New(ctx, dbURL)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(pool.Close)

	var pres presence.Store = presence.NewMemoryStore()
	if redisURL := os.Getenv("ANKIDESK_TEST_REDIS_URL"); redisURL != "" {
		opt, err := redis.ParseURL(redisURL)
		if err != nil {
			t.Fatal(err)
		}
		rc := redis.NewClient(opt)
		t.Cleanup(func() { _ = rc.Close() })
		pres = presence.NewRedisStore(rc)
	}

	_, jwtPriv, _ := ed25519.GenerateKey(nil)
	mailer := &captureMail{}
	logger := slog.New(slog.NewTextHandler(io.Discard, nil))
	acctSvc, err := account.New(account.Config{
		Pool:     pool,
		Hasher:   auth.PasswordHasher{Time: 1, MemoryKiB: 64, Threads: 1},
		Tokens:   auth.NewTokenManager(jwtPriv, 10*time.Minute),
		Mail:     mailer,
		Limiter:  ratelimit.NewMemoryLimiter(),
		Presence: pres,
		Logger:   logger,
	})
	if err != nil {
		t.Fatal(err)
	}
	devSvc := device.New(pool, pres, logger)
	router := httpapi.NewRouter(httpapi.Deps{Logger: logger, Version: "test", Accounts: acctSvc, Devices: devSvc})

	codeRe := regexp.MustCompile(`\b(\d{6})\b`)
	signUp := func(prefix string) account.Tokens {
		email := fmt.Sprintf("%s-%d@example.com", prefix, time.Now().UnixNano())
		ip := netip.MustParseAddr("192.0.2.20")
		if err := acctSvc.Register(ctx, account.RegisterInput{Email: email, Password: "password123", Locale: "en", IP: ip}); err != nil {
			t.Fatal(err)
		}
		code := codeRe.FindStringSubmatch(mailer.last.Body)[1]
		toks, err := acctSvc.VerifyEmail(ctx, email, code, ip)
		if err != nil {
			t.Fatal(err)
		}
		return toks
	}

	tokA := signUp("usera")
	tokB := signUp("userb")

	// Unauthenticated request is rejected.
	unauthReq := httptest.NewRequestWithContext(ctx, http.MethodGet, "/v1/devices", nil)
	unauthRec := httptest.NewRecorder()
	router.ServeHTTP(unauthRec, unauthReq)
	if unauthRec.Code != http.StatusUnauthorized {
		t.Fatalf("unauthenticated GET /v1/devices = %d, want 401", unauthRec.Code)
	}

	pubA, _, _ := ed25519.GenerateKey(nil)
	pubB, _, _ := ed25519.GenerateKey(nil)
	registerDev := func(accessToken, name, platform string, pub ed25519.PublicKey) device.View {
		payload, _ := json.Marshal(map[string]string{
			"name":       name,
			"platform":   platform,
			"public_key": base64.StdEncoding.EncodeToString(pub),
		})
		req := httptest.NewRequestWithContext(ctx, http.MethodPost, "/v1/devices", bytes.NewReader(payload))
		req.Header.Set("Authorization", "Bearer "+accessToken)
		rec := httptest.NewRecorder()
		router.ServeHTTP(rec, req)
		if rec.Code != http.StatusOK {
			t.Fatalf("POST /v1/devices = %d %s", rec.Code, rec.Body.String())
		}
		var v device.View
		if err := json.Unmarshal(rec.Body.Bytes(), &v); err != nil {
			t.Fatal(err)
		}
		return v
	}

	devA := registerDev(tokA.AccessToken, "Alice Mac", "macos", pubA)
	// Re-registering same key updates instead of duplicating.
	devA2 := registerDev(tokA.AccessToken, "Alice Mac Renamed", "macos", pubA)
	if devA2.ID != devA.ID || devA2.Name != "Alice Mac Renamed" {
		t.Fatalf("idempotent register failed: %+v vs %+v", devA, devA2)
	}
	devB := registerDev(tokB.AccessToken, "Bob PC", "windows", pubB)

	// Account B sees only Bob PC.
	listReq := httptest.NewRequestWithContext(ctx, http.MethodGet, "/v1/devices", nil)
	listReq.Header.Set("Authorization", "Bearer "+tokB.AccessToken)
	listRec := httptest.NewRecorder()
	router.ServeHTTP(listRec, listReq)
	if listRec.Code != http.StatusOK {
		t.Fatalf("GET /v1/devices for B = %d", listRec.Code)
	}
	var listBody struct {
		Devices []device.View `json:"devices"`
	}
	if err := json.Unmarshal(listRec.Body.Bytes(), &listBody); err != nil {
		t.Fatal(err)
	}
	if len(listBody.Devices) != 1 || listBody.Devices[0].ID != devB.ID {
		t.Fatalf("B devices = %+v, want only %s", listBody.Devices, devB.ID)
	}

	// Account B cannot heartbeat, offline, or delete Account A's device.
	for _, tc := range []struct{ method, path string }{
		{http.MethodPost, "/v1/devices/" + devA.ID + "/heartbeat"},
		{http.MethodPost, "/v1/devices/" + devA.ID + "/offline"},
		{http.MethodDelete, "/v1/devices/" + devA.ID},
	} {
		req := httptest.NewRequestWithContext(ctx, tc.method, tc.path, nil)
		req.Header.Set("Authorization", "Bearer "+tokB.AccessToken)
		rec := httptest.NewRecorder()
		router.ServeHTTP(rec, req)
		if rec.Code != http.StatusNotFound {
			t.Errorf("cross-account %s %s = %d, want 404", tc.method, tc.path, rec.Code)
		}
	}

	// Alice's device is still alive and online; offline marks it offline.
	if err := devSvc.Offline(ctx, tokA.User.ID, devA.ID); err != nil {
		t.Fatal(err)
	}
	devsA, err := devSvc.List(ctx, tokA.User.ID)
	if err != nil || len(devsA) != 1 || devsA[0].Online {
		t.Fatalf("after Offline devsA = %+v, err=%v", devsA, err)
	}
	if err := devSvc.Heartbeat(ctx, tokA.User.ID, devA.ID); err != nil {
		t.Fatal(err)
	}
	if err := devSvc.Heartbeat(ctx, tokB.User.ID, devA.ID); !errors.Is(err, device.ErrNotFound) {
		t.Fatalf("cross-account Heartbeat err = %v, want ErrNotFound", err)
	}
}
