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
	"strings"
	"testing"
	"time"

	"github.com/Qinwusui/AnkiDesk/server/internal/account"
	"github.com/Qinwusui/AnkiDesk/server/internal/auth"
	"github.com/Qinwusui/AnkiDesk/server/internal/device"
	"github.com/Qinwusui/AnkiDesk/server/internal/mail"
	"github.com/Qinwusui/AnkiDesk/server/internal/presence"
	"github.com/Qinwusui/AnkiDesk/server/internal/ratelimit"
	"github.com/Qinwusui/AnkiDesk/server/internal/signal"
	"github.com/Qinwusui/AnkiDesk/server/internal/store"
	"github.com/google/uuid"
	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgxpool"
)

type deletionFixture struct {
	t                *testing.T
	ctx              context.Context
	pool             *pgxpool.Pool
	svc              *account.Service
	limiter          *mailTestLimiter
	mail             *captureMailer
	pres             presence.Store
	user, email, app string
	ip               netip.Addr
}

func deletionScratch(t *testing.T) *deletionFixture {
	t.Helper()
	url := os.Getenv("ANKIDESK_TEST_DATABASE_URL")
	if url == "" {
		t.Skip("requires isolated ANKIDESK_TEST_DATABASE_URL")
	}
	ctx, cancel := context.WithTimeout(t.Context(), 20*time.Second)
	t.Cleanup(cancel)
	if _, err := store.Migrate(ctx, url); err != nil {
		t.Fatal(err)
	}
	cfg, err := pgxpool.ParseConfig(url)
	if err != nil {
		t.Fatal(err)
	}
	app := "deletion-" + uuid.NewString()
	cfg.ConnConfig.RuntimeParams["application_name"] = app
	cfg.MaxConns = 10
	pool, err := pgxpool.NewWithConfig(ctx, cfg)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(pool.Close)
	_, priv, err := ed25519.GenerateKey(nil)
	if err != nil {
		t.Fatal(err)
	}
	m := &captureMailer{}
	f := &deletionFixture{t: t, ctx: ctx, pool: pool, mail: m, pres: presence.NewMemoryStore(), user: uuid.NewString(), app: app, ip: netip.MustParseAddr("192.0.2.55")}
	f.email = f.user + "@example.com"
	hasher := auth.PasswordHasher{Time: 1, MemoryKiB: 64, Threads: 1}
	hash, err := hasher.Hash("password123")
	if err != nil {
		t.Fatal(err)
	}
	f.exec(`INSERT INTO users(id,email,password_hash,email_verified_at) VALUES($1,$2,$3,now())`, f.user, f.email, hash)
	f.limiter = newMailTestLimiter()
	f.svc, err = account.New(account.Config{Pool: pool, Hasher: hasher, Tokens: auth.NewTokenManager(priv, 10*time.Minute), Mail: m, Limiter: f.limiter, Presence: f.pres, Logger: slog.New(slog.NewTextHandler(io.Discard, nil))})
	if err != nil {
		t.Fatal(err)
	}
	return f
}
func (f *deletionFixture) exec(sql string, args ...any) {
	f.t.Helper()
	if _, err := f.pool.Exec(f.ctx, sql, args...); err != nil {
		f.t.Fatal(err)
	}
}
func (f *deletionFixture) proof() string {
	f.t.Helper()
	if err := f.svc.RequestDeletion(f.ctx, f.email, "password123", "", f.ip); err != nil {
		f.t.Fatal(err)
	}
	parts := strings.Split(f.mail.last.Body, "\n")
	return parts[len(parts)-1]
}
func (f *deletionFixture) count(want int, sql string, args ...any) {
	f.t.Helper()
	var got int
	if err := f.pool.QueryRow(f.ctx, sql, args...).Scan(&got); err != nil || got != want {
		f.t.Fatalf("%s: count=%d want=%d err=%v", sql, got, want, err)
	}
}
func (f *deletionFixture) device(user string) string {
	f.t.Helper()
	id := uuid.NewString()
	f.exec(`INSERT INTO devices(id,user_id,name,platform,public_key)VALUES($1,$2,'test','android',decode(repeat('a4',32),'hex'))`, id, user)
	return id
}
func (f *deletionFixture) waitBlocked(n int) {
	f.t.Helper()
	deadline := time.Now().Add(5 * time.Second)
	for time.Now().Before(deadline) {
		var got int
		if err := f.pool.QueryRow(f.ctx, `SELECT count(*) FROM pg_stat_activity WHERE application_name=$1 AND wait_event_type='Lock'`, f.app).Scan(&got); err != nil {
			f.t.Fatal(err)
		}
		if got >= n {
			return
		}
		time.Sleep(5 * time.Millisecond)
	}
	f.t.Fatalf("expected %d blocked operations", n)
}
func (f *deletionFixture) lockUser() pgx.Tx {
	f.t.Helper()
	tx, err := f.pool.Begin(f.ctx)
	if err != nil {
		f.t.Fatal(err)
	}
	f.t.Cleanup(func() { _ = tx.Rollback(context.Background()) })
	if _, err = tx.Exec(f.ctx, `SELECT id FROM users WHERE id=$1 FOR UPDATE`, f.user); err != nil {
		f.t.Fatal(err)
	}
	return tx
}

