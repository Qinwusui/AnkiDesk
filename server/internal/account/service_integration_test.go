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
	"strings"
	"testing"
	"time"

	"github.com/jackc/pgx/v5/pgxpool"

	"github.com/Qinwusui/AnkiDesk/server/internal/account"
	"github.com/Qinwusui/AnkiDesk/server/internal/auth"
	"github.com/Qinwusui/AnkiDesk/server/internal/mail"
	"github.com/Qinwusui/AnkiDesk/server/internal/presence"

	"github.com/Qinwusui/AnkiDesk/server/internal/store"
)

type captureMailer struct {
	last  mail.Message
	count int
}

func (m *captureMailer) Send(_ context.Context, msg mail.Message) error {
	m.last = msg
	m.count++
	return nil
}

var codeRe = regexp.MustCompile(`\b(\d{6})\b`)

func TestIntegrationAccountAuthLifecycle(t *testing.T) {
	url := os.Getenv("ANKIDESK_TEST_DATABASE_URL")
	if url == "" {
		t.Skip("ANKIDESK_TEST_DATABASE_URL is not set; run scripts/test-integration.sh")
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
	limiter := newMailTestLimiter()
	svc, err := account.New(account.Config{
		Pool:     pool,
		Hasher:   auth.PasswordHasher{Time: 1, MemoryKiB: 64, Threads: 1},
		Tokens:   auth.NewTokenManager(priv, 10*time.Minute),
		Mail:     mailer,
		Limiter:  limiter,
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
	// An immediate login must not reissue or invalidate the original email code.
	if mailer.count != 1 {
		t.Fatal("unverified login ignored verification cooldown")
	}
	code := match[1]

	toks, err := svc.VerifyEmail(ctx, email, code, ip)
	if err != nil {
		t.Fatalf("VerifyEmail: %v", err)
	}
	user, err := svc.Authenticate(ctx, toks.AccessToken)
	if err != nil || !user.EmailVerified {
		t.Fatalf("Authenticate = (%+v, %v)", user, err)
	}

	// Re-registering an already-verified email returns ErrEmailAlreadyRegistered without sending mail.
	sentBefore := mailer.count
	if err := svc.Register(ctx, account.RegisterInput{Email: email, Password: "password123", Locale: "zh-CN", IP: ip}); !errors.Is(err, account.ErrEmailAlreadyRegistered) {
		t.Fatalf("re-register verified email err = %v, want ErrEmailAlreadyRegistered", err)
	}
	if mailer.count != sentBefore {
		t.Fatalf("re-register verified email sent %d mails, want 0", mailer.count-sentBefore)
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

	var removed string
	svc.SetOnDeviceDeleted(func(uid, did string) {
		if uid != user.ID {
			t.Error("other user")
		}
		removed = did
	})
	var deviceID string
	err = pool.QueryRow(ctx, `INSERT INTO devices(user_id,name,platform,public_key) VALUES($1,'test','android',decode(repeat('a4',32),'hex')) RETURNING id::text`, user.ID).Scan(&deviceID)
	if err != nil {
		t.Fatal(err)
	}
	for _, stmt := range []string{
		`INSERT INTO relay_budget_allowlist(account_id,user_id)VALUES('erase',$1)`,
		`INSERT INTO relay_budget_sessions(token,account_id,session_id,user_id,period_start,mode,reserved_at,deadline)VALUES(uuidv7(),'erase',$1::uuid::text,$1,now(),'normal',now(),now()+interval '60 seconds')`,
		`INSERT INTO relay_budget_credentials(account_id,username,token,created_at,expires_at,next_attempt_at) SELECT 'erase',user_id::text,token,now(),now()+interval '60 seconds',now() FROM relay_budget_sessions WHERE user_id=$1`,
	} {
		if _, err = pool.Exec(ctx, stmt, user.ID); err != nil {
			t.Fatal(err)
		}
	}
	if err = svc.RequestDeletion(ctx, email, "wrong", "", ip); !errors.Is(err, account.ErrInvalidCredentials) {
		t.Fatal(err)
	}
	request := func() string {
		if err := svc.RequestDeletion(ctx, email, "password123", "", ip); err != nil {
			t.Fatal(err)
		}
		parts := strings.Split(mailer.last.Body, "\n")
		return parts[len(parts)-1]
	}
	old := request()
	requireLimited(t, svc.RequestDeletion(ctx, email, "password123", "", ip))
	limiter.minute++
	proof := request()
	for _, bad := range []string{old, code, ""} {
		if err = svc.ConfirmDeletion(ctx, email, bad, ip); !errors.Is(err, account.ErrInvalidCode) {
			t.Fatal(err)
		}
	}
	if err = svc.ConfirmDeletion(ctx, "someone@example.com", proof, ip); !errors.Is(err, account.ErrInvalidCode) {
		t.Fatal(err)
	}
	if err = svc.ConfirmDeletion(ctx, email, proof, ip); err != nil {
		t.Fatal(err)
	}
	if removed != deviceID {
		t.Fatal("device not disconnected")
	}
	if err = svc.ConfirmDeletion(ctx, email, proof, ip); !errors.Is(err, account.ErrInvalidCode) {
		t.Fatal(err)
	}
	if _, err = svc.Authenticate(ctx, toks.AccessToken); !errors.Is(err, account.ErrInvalidToken) {
		t.Fatal(err)
	}
	if _, err = svc.Refresh(ctx, toks.RefreshToken, ip); !errors.Is(err, account.ErrInvalidToken) {
		t.Fatal(err)
	}
	var revoked bool
	if err = pool.QueryRow(ctx, `SELECT token IS NULL AND queued_at IS NOT NULL FROM relay_budget_credentials WHERE account_id='erase' AND username=$1`, user.ID).Scan(&revoked); err != nil || !revoked {
		t.Fatalf("revocation not queued: %v", err)
	}
	for _, table := range []string{"devices", "refresh_tokens", "email_tokens", "account_deletion_requests", "audit_events", "relay_budget_sessions", "relay_budget_allowlist"} {
		var count int
		if err = pool.QueryRow(ctx, "SELECT count(*) FROM "+table+" WHERE user_id=$1", user.ID).Scan(&count); err != nil || count != 0 {
			t.Errorf("%s retains data: %v", table, err)
		}
	}
}
