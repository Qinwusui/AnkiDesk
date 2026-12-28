package account_test

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"errors"
	"fmt"
	"log/slog"
	"net/netip"
	"os"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/Qinwusui/AnkiDesk/server/internal/account"
	"github.com/Qinwusui/AnkiDesk/server/internal/auth"
	"github.com/Qinwusui/AnkiDesk/server/internal/mail"
	"github.com/Qinwusui/AnkiDesk/server/internal/ratelimit"
	"github.com/google/uuid"
	"github.com/redis/go-redis/v9"
)

// Exercise resends a minute apart without resetting the longer hourly mail,
// per-address verification or per-IP budgets. Only the two cooldown clocks move.
type mailTestLimiter struct {
	ratelimit.Limiter
	minute int
}

func newMailTestLimiter() *mailTestLimiter {
	return &mailTestLimiter{Limiter: ratelimit.NewMemoryLimiter()}
}

func (l *mailTestLimiter) Allow(ctx context.Context, key string, limit int, window time.Duration) (ratelimit.Decision, error) {
	if strings.HasPrefix(key, "verify-cooldown:") || strings.HasPrefix(key, "delete-cooldown:") {
		key = fmt.Sprintf("%d:%s", l.minute, key)
	}
	return l.Limiter.Allow(ctx, key, limit, window)
}

type verificationMailer struct {
	mu       sync.Mutex
	messages []mail.Message
	err      error
}

func (m *verificationMailer) Send(_ context.Context, msg mail.Message) error {
	m.mu.Lock()
	defer m.mu.Unlock()
	m.messages = append(m.messages, msg)
	return m.err
}
func (m *verificationMailer) count() int { m.mu.Lock(); defer m.mu.Unlock(); return len(m.messages) }
func (m *verificationMailer) latest() mail.Message {
	m.mu.Lock()
	defer m.mu.Unlock()
	return m.messages[len(m.messages)-1]
}
func (m *verificationMailer) code(t *testing.T) string {
	t.Helper()
	match := codeRe.FindStringSubmatch(m.latest().Body)
	if len(match) != 2 {
		t.Fatal("verification email has no six-digit code")
	}
	return match[1]
}
func verificationService(t *testing.T, f *deletionFixture, m mail.Sender, limiter ratelimit.Limiter, logger *slog.Logger) *account.Service {
	t.Helper()
	_, priv, err := ed25519.GenerateKey(nil)
	if err != nil {
		t.Fatal(err)
	}
	svc, err := account.New(account.Config{Pool: f.pool, Hasher: auth.PasswordHasher{Time: 1, MemoryKiB: 64, Threads: 1}, Tokens: auth.NewTokenManager(priv, 10*time.Minute), Mail: m, Limiter: limiter, Presence: f.pres, Logger: logger})
	if err != nil {
		t.Fatal(err)
	}
	return svc
}
func abuseIP(i int) netip.Addr { return netip.AddrFrom4([4]byte{198, 51, 100, byte(i)}) }
func emailVariant(email string, i int) string {
	if i%2 == 0 {
		return "  " + strings.ToUpper(email) + "  "
	}
	return email
}
func requireLimited(t *testing.T, err error) {
	t.Helper()
	var limited *account.RateLimitError
	if !errors.As(err, &limited) || limited.RetryAfter <= 0 {
		t.Fatalf("expected rate limit with retry interval, got %v", err)
	}
}