func TestIntegrationDeletionCrossAccountCleanup(t *testing.T) {
	f := deletionScratch(t)
	other := uuid.NewString()
	f.exec(`INSERT INTO users(id,email,email_verified_at)VALUES($1,$2,now())`, other, other+"@example.com")
	host, controller, unrelatedHost := f.device(f.user), f.device(other), f.device(other)
	sid, unrelated := uuid.NewString(), uuid.NewString()
	f.exec(`INSERT INTO connect_sessions(id,user_id,controller_device_id,host_device_id)VALUES($1,$2,$3,$4),($5,$2,$3,$6)`, sid, other, controller, host, unrelated, unrelatedHost)
	ledger := signal.NewPGStore(f.pool)
	for _, row := range []struct{ sid, host string }{{sid, host}, {unrelated, unrelatedHost}} {
		if err := ledger.Audit(f.ctx, other, controller, "session_requested", map[string]any{"session_id": row.sid, "host_device_id": row.host}); err != nil {
			t.Fatal(err)
		}
		f.exec(`INSERT INTO relay_budget_sessions(token,account_id,session_id,user_id,period_start,mode,reserved_at,deadline)VALUES(uuidv7(),$1,$2,$3,now(),'normal',now(),now()+interval '1 hour')`, f.app, row.sid, other)
		f.exec(`INSERT INTO relay_budget_credentials(account_id,username,token,created_at,expires_at,next_attempt_at)SELECT account_id,session_id,token,now(),now()+interval '1 hour',now() FROM relay_budget_sessions WHERE session_id=$1`, row.sid)
	}
	f.exec(`INSERT INTO audit_events(user_id,device_id,type,meta)VALUES($1,$2,'session_auth_failure',jsonb_build_object('session_id',$3::text))`, other, host, sid)
	f.exec(`INSERT INTO audit_events(user_id,device_id,type,meta)VALUES($1,$2,'session_auth_failure',jsonb_build_object('session_id',$3::text))`, other, controller, sid)
	f.exec(`INSERT INTO user_identities(user_id,provider,subject)VALUES($1,'google',$2)`, f.user, f.user)
	f.exec(`INSERT INTO totp_recovery_codes(user_id,code_hash)VALUES($1,'hash')`, f.user)
	f.exec(`INSERT INTO email_tokens(user_id,purpose,token_hash,expires_at)VALUES($1,'reset_password','hash',now()+interval '1 hour')`, f.user)
	f.exec(`INSERT INTO relay_budget_audit(account_id,request_id,actor,action,user_id,reason,result,before_state,after_state,created_at)VALUES($1,uuidv7(),'test','add',$2,'test','ok','{}','{}',now())`, f.app, f.user)
	toks, err := f.svc.Login(f.ctx, f.email, "password123", f.ip)
	if err != nil {
		t.Fatal(err)
	}
	if err = f.pres.MarkOnline(f.ctx, host, time.Hour); err != nil {
		t.Fatal(err)
	}
	notified := false
	f.svc.SetOnDeviceDeleted(func(uid, did string) { notified = uid == f.user && did == host })
	proof := f.proof()
	// A cross-account audit already in flight must finish before deletion's
	// cleanup snapshot, and a writer arriving after commit must be skipped.
	tx, err := f.pool.Begin(f.ctx)
	if err != nil {
		t.Fatal(err)
	}
	defer tx.Rollback(context.Background())
	if _, err = tx.Exec(f.ctx, `SELECT id FROM connect_sessions WHERE id=$1 FOR UPDATE`, sid); err != nil {
		t.Fatal(err)
	}
	audited, deleted := make(chan error, 1), make(chan error, 1)
	go func() {
		audited <- ledger.Audit(f.ctx, other, controller, "session_requested", map[string]any{"session_id": sid, "host_device_id": host})
	}()
	f.waitBlocked(1)
	go func() { deleted <- f.svc.ConfirmDeletion(f.ctx, f.email, proof, f.ip) }()
	f.waitBlocked(2)
	if err = tx.Commit(f.ctx); err != nil {
		t.Fatal(err)
	}
	if err = <-audited; err != nil {
		t.Fatal(err)
	}
	if err = <-deleted; err != nil {
		t.Fatal(err)
	}
	if !notified {
		t.Fatal("missing deletion notification")
	}
	if online, err := f.pres.IsOnline(f.ctx, host); err != nil || online {
		t.Fatalf("presence survived: %v", err)
	}
	if _, err = f.svc.Authenticate(f.ctx, toks.AccessToken); !errors.Is(err, account.ErrInvalidToken) {
		t.Fatal(err)
	}
	if _, err = f.svc.Refresh(f.ctx, toks.RefreshToken, f.ip); !errors.Is(err, account.ErrInvalidToken) {
		t.Fatal(err)
	}
	for _, table := range []string{"devices", "refresh_tokens", "email_tokens", "account_deletion_requests", "user_identities", "totp_recovery_codes", "relay_budget_audit"} {
		f.count(0, "SELECT count(*) FROM "+table+" WHERE user_id=$1", f.user)
	}
	f.count(0, `SELECT count(*) FROM connect_sessions WHERE id=$1`, sid)
	f.count(0, `SELECT count(*) FROM relay_budget_sessions WHERE session_id=$1`, sid)
	f.count(1, `SELECT count(*) FROM relay_budget_credentials WHERE account_id=$1 AND username=$2 AND token IS NULL AND queued_at IS NOT NULL`, f.app, sid)
	f.count(0, `SELECT count(*) FROM audit_events WHERE meta->>'session_id'=$1 OR device_id=$2`, sid, host)
	// A signal handler that was delayed until after commit must not recreate it.
	if err = ledger.Audit(f.ctx, other, controller, "session_requested", map[string]any{"session_id": sid, "host_device_id": host}); err != nil {
		t.Fatal(err)
	}
	f.count(0, `SELECT count(*) FROM audit_events WHERE meta->>'session_id'=$1`, sid)
	f.count(1, `SELECT count(*) FROM users WHERE id=$1`, other)
	f.count(1, `SELECT count(*) FROM connect_sessions WHERE id=$1`, unrelated)
	f.count(1, `SELECT count(*) FROM relay_budget_sessions WHERE session_id=$1 AND closed_at IS NULL`, unrelated)
	f.count(1, `SELECT count(*) FROM relay_budget_credentials WHERE account_id=$1 AND username=$2 AND token IS NOT NULL AND queued_at IS NULL`, f.app, unrelated)
	f.count(1, `SELECT count(*) FROM audit_events WHERE meta->>'session_id'=$1`, unrelated)
}

