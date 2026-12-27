package account_test

import (
	"context"
	"crypto/ed25519"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"net/netip"
	"os"
	"regexp"
	"testing"
	"time"

	"github.com/jackc/pgx/v5/pgxpool"

	"github.com/Qinwusui/AnkiDesk/server/internal/account"
	"github.com/Qinwusui/AnkiDesk/server/internal/auth"
	"github.com/Qinwusui/AnkiDesk/server/internal/mail"
	"github.com/Qinwusui/AnkiDesk/server/internal/presence"
	"github.com/Qinwusui/AnkiDesk/server/internal/ratelimit"
	"github.com/Qinwusui/AnkiDesk/server/internal/store"
)

type captureMailer struct {
	last mail.Message
}

func (m *captureMailer) Send(_ context.Context, msg mail.Message) error {
	m.last = msg
	return nil
}

var codeRe = regexp.MustCompile(`\b(\d{6})\b`)

func TestIntegrationAccountAuthLifecycle(t *testing.T) {
	url := os.Getenv("ANKIDESK_TEST_DATABASE_URL")
	if url == "" {
		t.Skip("ANKIDESK_TEST_DATABASE_URL is not set; use a disposable test database")
	}
	ctx := t.Context()
	if _, err := store.Migrate(ctx, url); err != nil {
		t.Fatal(err)
	}
	pool, err := pgxpool.New(ctx, url)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(pool.Close)

	_, priv, err := ed25519.GenerateKey(nil)
	if err != nil {
		t.Fatal(err)
	}
	mailer := &captureMailer{}
	svc, err := account.New(account.Config{
		Pool:     pool,
		Hasher:   auth.PasswordHasher{Time: 1, MemoryKiB: 64, Threads: 1},
		Tokens:   auth.NewTokenManager(priv, 10*time.Minute),
		Mail:     mailer,
		Limiter:  ratelimit.NewMemoryLimiter(),
		Presence: presence.NewMemoryStore(),
		Logger:   slog.New(slog.NewTextHandler(io.Discard, nil)),
	})
	if err != nil {
		t.Fatal(err)
	}

	email := fmt.Sprintf("acct-%d@example.com", time.Now().UnixNano())
	ip := netip.MustParseAddr("192.0.2.10")
	if err := svc.Register(ctx, account.RegisterInput{Email: email, Password: "password123", Locale: "zh-CN", IP: ip}); err != nil {
		t.Fatalf("Register: %v", err)
	}
	match := codeRe.FindStringSubmatch(mailer.last.Body)
	if len(match) != 2 {
		t.Fatalf("expected 6-digit code in %q", mailer.last.Body)
	}

	// Unverified login returns ErrEmailNotVerified.
	if _, err := svc.Login(ctx, email, "password123", ip); !errors.Is(err, account.ErrEmailNotVerified) {
		t.Fatalf("unverified login err = %v, want ErrEmailNotVerified", err)
	}
	// Login on unverified account re-issued a fresh code.
	code := codeRe.FindStringSubmatch(mailer.last.Body)[1]

	toks, err := svc.VerifyEmail(ctx, email, code, ip)
	if err != nil {
		t.Fatalf("VerifyEmail: %v", err)
	}
	user, err := svc.Authenticate(ctx, toks.AccessToken)
	if err != nil || !user.EmailVerified {
		t.Fatalf("Authenticate = (%+v, %v)", user, err)
	}

	// Wrong password fails.
	if _, err := svc.Login(ctx, email, "wrongpassword", ip); !errors.Is(err, account.ErrInvalidCredentials) {
		t.Fatalf("wrong password err = %v, want ErrInvalidCredentials", err)
	}

	loginToks, err := svc.Login(ctx, email, "password123", ip)
	if err != nil {
		t.Fatalf("Login: %v", err)
	}

	rotatedToks, err := svc.Refresh(ctx, loginToks.RefreshToken, ip)
	if err != nil {
		t.Fatalf("Refresh: %v", err)
	}
	// Replaying the already-rotated refresh token must fail AND revoke the family!
	if _, err := svc.Refresh(ctx, loginToks.RefreshToken, ip); !errors.Is(err, account.ErrInvalidToken) {
		t.Fatalf("replayed Refresh err = %v, want ErrInvalidToken", err)
	}
	if _, err := svc.Refresh(ctx, rotatedToks.RefreshToken, ip); !errors.Is(err, account.ErrInvalidToken) {
		t.Fatalf("rotated token after family revocation err = %v, want ErrInvalidToken", err)
	}

	// Fresh login + Logout revokes refresh token.
	fresh, err := svc.Login(ctx, email, "password123", ip)
	if err != nil {
		t.Fatal(err)
	}
	if err := svc.Logout(ctx, fresh.RefreshToken); err != nil {
		t.Fatal(err)
	}
	if _, err := svc.Refresh(ctx, fresh.RefreshToken, ip); !errors.Is(err, account.ErrInvalidToken) {
		t.Fatalf("Refresh after Logout err = %v, want ErrInvalidToken", err)
	}
}