func TestIntegrationRegistrationEmailBudgetIndependentOfAccountState(t *testing.T) {
	for _, state := range []string{"missing", "unverified", "verified", "disabled"} {
		t.Run(state, func(t *testing.T) {
			f := deletionScratch(t)
			switch state {
			case "missing":
				f.email = uuid.NewString() + "@example.com"
			case "unverified":
				f.exec(`UPDATE users SET email_verified_at=NULL WHERE id=$1`, f.user)
			case "disabled":
				f.exec(`UPDATE users SET disabled_at=now() WHERE id=$1`, f.user)
			}
			m := &verificationMailer{}
			limiter := newMailTestLimiter()
			svc := verificationService(t, f, m, limiter, nil)
			var expected error
			if state == "verified" || state == "disabled" {
				expected = account.ErrEmailAlreadyRegistered
			}
			for i := 1; i <= 5; i++ {
				limiter.minute++
				if err := svc.Register(f.ctx, account.RegisterInput{Email: emailVariant(f.email, i), Password: "password123", IP: abuseIP(i)}); !errors.Is(err, expected) {
					t.Fatal(err)
				}
			}
			limiter.minute++
			requireLimited(t, svc.Register(f.ctx, account.RegisterInput{Email: emailVariant(f.email, 6), Password: "password123", IP: abuseIP(6)}))
			want := 5
			if state == "verified" || state == "disabled" {
				want = 0
			}
			if m.count() != want {
				t.Fatalf("sent %d messages, want %d", m.count(), want)
			}
		})
	}
}
func TestIntegrationRegistrationIPBudgetStillApplies(t *testing.T) {
	f := deletionScratch(t)
	m := &verificationMailer{}
	svc := verificationService(t, f, m, ratelimit.NewMemoryLimiter(), nil)
	for i := 0; i < 6; i++ {
		err := svc.Register(f.ctx, account.RegisterInput{Email: uuid.NewString() + "@example.com", Password: "password123", IP: f.ip})
		if i < 5 {
			if err != nil {
				t.Fatal(err)
			}
		} else {
			requireLimited(t, err)
		}
	}
	if m.count() != 5 {
		t.Fatalf("IP budget sent %d emails", m.count())
	}
}
func TestIntegrationVerificationMailBudgetSharedWithUnverifiedLogin(t *testing.T) {
	f := deletionScratch(t)
	f.exec(`UPDATE users SET email_verified_at=NULL WHERE id=$1`, f.user)
	m := &verificationMailer{}
	limiter := newMailTestLimiter()
	svc := verificationService(t, f, m, limiter, nil)
	if err := svc.Register(f.ctx, account.RegisterInput{Email: f.email, Password: "password123", IP: abuseIP(1)}); err != nil {
		t.Fatal(err)
	}
	for i := 2; i <= 8; i++ {
		limiter.minute++
		if _, err := svc.Login(f.ctx, emailVariant(f.email, i), "password123", abuseIP(i)); !errors.Is(err, account.ErrEmailNotVerified) {
			t.Fatal(err)
		}
	}
	if m.count() != 5 {
		t.Fatalf("shared budget sent %d emails, want 5", m.count())
	}
	code := m.code(t)
	requireLimited(t, svc.Register(f.ctx, account.RegisterInput{Email: strings.ToUpper(f.email), Password: "password123", IP: abuseIP(9)}))
	if m.count() != 5 {
		t.Fatal("limited resend sent mail")
	}
	if _, err := svc.VerifyEmail(f.ctx, f.email, code, abuseIP(10)); err != nil {
		t.Fatalf("limited resend invalidated prior code: %v", err)
	}
	// A saturated mail budget does not block normal login, logout, or deletion.
	for i := 11; i <= 16; i++ {
		tokens, err := svc.Login(f.ctx, emailVariant(f.email, i), "password123", abuseIP(i))
		if err != nil {
			t.Fatal(err)
		}
		if err = svc.Logout(f.ctx, tokens.RefreshToken); err != nil {
			t.Fatal(err)
		}
		if _, err = svc.Refresh(f.ctx, tokens.RefreshToken, abuseIP(i)); !errors.Is(err, account.ErrInvalidToken) {
			t.Fatal(err)
		}
	}
	if err := svc.RequestDeletion(f.ctx, f.email, "password123", "", abuseIP(17)); err != nil {
		t.Fatal(err)
	}
	parts := strings.Split(m.latest().Body, "\n")
	proof := parts[len(parts)-1]
	if err := svc.ConfirmDeletion(f.ctx, f.email, proof, abuseIP(18)); err != nil {
		t.Fatal(err)
	}
}
func TestIntegrationVerificationAttemptsSurviveResendsAndIPChanges(t *testing.T) {
	f := deletionScratch(t)
	f.exec(`UPDATE users SET email_verified_at=NULL WHERE id=$1`, f.user)
	m := &verificationMailer{}
	limiter := newMailTestLimiter()
	svc := verificationService(t, f, m, limiter, nil)
	if err := svc.Register(f.ctx, account.RegisterInput{Email: f.email, Password: "password123", IP: abuseIP(1)}); err != nil {
		t.Fatal(err)
	}
	for i := 1; i <= 10; i++ {
		if i == 5 {
			limiter.minute++
			if err := svc.Register(f.ctx, account.RegisterInput{Email: strings.ToUpper(f.email), Password: "password123", IP: abuseIP(21)}); err != nil {
				t.Fatal(err)
			}
		}
		if i == 8 {
			limiter.minute++
			if _, err := svc.Login(f.ctx, f.email, "password123", abuseIP(22)); !errors.Is(err, account.ErrEmailNotVerified) {
				t.Fatal(err)
			}
		}
		wrong := "000000"
		if m.code(t) == wrong {
			wrong = "111111"
		}
		if i == 2 {
			wrong = "１２３４５６"
		}
		if i == 3 {
			wrong = "12345"
		}
		if i == 4 {
			wrong = ""
		}
		if _, err := svc.VerifyEmail(f.ctx, emailVariant(f.email, i), wrong, abuseIP(i)); !errors.Is(err, account.ErrInvalidCode) {
			t.Fatalf("attempt %d: %v", i, err)
		}
	}
	_, err := svc.VerifyEmail(f.ctx, strings.ToUpper(f.email), m.code(t), abuseIP(30))
	requireLimited(t, err)
	f.count(1, `SELECT count(*) FROM users WHERE id=$1 AND email_verified_at IS NULL`, f.user)
	f.count(0, `SELECT count(*) FROM refresh_tokens WHERE user_id=$1`, f.user)
}
func TestIntegrationVerificationLimitsDoNotRevealAccountState(t *testing.T) {
	for _, state := range []string{"missing", "unverified", "verified", "disabled"} {
		t.Run(state, func(t *testing.T) {
			f := deletionScratch(t)
			switch state {
			case "missing":
				f.email = uuid.NewString() + "@example.com"
			case "unverified":
				f.exec(`UPDATE users SET email_verified_at=NULL WHERE id=$1`, f.user)
			case "disabled":
				f.exec(`UPDATE users SET disabled_at=now() WHERE id=$1`, f.user)
			}
			svc := verificationService(t, f, &verificationMailer{}, ratelimit.NewMemoryLimiter(), nil)
			for i := 1; i <= 10; i++ {
				if _, err := svc.VerifyEmail(f.ctx, emailVariant(f.email, i), "123456", abuseIP(i)); !errors.Is(err, account.ErrInvalidCode) {
					t.Fatalf("attempt %d: %v", i, err)
				}
			}
			_, err := svc.VerifyEmail(f.ctx, emailVariant(f.email, 11), "123456", abuseIP(11))
			requireLimited(t, err)
		})
	}
}
func TestIntegrationVerificationIPBudgetAcrossEmails(t *testing.T) {
	f := deletionScratch(t)
	svc := verificationService(t, f, &verificationMailer{}, ratelimit.NewMemoryLimiter(), nil)
	for i := 0; i < 11; i++ {
		_, err := svc.VerifyEmail(f.ctx, uuid.NewString()+"@example.com", "123456", f.ip)
		if i < 10 {
			if !errors.Is(err, account.ErrInvalidCode) {
				t.Fatal(err)
			}
		} else {
			requireLimited(t, err)
		}
	}
}
func TestIntegrationVerificationMailFailureIsBoundedAndRedacted(t *testing.T) {
	f := deletionScratch(t)
	f.exec(`UPDATE users SET email_verified_at=NULL WHERE id=$1`, f.user)
	var logs bytes.Buffer
	m := &verificationMailer{err: fmt.Errorf("SMTP error for %s password123 secret-token-123456", f.email)}
	limiter := newMailTestLimiter()
	svc := verificationService(t, f, m, limiter, slog.New(slog.NewTextHandler(&logs, nil)))
	err := svc.Register(f.ctx, account.RegisterInput{Email: f.email, Password: "password123", IP: abuseIP(1)})
	if err == nil {
		t.Fatal("expected mail failure")
	}
	if strings.Contains(err.Error(), f.email) || strings.Contains(err.Error(), "secret-token") {
		t.Fatal("SMTP details escaped through service error")
	}
	for i := 2; i <= 8; i++ {
		limiter.minute++
		if _, err := svc.Login(f.ctx, emailVariant(f.email, i), "password123", abuseIP(i)); !errors.Is(err, account.ErrEmailNotVerified) {
			t.Fatal(err)
		}
	}
	requireLimited(t, svc.Register(f.ctx, account.RegisterInput{Email: f.email, Password: "password123", IP: abuseIP(9)}))
	if m.count() != 5 {
		t.Fatalf("failed SMTP attempts=%d, want 5", m.count())
	}
	for _, secret := range []string{f.email, "password123", "secret-token", m.code(t)} {
		if strings.Contains(logs.String(), secret) {
			t.Fatal("sensitive SMTP details in logs")
		}
	}
}