func TestIntegrationDeletionExpiryAfterLockWait(t *testing.T) {
	f := deletionScratch(t)
	proof := f.proof()
	f.exec(`UPDATE account_deletion_requests SET expires_at=clock_timestamp()+interval '200 milliseconds' WHERE user_id=$1`, f.user)
	tx := f.lockUser()
	done := make(chan error, 1)
	go func() { done <- f.svc.ConfirmDeletion(f.ctx, f.email, proof, f.ip) }()
	f.waitBlocked(1)
	for {
		var expired bool
		if err := f.pool.QueryRow(f.ctx, `SELECT expires_at<=clock_timestamp() FROM account_deletion_requests WHERE user_id=$1`, f.user).Scan(&expired); err != nil {
			t.Fatal(err)
		}
		if expired {
			break
		}
		time.Sleep(5 * time.Millisecond)
	}
	if err := tx.Commit(f.ctx); err != nil {
		t.Fatal(err)
	}
	if err := <-done; !errors.Is(err, account.ErrInvalidCode) {
		t.Fatalf("expired proof: %v", err)
	}
	f.count(1, `SELECT count(*) FROM users WHERE id=$1`, f.user)
}

func TestIntegrationDeletionBeforeConcurrentSessionIssuance(t *testing.T) {
	f := deletionScratch(t)
	proof := f.proof()
	f.limiter.minute++ // Allow the competing request to reach the row lock.
	toks, err := f.svc.Login(f.ctx, f.email, "password123", f.ip)
	if err != nil {
		t.Fatal(err)
	}
	tx := f.lockUser()
	deleted, login, refresh, request := make(chan error, 1), make(chan error, 1), make(chan error, 1), make(chan error, 1)
	duplicate := make(chan error, 1)
	go func() { deleted <- f.svc.ConfirmDeletion(f.ctx, f.email, proof, f.ip) }()
	f.waitBlocked(1)
	go func() { _, err := f.svc.Login(f.ctx, f.email, "password123", f.ip); login <- err }()
	go func() { _, err := f.svc.Refresh(f.ctx, toks.RefreshToken, f.ip); refresh <- err }()
	go func() { request <- f.svc.RequestDeletion(f.ctx, f.email, "password123", "", f.ip) }()
	go func() { duplicate <- f.svc.ConfirmDeletion(f.ctx, f.email, proof, f.ip) }()
	f.waitBlocked(5)
	if err = tx.Commit(f.ctx); err != nil {
		t.Fatal(err)
	}
	if err = <-deleted; err != nil {
		t.Fatalf("delete: %v", err)
	}
	for _, result := range []struct {
		name string
		ch   chan error
		want error
	}{{"login", login, account.ErrInvalidCredentials}, {"refresh", refresh, account.ErrInvalidToken}, {"request", request, account.ErrInvalidCredentials}} {
		if err = <-result.ch; !errors.Is(err, result.want) {
			t.Errorf("%s: %v", result.name, err)
		}
	}
	if err = <-duplicate; !errors.Is(err, account.ErrInvalidCode) {
		t.Fatalf("concurrent duplicate: %v", err)
	}
	f.count(0, `SELECT count(*) FROM refresh_tokens WHERE user_id=$1`, f.user)
	if err = f.svc.ConfirmDeletion(f.ctx, f.email, proof, f.ip); !errors.Is(err, account.ErrInvalidCode) {
		t.Fatal(err)
	}
}