func TestIntegrationConcurrentRegistrationBudgetAcrossServices(t *testing.T) {
	url := os.Getenv("ANKIDESK_TEST_REDIS_URL")
	if url == "" {
		t.Skip("requires isolated Redis")
	}
	opts, err := redis.ParseURL(url)
	if err != nil {
		t.Fatal(err)
	}
	client := redis.NewClient(opts)
	defer client.Close()
	f := deletionScratch(t)
	m := &verificationMailer{}
	// Separate service instances use the existing Redis limiter, without any
	// process-local counters or a paid external anti-abuse service.
	services := []*account.Service{
		verificationService(t, f, m, ratelimit.NewRedisLimiter(client), nil),
		verificationService(t, f, m, ratelimit.NewRedisLimiter(client), nil),
	}
	const attempts = 20
	results := make(chan error, attempts)
	start := make(chan struct{})
	for i := 0; i < attempts; i++ {
		go func(i int) {
			<-start
			results <- services[i%2].Register(f.ctx, account.RegisterInput{Email: emailVariant(f.email, i), Password: "password123", IP: abuseIP(100 + i)})
		}(i)
	}
	close(start)
	accepted := 0
	for i := 0; i < attempts; i++ {
		if err := <-results; errors.Is(err, account.ErrEmailAlreadyRegistered) {
			accepted++
		} else {
			requireLimited(t, err)
		}
	}
	if accepted != 5 {
		t.Fatalf("accepted %d concurrent attempts, want 5", accepted)
	}
	if m.count() != 0 {
		t.Fatal("verified account received registration mail")
	}
}