// A canceled SMTP attempt must still remove its proof, without deleting a newer one.
type cancelDeletionMailer struct{ cancel context.CancelFunc }

func (m cancelDeletionMailer) Send(context.Context, mail.Message) error {
	m.cancel()
	return fmt.Errorf("delivery failed")
}
func TestIntegrationDeletionMailRestrictionsAndFailure(t *testing.T) {
	f := deletionScratch(t)
	_, priv, _ := ed25519.GenerateKey(nil)
	for _, sender := range []mail.Sender{nil, mail.LogSender{Logger: slog.New(slog.NewTextHandler(io.Discard, nil))}, &mail.LogSender{}} {
		svc, err := account.New(account.Config{Pool: f.pool, Hasher: auth.PasswordHasher{Time: 1, MemoryKiB: 64, Threads: 1}, Tokens: auth.NewTokenManager(priv, time.Minute), Mail: sender, Limiter: ratelimit.NewMemoryLimiter()})
		if err != nil {
			t.Fatal(err)
		}
		if err = svc.RequestDeletion(f.ctx, f.email, "password123", "", f.ip); err == nil {
			t.Fatal("deletion accepted without SMTP")
		}
	}
	f.count(0, `SELECT count(*) FROM account_deletion_requests WHERE user_id=$1`, f.user)
	ctx, cancel := context.WithCancel(f.ctx)
	defer cancel()
	svc, err := account.New(account.Config{Pool: f.pool, Hasher: auth.PasswordHasher{Time: 1, MemoryKiB: 64, Threads: 1}, Tokens: auth.NewTokenManager(priv, time.Minute), Mail: cancelDeletionMailer{cancel}, Limiter: ratelimit.NewMemoryLimiter()})
	if err != nil {
		t.Fatal(err)
	}
	if err = svc.RequestDeletion(ctx, f.email, "password123", "", f.ip); err == nil {
		t.Fatal("accepted failed delivery")
	}
	f.count(0, `SELECT count(*) FROM account_deletion_requests WHERE user_id=$1`, f.user)
}

// The device row must remain locked until the presence write finishes.
type pausedPresence struct {
	presence.Store
	entered, release chan struct{}
}

func (p *pausedPresence) MarkOnline(ctx context.Context, id string, ttl time.Duration) error {
	close(p.entered)
	select {
	case <-p.release:
	case <-ctx.Done():
		return ctx.Err()
	}
	return p.Store.MarkOnline(ctx, id, ttl)
}
func TestIntegrationDeletionWaitsForHeartbeatPresence(t *testing.T) {
	f := deletionScratch(t)
	did := f.device(f.user)
	proof := f.proof()
	p := &pausedPresence{Store: f.pres, entered: make(chan struct{}), release: make(chan struct{})}
	devices := device.New(f.pool, p, nil)
	heartbeat, deleted := make(chan error, 1), make(chan error, 1)
	go func() { heartbeat <- devices.Heartbeat(f.ctx, f.user, did) }()
	<-p.entered
	go func() { deleted <- f.svc.ConfirmDeletion(f.ctx, f.email, proof, f.ip) }()
	f.waitBlocked(1)
	close(p.release)
	if err := <-heartbeat; err != nil {
		t.Fatal(err)
	}
	if err := <-deleted; err != nil {
		t.Fatal(err)
	}
	if online, err := f.pres.IsOnline(f.ctx, did); err != nil || online {
		t.Fatalf("stale presence: %v", err)
	}
}

type deletionMailFunc func(context.Context, mail.Message) error

func (f deletionMailFunc) Send(ctx context.Context, m mail.Message) error { return f(ctx, m) }
func TestIntegrationFailedDeletionDeliveryPreservesNewerProof(t *testing.T) {
	f := deletionScratch(t)
	_, priv, err := ed25519.GenerateKey(nil)
	if err != nil {
		t.Fatal(err)
	}
	var svc *account.Service
	limiter := newMailTestLimiter()
	first := true
	newest := ""
	sender := deletionMailFunc(func(ctx context.Context, m mail.Message) error {
		if !first {
			parts := strings.Split(m.Body, "\n")
			newest = parts[len(parts)-1]
			return nil
		}
		first = false
		limiter.minute++ // First SMTP delivery is still pending at the next allowed send.
		if err := svc.RequestDeletion(ctx, f.email, "password123", "", f.ip); err != nil {
			return err
		}
		return errors.New("first delivery failed")
	})
	svc, err = account.New(account.Config{Pool: f.pool, Hasher: auth.PasswordHasher{Time: 1, MemoryKiB: 64, Threads: 1}, Tokens: auth.NewTokenManager(priv, time.Minute), Mail: sender, Limiter: limiter})
	if err != nil {
		t.Fatal(err)
	}
	if err = svc.RequestDeletion(f.ctx, f.email, "password123", "", f.ip); err == nil {
		t.Fatal("accepted failed delivery")
	}
	if newest == "" {
		t.Fatal("newer request was not sent")
	}
	if err = svc.ConfirmDeletion(f.ctx, f.email, newest, f.ip); err != nil {
		t.Fatalf("newer proof invalidated: %v", err)
	}
}
